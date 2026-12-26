// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sampling profiler (O05): which functions take the CPU's time. Developer builds only, and only with D:\prof.txt. tools/prof.py reads
// what it writes, E:\UDATA\<title id>\prof.bin. docs/performance.md, "The profiler", says how to use it and what it can't see.
//
// A thread above all others wakes with the kernel's clock, every millisecond. The thread that had the CPU until then was stopped by the
// clock's interrupt, so its stack holds the frame that the processor pushed: that is the sample. The idea and the search for the frame are
// Prime-X's, xbox/src/hw/xhw_prof.c (429ece07, GPL-3.0-or-later).
//
// Which thread was it? The kernel counts each tick for the thread it hit, KernelTime. Among those that could go on it is the one with a new
// tick. If no count ever moves, it's the one with the highest priority, and the file says so.
//
// Memory: 16 KB of samples and about 1 KB of state (`xbe`), 24 KB of stacks (system.stack_prof, system.stack_samples). All of it in developer builds only.
#include "gxb/autopad.h"

#if GXB_DEVELOPER
#include <stdio.h>

#include <xtl.h>
typedef void* PIMAGE_TLS_DIRECTORY_32;  // the SDK's next header uses this name and never defines it
#include <xboxkrnl/winnt/xbe.h>

#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/prof.h"
#include "gxb/report.h"

namespace gxb::hw {
namespace {

constexpr uint32_t kRoom = 4096, kSlots = 24;  // samples that wait for the disk: four seconds
constexpr uint32_t kNanosecondsATick = 1000000;

uint32_t ring[kRoom];
volatile uint32_t head, tail;                  // the sampler writes head, the writer tail
volatile bool finished;
HANDLE file = INVALID_HANDLE_VALUE;
uint32_t wait_s, for_s = 600;

struct Seen {
    PKTHREAD thread;
    uint32_t ticks;
} seen[kSlots];

struct {
    uint32_t samples, by_ticks, unlike, lost;  // unlike: the thread with the tick wasn't the one with the highest priority
    uint32_t late;                             // ticks that nobody saw
    uint64_t busy_ns;                          // the sampler's own work, without the two switches of threads
} total;

void put(uint32_t word) {
    if (head - tail >= kRoom) {
        ++total.lost;
        return;
    }
    ring[head % kRoom] = word;
    head = head + 1;
}

// Names go before the thread's first sample. False: no room now
bool put_name(uint32_t slot, const char* name) {
    char text[16] = {};
    strncpy(text, name, sizeof text - 1);
    uint32_t words[4];
    memcpy(words, text, sizeof words);
    if (head - tail + 5 > kRoom) return false;
    put(prof::special(prof::kName, slot));
    for (uint32_t word : words) put(word);
    return true;
}

uint32_t image, image_end;
bool ticks_move;                               // the kernel does count them

// With interrupts off, so that nobody's stack changes
uint32_t sample() {
    PKTHREAD thread = nullptr, first = nullptr, ticked = nullptr, me = KeGetCurrentThread();
    uint32_t slot = 0, first_slot = 0, ticked_slot = 0;
    const char* name;
    for (uint32_t i = 0; i < kSlots && known_thread(i, &thread, &name); ++i) {
        if (!thread || thread == me) continue;
        const uint32_t ticks = thread->KernelTime;
        if (seen[i].thread != thread) {
            if (!put_name(i, name)) continue;
            seen[i] = {thread, ticks};
        }
        const bool hit = seen[i].ticks != ticks;
        seen[i].ticks = ticks;
        ticks_move = ticks_move || hit;
        if (thread->State != 1) continue;      // it waits. Ready: it lost the CPU
        if (!first || thread->Priority > first->Priority) first = thread, first_slot = i;
        if (hit && (!ticked || thread->Priority > ticked->Priority)) ticked = thread, ticked_slot = i;
    }
    thread = ticks_move ? ticked : first, slot = ticks_move ? ticked_slot : first_slot;
    if (!thread) return prof::special(prof::kNobody, 0);
    if (ticked) ++total.by_ticks;
    if (ticked && ticked != first) ++total.unlike;
    const uint32_t* const at = static_cast<const uint32_t*>(thread->KernelStack);
    const uint32_t* const end = static_cast<const uint32_t*>(thread->StackBase);
    const uint32_t* frame = at < end ? core::interrupted_frame(at, end) : nullptr;
    if (!frame) return prof::special(prof::kUnreadable, slot);
    if (*frame - image < image_end - image) return prof::place(slot, false, *frame);
    // In the kernel: who called it. The first return address above the interrupt's frame, which is a guess like in a crash report
    frame += 3;
    for (uint32_t i = 0; i < 64 && frame + i < end; ++i) {
        if (return_address(frame[i])) return prof::place(slot, true, frame[i]);
    }
    return prof::place(slot, true, 0);
}

void work(void*) {
    KeSetDisableBoostThread(KeGetCurrentThread(), 1);
    if (wait_s) sleep_ms(wait_s * 1000);
    const uint64_t start = gxb_time_ns(), end = start + uint64_t{for_s} * 1000000000u;
    uint64_t before = start;
    gxb_log("[prof] sampling for %lu s", static_cast<unsigned long>(for_s));
    for (;;) {
        sleep_ms(1);
        const uint64_t now = gxb_time_ns();
        const uint32_t passed = static_cast<uint32_t>((now - before + kNanosecondsATick / 2) / kNanosecondsATick);
        if (passed > 1) put(prof::special(prof::kLate, passed - 1)), total.late += passed - 1;
        before = now;
        {
            core::Lock lock;
            put(sample());
        }
        ++total.samples;
        total.busy_ns += gxb_time_ns() - now;
        if (now >= end || crashed) break;
    }
    const uint32_t busy_us = static_cast<uint32_t>(total.busy_ns / 1000), ms = static_cast<uint32_t>((before - start) / 1000000);
    while (head - tail + 8 > kRoom) sleep_ms(50);
    put(prof::special(prof::kEnd, 0));
    const uint32_t last[7] = {total.samples, ms, total.by_ticks, total.unlike, total.late, total.lost, busy_us};
    for (uint32_t word : last) put(word);
    finished = true;
    gxb_log("[prof] done: %lu samples in %lu ms, %lu ms not seen, %lu us of work for them", static_cast<unsigned long>(total.samples),
            static_cast<unsigned long>(ms), static_cast<unsigned long>(total.late), static_cast<unsigned long>(busy_us));
}

// The samples go to the disk from a thread of the lowest priority: the sampler must not wait for it
void write(void*) {
    uint32_t at = prof::kHead;
    for (bool last = false; !last && !crashed;) {
        last = finished;
        if (!last) sleep_ms(500);
        Undisturbed until_written;
        while (tail != head) {
            const uint32_t from = tail % kRoom, there = head - tail, count = there < kRoom - from ? there : kRoom - from;
            write_at(file, ring + from, count * 4, at);
            at += count * 4;
            tail = tail + count;
        }
        IO_STATUS_BLOCK status;
        NtFlushBuffersFile(file, &status);
    }
    NtClose(file);
}

DWORD WINAPI sampler_thread(void*) {
    gxb_float_mode_set();
    gxb_crash_guard(work, nullptr, "sampler");
    return 0;
}
DWORD WINAPI writer_thread(void*) {
    gxb_float_mode_set();
    gxb_crash_guard(write, nullptr, "samples");
    return 0;
}

// "20 60": wait 20 seconds, then 60 seconds of samples. Both may be left out
bool wanted() {
    const HANDLE order = CreateFileA("D:\\prof.txt", GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (order == INVALID_HANDLE_VALUE) return false;
    char text[32] = {};
    DWORD bytes = 0;
    ReadFile(order, text, sizeof text - 1, &bytes, nullptr);
    CloseHandle(order);
    uint32_t number[2] = {0, 0}, count = 0;
    for (const char* p = text; *p && count < 2; ++count) {
        while (*p && (*p < '0' || *p > '9')) ++p;
        if (!*p) break;
        while (*p >= '0' && *p <= '9') number[count] = (number[count] * 10 + static_cast<uint32_t>(*p++ - '0')) % 100000;
    }
    wait_s = number[0];
    if (number[1]) for_s = number[1] < 3600 ? number[1] : 3600;
    return true;
}

}  // namespace
}  // namespace gxb::hw

using namespace gxb;
using namespace gxb::hw;

extern "C" void gxb_prof_start(void) {
    if (!wanted()) return;
    const PXBE_FILE_HEADER header = CURRENT_XBE_HEADER;
    image = header->ImageBase, image_end = image + header->SizeOfImage;
    file = CreateFileA(GXB_DATA_DIR "\\prof.bin", GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE || image_end > 1u << 24) return gxb_log("[prof] no file for the samples, or a program too big for them");
    static char text[prof::kHead];
    snprintf(text, sizeof text, "%s", prof::kMagic);
    build_line(text + sizeof prof::kMagic - 1, sizeof text - sizeof prof::kMagic + 1);
    write_at(file, text, sizeof text, 0);
    // GXB_POOL("system.stack_samples", 16 * 1024): the kernel's file system runs on it
    const HANDLE writer = CreateThread(nullptr, 16 * 1024, writer_thread, nullptr, 0, nullptr);
    // GXB_POOL("system.stack_prof", 8 * 1024): it calls nothing big
    const HANDLE sampler = CreateThread(nullptr, 8 * 1024, sampler_thread, nullptr, 0, nullptr);
    if (!writer || !sampler) return gxb_log("[prof] no threads");
    SetThreadPriority(writer, THREAD_PRIORITY_LOWEST);
    SetThreadPriority(sampler, THREAD_PRIORITY_TIME_CRITICAL);
    CloseHandle(writer), CloseHandle(sampler);
}
#endif

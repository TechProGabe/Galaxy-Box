// Crash reports (S01). The interface is gxb/crash.h, finding calls on a stack is in gxb/crash_core.h.
//
// Every thread runs in kernel mode, so an exception nobody handles freezes the console and nothing reaches the disk. The
// kernel does look at the list at fs:[0] first, so gxb_crash_guard() puts a record there. The idea and its first version
// are Prime-X's: xbox/src/hw/xhw_crash.c (429ece07, GPL-3.0-or-later).
//
// The crashed thread only copies its registers and wakes the watchdog, which has its own stack and priority; so little of
// the broken stack is used, and no heap. Then the crashed thread stands still for good.
//
// Not caught: a crash in an interrupt or a deferred call (DPC), and in threads that libraries start by themselves. The
// console freezes; the black box still has the second before.
//
// One exception isn't a crash: a whole number divided by 0 by the game's own code. The Wii goes on, so we do (S09,
// gxb/divide_core.h). Our code and the libraries still stop.
//
// Memory: about 850 bytes of state. With GXB_CATCH_STACK_OVERFLOW 8 KB more.
#include "gxb/crash.h"

#include <xtl.h>
typedef void* PIMAGE_TLS_DIRECTORY_32;  // the SDK's next header uses this name and never defines it
#include <xboxkrnl/winnt/xbe.h>

#include "gxb/divide_core.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/report.h"
#include "gxb/watchdog.h"
#include "gxb_build_id.h"
#include "nv2a/nv2a.h"

#ifndef GXB_CRASH_TEST
#define GXB_CRASH_TEST 0
#endif
// Changes a kernel structure, and nobody has seen it work yet, so only test builds have it. See hook_double_fault().
#ifndef GXB_CATCH_STACK_OVERFLOW
#define GXB_CATCH_STACK_OVERFLOW GXB_CRASH_TEST
#endif

// The first and the last thing that is linked of the game: cmake/ctors_first.cpp. tools/check_link.py checks that all of its code, and
// nothing else, lies between. What the compiler put into a function from elsewhere counts as that function's.
extern "C" void gxb_game_ctors_first();
extern "C" void gxb_game_ctors_last();

namespace gxb::hw {

volatile LONG crashed;

namespace {

constexpr uint32_t kFatal = 0xE0475842;          // our own code, for gxb_fatal()
constexpr uint32_t kFill = 0x5AFEC0DE, kFillWords = 16;

struct Record {
    uint32_t code, address, parameters, access, data;
    uint32_t eax, ebx, ecx, edx, esi, edi, ebp, esp, eip, eflags;
    PKTHREAD thread;
    uint32_t irql;
    char text[160];
} record;

struct Known {
    PKTHREAD thread;
    const char* name;
    bool reported;
} known[24];  // the game has 13, and ours come on top

core::CodeRange code[12];
uint32_t code_count;

// The program's code, from the section table in memory. Libraries have sections of their own, so there are several.
void find_sections() {
    if (code_count) return;
    PXBE_FILE_HEADER header = CURRENT_XBE_HEADER;
    uint32_t count = 0;
    for (uint32_t i = 0; i < header->NumberOfSections && count < 12; ++i) {
        const XBE_SECTION_HEADER& section = header->PointerToSectionTable[i];
        // Loaded at start. imagebld marks every section as code, so the names must do: .text, and D3D, XPP and the like, which
        // are the libraries' own. Anything else with a dot is data.
        if (!(section.Flags & 2) || (section.SectionName[0] == '.' && strcmp(section.SectionName, ".text"))) continue;
        code[count++] = {section.VirtualAddress, section.VirtualAddress + section.VirtualSize,
                         reinterpret_cast<const uint8_t*>(section.VirtualAddress)};
    }
    code_count = count;
}

const uint32_t* words(uint32_t address) { return reinterpret_cast<const uint32_t*>(address & ~3u); }

const char* code_name(uint32_t code) {
    switch (code) {
        case 0xC0000005: return "access violation";
        case 0xC000001D: return "illegal instruction";
        case 0xC0000094: return "integer divide by zero";
        case 0xC0000095: return "integer overflow";
        case 0xC0000096: return "privileged instruction";
        case 0xC00000FD: return "stack overflow";
        case 0x80000003: return "breakpoint";
        case kFatal: return "stopped";
        default: return "exception";
    }
}

// Up to six to a line: return address, and what was called if the instruction says so.
void say_frames(const char* tag, const core::Frame* frames, uint32_t count) {
    for (uint32_t i = 0; i < count; i += 6) {
        char line[128];
        uint32_t used = 0;
        for (uint32_t j = i; j < count && j < i + 6; ++j) {
            line[used++] = ' ';
            for (int shift = 28; shift >= 0; shift -= 4) line[used++] = "0123456789abcdef"[frames[j].address >> shift & 15];
            if (!frames[j].target) continue;
            line[used++] = '>';
            for (int shift = 28; shift >= 0; shift -= 4) line[used++] = "0123456789abcdef"[frames[j].target >> shift & 15];
        }
        line[used] = '\0';
        say("[%s] likely%s", tag, line);
    }
}

[[noreturn]] void stand_still() {
    for (;;) sleep_ms(60000);
}

// Fills the rest of `record` and gets the report written. On the thread that crashed.
[[noreturn]] void crash() {
    record.thread = KeGetCurrentThread();
    record.irql = KeGetCurrentIrql();
    uint32_t here = reinterpret_cast<uint32_t>(__builtin_frame_address(0));
    bool own_stack = here > reinterpret_cast<uint32_t>(record.thread->StackLimit) &&
                     here < reinterpret_cast<uint32_t>(record.thread->StackBase);
    if (record.irql >= DISPATCH_LEVEL && !own_stack && record.code != 0xC00000FD) {
        for (;;) {}  // in a deferred call: no thread can run any more, so nothing can be written
    }
    // A thread that raised the level itself, to keep others out. That doesn't matter now, and the disk needs it low.
    if (record.irql > PASSIVE_LEVEL) KfLowerIrql(PASSIVE_LEVEL);
    __asm__ volatile("sti");
    if (!wake_watchdog()) report_crash();
    stand_still();
}

// True for the first crash only. A second one, in another thread or in the report itself, just stands still.
bool first() { return !InterlockedExchange(&crashed, 1); }

// --- divisions by 0 ---
// The handler only writes these down: it may be on a small stack, with interrupts off. The watchdog puts them into the log.
constexpr uint32_t kPlaces = 8;
volatile LONG divided_at[kPlaces];  // each address once
volatile LONG divided;              // how often, all places
uint32_t places_said;

// In an exception, the kernel may not have kept the game's x87 and SSE registers, so nothing here may touch them.
GXB_INTEGER_ONLY bool divided_as_the_wii(const EXCEPTION_RECORD* exception, CONTEXT* context) {
    // The kernel says "divide by zero" for both; other systems tell them apart
    if (exception->ExceptionCode != static_cast<NTSTATUS>(0xC0000094) && exception->ExceptionCode != static_cast<NTSTATUS>(0xC0000095)) return false;
    if (exception->ExceptionFlags & EXCEPTION_NONCONTINUABLE) return false;
    const uint32_t ip = context->Eip, end = reinterpret_cast<uint32_t>(gxb_game_ctors_last);
    if (ip < reinterpret_cast<uint32_t>(gxb_game_ctors_first) || ip >= end) return false;
    core::Divider now;
    now.r[0] = context->Eax, now.r[1] = context->Ecx, now.r[2] = context->Edx, now.r[3] = context->Ebx;
    now.r[4] = context->Esp, now.r[5] = context->Ebp, now.r[6] = context->Esi, now.r[7] = context->Edi;
    now.ip = ip;
    const auto load = [](uint32_t at) GXB_INTEGER_ONLY { return *reinterpret_cast<const volatile uint8_t*>(at); };
    if (!core::divide_as_the_wii(now, reinterpret_cast<const uint8_t*>(ip), end - ip, load)) return false;
    context->Eax = now.r[0], context->Edx = now.r[2], context->Eip = now.ip;
    InterlockedIncrement(&divided);
    for (volatile LONG& place : divided_at) {
        const LONG there = InterlockedCompareExchange(&place, static_cast<LONG>(ip), 0);
        if (!there || there == static_cast<LONG>(ip)) break;
    }
    return true;
}

struct Registration {
    Registration* next;
    void* handler;
};

GXB_INTEGER_ONLY int __cdecl on_exception(EXCEPTION_RECORD* exception, void*, CONTEXT* context, void*) {
    if (exception->ExceptionFlags & EXCEPTION_UNWIND) return 1;  // keep searching
    if (divided_as_the_wii(exception, context)) return 0;        // go on with what is in `context`
    if (!first()) {
        if (KeGetCurrentIrql() >= DISPATCH_LEVEL) for (;;) {}
        stand_still();
    }
    record.code = static_cast<uint32_t>(exception->ExceptionCode);
    record.address = reinterpret_cast<uint32_t>(exception->ExceptionAddress);
    record.parameters = exception->NumberParameters;
    record.access = exception->ExceptionInformation[0];
    record.data = exception->ExceptionInformation[1];
    record.eax = context->Eax, record.ebx = context->Ebx, record.ecx = context->Ecx, record.edx = context->Edx;
    record.esi = context->Esi, record.edi = context->Edi, record.ebp = context->Ebp, record.esp = context->Esp;
    record.eip = context->Eip, record.eflags = context->EFlags;
    crash();
}

// A stop that the program asked for: no exception, so the registers are the caller's as far as they are known.
[[noreturn]] void stop(uint32_t caller, uint32_t esp) {
    record.code = kFatal;
    record.address = record.eip = caller;
    record.esp = esp;
    crash();
}

#if GXB_CATCH_STACK_OVERFLOW
// When a stack is used up, the CPU can't even store the exception on it: a double fault. The kernel gives that one a stack of
// its own by a task switch (interrupt 8, through a task state segment), and then stops the console. We put our address into
// that segment. Every step is checked, and nothing is changed unless all of it looks exactly as expected.
struct __attribute__((packed)) Table {
    uint16_t limit;
    uint32_t base;
};
struct Task {
    uint32_t link, esp0, ss0, esp1, ss1, esp2, ss2, cr3, eip, eflags, eax, ecx, edx, ebx, esp, ebp, esi, edi;
};

alignas(16) uint8_t fault_stack[4096], still_stack[4096];
uint32_t descriptors, descriptors_end;

Task* find_task(uint32_t selector, uint32_t type) {
    if ((selector & 7) || !selector || descriptors + selector + 7 > descriptors_end) return nullptr;
    const uint32_t* entry = words(descriptors + selector);
    if ((entry[1] >> 8 & 0xFF) != type) return nullptr;
    Task* task = reinterpret_cast<Task*>(entry[0] >> 16 | (entry[1] & 0xFF) << 16 | (entry[1] & 0xFF000000));
    return MmIsAddressValid(task) ? task : nullptr;
}

// On fault_stack, with interrupts as the kernel's segment has them. Going back to the broken thread, but to a good stack and
// to crash(), is what lets the disk be used.
extern "C" __attribute__((used)) void gxb_double_fault() {
    uint16_t selector;
    __asm__ volatile("str %0" : "=r"(selector));
    Task* now = find_task(selector, 0x8B);  // busy
    Task* old = now ? find_task(now->link & 0xFFFF, 0x8B) : nullptr;
    if (!old || !first()) for (;;) {}
    record.code = 0xC00000FD;
    record.address = record.eip = old->eip;
    record.eax = old->eax, record.ebx = old->ebx, record.ecx = old->ecx, record.edx = old->edx;
    record.esi = old->esi, record.edi = old->edi, record.ebp = old->ebp, record.esp = old->esp;
    record.eflags = old->eflags;
    old->eip = reinterpret_cast<uint32_t>(crash);
    old->esp = reinterpret_cast<uint32_t>(still_stack + sizeof still_stack - 16);
}
extern "C" __attribute__((naked, used)) void gxb_double_fault_entry() {
    __asm__ volatile("1: call _gxb_double_fault\n\tiretl\n\tjmp 1b");
}

const char* hook_double_fault() {
    Table interrupts, segments;
    __asm__ volatile("sidt %0\n\tsgdt %1" : "=m"(interrupts), "=m"(segments));
    descriptors = segments.base;
    descriptors_end = segments.base + segments.limit;
    if (interrupts.limit < 8 * 8 + 7) return "short interrupt table";
    const uint32_t* gate = words(interrupts.base + 8 * 8);
    if ((gate[1] >> 8 & 0xFF) != 0x85) return "no task gate";
    Task* task = find_task(gate[0] >> 16, 0x89);  // free
    if (!task) return "no task segment";
    ULONG access = MmQueryAddressProtect(task);
    if (!(access & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) return "task segment is read-only";
    core::Lock lock;
    task->eip = reinterpret_cast<uint32_t>(gxb_double_fault_entry);
    task->esp = reinterpret_cast<uint32_t>(fault_stack + sizeof fault_stack - 16);
    return nullptr;
}
#endif

// What a thread was doing, copied while nothing else can run, because its stack changes as soon as something does.
struct Picture {
    PKTHREAD thread;
    uint32_t state, reason, stack, base, at, raw[8], count;
    int32_t priority;
    core::Frame frames[24];
};

bool take_picture(uint32_t index, Picture& picture) {
    core::Lock lock;
    PKTHREAD me = KeGetCurrentThread();
    LIST_ENTRY* head = &me->ApcState.Process->ThreadListHead;
    LIST_ENTRY* entry = head->Flink;
    for (; index && entry != head; --index) entry = entry->Flink;
    if (entry == head) return false;
    PKTHREAD thread = CONTAINING_RECORD(entry, KTHREAD, ThreadListEntry);
    picture.thread = thread;
    picture.state = thread->State;
    picture.reason = thread->WaitReason;
    picture.priority = thread->Priority;
    picture.stack = reinterpret_cast<uint32_t>(thread->KernelStack);
    picture.base = reinterpret_cast<uint32_t>(thread->StackBase);
    picture.at = picture.count = 0;
    memset(picture.raw, 0, sizeof picture.raw);
    // A thread that isn't running has its stack in memory from KernelStack up to StackBase.
    if (thread == me || picture.stack >= picture.base || picture.base - picture.stack > 1024 * 1024) return true;
    const uint32_t *at = words(picture.stack), *end = words(picture.base);
    for (uint32_t i = 0; i < 8 && at + i < end; ++i) picture.raw[i] = at[i];
    if (picture.state == 1) picture.at = core::interrupted_at(at, end);  // ready to run, so it lost the CPU
    picture.count = core::find_calls(&at, end, code, code_count, picture.frames, 24);
    return true;
}

}  // namespace

const char* thread_name(PKTHREAD thread) {
    for (const Known& entry : known) {
        if (entry.thread == thread && thread) return entry.name;
    }
    return "?";
}

bool known_thread(uint32_t number, PKTHREAD* thread, const char** name) {
    if (number >= sizeof known / sizeof known[0]) return false;
    *thread = known[number].thread, *name = known[number].name;
    return true;
}

bool return_address(uint32_t address) {
    core::Frame frame;
    return core::after_call(code, code_count, address, &frame);
}

// With the log's own formatting: a crash report can't trust the C library.
__attribute__((format(printf, 3, 4))) static void write_line(char* out, uint32_t room, const char* format, ...) {
    va_list args;
    va_start(args, format);
    core::format_text(out, room, nullptr, format, args);
    va_end(args);
}

void build_line(char* out, uint32_t room) {
    find_sections();
    PXBE_FILE_HEADER header = CURRENT_XBE_HEADER;
    // Two builds with uncommitted changes have the same ID, so sym.py also compares where these functions are.
    write_line(out, room, "build %s, image %08lx-%08lx, marks %p %p %p", GXB_BUILD_ID, header->ImageBase, header->ImageBase + header->SizeOfImage,
               reinterpret_cast<void*>(gxb_log), reinterpret_cast<void*>(gxb_crash_guard), reinterpret_cast<void*>(gxb_fatal));
}

void say_build() {
    char line[160];
    build_line(line, sizeof line);
    gxb_log("%s", line);
}

void check_divisions() {
    for (; places_said < kPlaces && divided_at[places_said]; ++places_said) {
        gxb_log("[divide] whole number divided by 0 at %08lx. Going on as the Wii does%s", divided_at[places_said],
                places_said + 1 == kPlaces ? "; more places are only counted" : "");
    }
}

void say_divisions() {
    if (!divided) return;
    say("[divide] %ld divisions by 0 in this run, at", divided);
    for (uint32_t i = 0; i < kPlaces && divided_at[i]; ++i) say("[divide]  %08lx", divided_at[i]);
}

void say_memory() {
    MM_STATISTICS stats = {};
    stats.Length = sizeof stats;
    if (MmQueryStatistics(&stats) < 0) return;
    say("[memory] %lu KB total, %lu KB free, stacks %lu KB, pool %lu KB, cache %lu KB", stats.TotalPhysicalPages * 4,
        stats.AvailablePages * 4, stats.StackPagesCommitted * 4, stats.PoolPagesCommitted * 4, stats.CachePagesCommitted * 4);
    say_divisions();
    say_chip();
    gxb_mem_crash_lines(say);
    gxb::nv2a::dump(say);
}

uint32_t crash_headline(char* out, uint32_t room) {
    auto print = [&](const char* format, ...) {
        va_list args;
        va_start(args, format);
        uint32_t used = core::format_text(out, room, nullptr, format, args);
        va_end(args);
        return used;
    };
    if (record.code == kFatal) return print("stopped at %08x: %s", record.address, record.text);
    if (record.code == 0xC0000005 && record.parameters >= 2) {
        return print("access violation (c0000005) at %08x: %s %08x", record.address, record.access ? "write to" : "read from",
                     record.data);
    }
    return print("%s (%08x) at %08x", code_name(record.code), record.code, record.address);
}

void say_crash() {
    find_sections();
    char line[core::kLine];
    crash_headline(line, sizeof line);
    PKTHREAD thread = record.thread;
    uint32_t base = reinterpret_cast<uint32_t>(thread->StackBase), limit = reinterpret_cast<uint32_t>(thread->StackLimit);
    bool inside = record.esp >= limit && record.esp < base;
    say("[crash] %s", line);
    say_build();
    say("[crash] thread %p \"%s\", priority %d, level %u, stack %08x-%08x, %d bytes left", thread, thread_name(thread),
        thread->Priority, record.irql, limit, base, static_cast<int>(record.esp - limit));
    say("[crash] eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x", record.eax, record.ebx, record.ecx, record.edx,
        record.esi, record.edi);
    say("[crash] ebp %08x esp %08x eip %08x eflags %08x", record.ebp, record.esp, record.eip, record.eflags);
    // With a wild ESP, all of the thread's stack is searched instead: older calls, but better than none.
    const uint32_t *at = words(inside ? record.esp : limit), *end = words(base);
    if (!inside) say("[crash] esp is outside the thread's stack");
    if (base - limit > 1024 * 1024 || !MmIsAddressValid(const_cast<uint32_t*>(at))) return say("[crash] no stack to read");
    for (uint32_t i = 0; inside && i < 64 && at + i < end; i += 8) {
        uint32_t raw[8] = {};
        for (uint32_t j = 0; j < 8 && at + i + j < end; ++j) raw[j] = at[i + j];
        say("[crash] raw %p: %08x %08x %08x %08x %08x %08x %08x %08x", at + i, raw[0], raw[1], raw[2], raw[3], raw[4], raw[5],
            raw[6], raw[7]);
    }
    core::Frame frames[24];
    for (int part = 0; part < 2; ++part) {
        say_frames("crash", frames, core::find_calls(&at, end, code, code_count, frames, 24));
    }
    say_memory();
    say("[crash] end");
}

void say_threads() {
    find_sections();
    Picture picture;
    for (uint32_t i = 0; i < 16 && take_picture(i, picture); ++i) {
        bool me = picture.thread == KeGetCurrentThread();
        say("[hang] thread %p \"%s\", state %u, waits for %u, priority %d%s", picture.thread, thread_name(picture.thread),
            picture.state, picture.reason, picture.priority, me ? ", writes this" : "");
        if (me) continue;
        if (picture.at) say("[hang] running at %08x", picture.at);
        say("[hang] raw %08x: %08x %08x %08x %08x %08x %08x %08x %08x", picture.stack, picture.raw[0], picture.raw[1],
            picture.raw[2], picture.raw[3], picture.raw[4], picture.raw[5], picture.raw[6], picture.raw[7]);
        say_frames("hang", picture.frames, picture.count);
    }
}

void check_stacks() {
    for (Known& entry : known) {
        core::Lock lock;  // so the thread can't end in between
        if (!entry.thread || entry.reported) continue;
        const uint32_t* bottom = static_cast<const uint32_t*>(entry.thread->StackLimit);
        for (uint32_t i = 0; i < kFillWords; ++i) {
            if (bottom[i] == kFill) continue;
            entry.reported = true;
            gxb_log("[stack] thread \"%s\" has used all of its stack", entry.name);  // only buffers, as interrupts are off
            break;
        }
    }
}

// A program with one dead thread must not go on and write a broken save.
void stop_other_threads() {
    for (const Known& entry : known) {
        if (!entry.thread || entry.thread == KeGetCurrentThread() || entry.thread == record.thread) continue;
        KeSuspendThread(entry.thread);
    }
}

}  // namespace gxb::hw

using namespace gxb;
using namespace gxb::hw;

extern "C" {

__attribute__((noinline)) void gxb_crash_guard(void (*fn)(void*), void* arg, const char* name) {
    PKTHREAD thread = KeGetCurrentThread();
    uint32_t* bottom = static_cast<uint32_t*>(thread->StackLimit);
    Known* mine = nullptr;
    {
        core::Lock lock;
        // Far below where this thread is now, so nothing is overwritten.
        bool room = reinterpret_cast<uint32_t>(__builtin_frame_address(0)) - reinterpret_cast<uint32_t>(bottom) > 2048;
        for (uint32_t i = 0; room && i < kFillWords; ++i) bottom[i] = kFill;
        for (Known& entry : known) {
            if (entry.thread) continue;
            entry = {thread, name, !room};
            mine = &entry;
            break;
        }
    }
#if GXB_CATCH_STACK_OVERFLOW
    static bool hooked;
    if (!hooked) {
        hooked = true;
        const char* problem = hook_double_fault();
        gxb_log("stack overflows: %s", problem ? problem : "will be caught");
    }
#endif
    Registration here;
    here.handler = reinterpret_cast<void*>(on_exception);
    __asm__ volatile("movl %%fs:0, %0" : "=r"(here.next));
    __asm__ volatile("movl %0, %%fs:0" : : "r"(&here) : "memory");
    fn(arg);
    __asm__ volatile("movl %0, %%fs:0" : : "r"(here.next) : "memory");
    core::Lock lock;
    if (mine) mine->thread = nullptr;
}

__attribute__((noinline)) void gxb_fatal(const char* format, ...) {
    if (!first()) stand_still();
    va_list args;
    va_start(args, format);
    core::format_text(record.text, sizeof record.text, nullptr, format, args);
    va_end(args);
    stop(reinterpret_cast<uint32_t>(__builtin_return_address(0)), reinterpret_cast<uint32_t>(__builtin_frame_address(0)));
}

// Libraries call these to stop the console. Ours are linked instead of the kernel's, so such a stop has a report too.
// The kernel's own calls can't be caught.
VOID STDCALL KeBugCheckEx(ULONG code, ULONG_PTR a, ULONG_PTR b, ULONG_PTR c, ULONG_PTR d) {
    gxb_fatal("bug check %08lx (%08lx %08lx %08lx %08lx)", code, a, b, c, d);
}
VOID STDCALL KeBugCheck(ULONG code) { gxb_fatal("bug check %08lx", code); }
VOID STDCALL RtlAssert(PVOID what, PVOID file, ULONG line, PCHAR message) {
    gxb_fatal("assert %s:%lu: %s %s", static_cast<const char*>(file), line, static_cast<const char*>(what),
              message ? message : "");
}

#if GXB_CRASH_TEST
// The report must name test_inner, test_middle and test_outer, in that order. The asm keeps the compiler from turning the
// calls into jumps or seeing through them.
static volatile int zero;
__attribute__((noinline)) static int test_deep(int depth) {
    if (depth < 0) return 0;
    volatile char block[1024];
    block[0] = static_cast<char>(depth);
    return test_deep(depth + 1) + block[0];
}
// A division by 0 in the game's part of the program, with every x87 and SSE register in use. Only a console can say whether its kernel
// calls our handler and goes on with what that leaves.
extern "C" void gxb_divide_test();
extern "C" {
__attribute__((used)) double gxb_divide_back[8];  // by name, there is no register left for its address
}
static bool test_division(int a, uint32_t* quotient, uint32_t* rest) {
    alignas(16) static float in[8][4], out[8][4];
    static double whole[8];
    for (int i = 0; i < 32; ++i) in[i / 4][i % 4] = static_cast<float>(i) * 1.5f + 1;
    for (int i = 0; i < 8; ++i) whole[i] = i + 0.25;
    __asm__ volatile(
        "movaps (%%esi), %%xmm0\n\tmovaps 16(%%esi), %%xmm1\n\tmovaps 32(%%esi), %%xmm2\n\tmovaps 48(%%esi), %%xmm3\n\t"
        "movaps 64(%%esi), %%xmm4\n\tmovaps 80(%%esi), %%xmm5\n\tmovaps 96(%%esi), %%xmm6\n\tmovaps 112(%%esi), %%xmm7\n\t"
        "fldl (%%ebx)\n\tfldl 8(%%ebx)\n\tfldl 16(%%ebx)\n\tfldl 24(%%ebx)\n\tfldl 32(%%ebx)\n\tfldl 40(%%ebx)\n\tfldl 48(%%ebx)\n\tfldl 56(%%ebx)\n\t"
        "calll _gxb_divide_test\n\t"
        "fstpl _gxb_divide_back+56\n\tfstpl _gxb_divide_back+48\n\tfstpl _gxb_divide_back+40\n\tfstpl _gxb_divide_back+32\n\t"
        "fstpl _gxb_divide_back+24\n\tfstpl _gxb_divide_back+16\n\tfstpl _gxb_divide_back+8\n\tfstpl _gxb_divide_back\n\t"
        "movaps %%xmm0, (%%edi)\n\tmovaps %%xmm1, 16(%%edi)\n\tmovaps %%xmm2, 32(%%edi)\n\tmovaps %%xmm3, 48(%%edi)\n\t"
        "movaps %%xmm4, 64(%%edi)\n\tmovaps %%xmm5, 80(%%edi)\n\tmovaps %%xmm6, 96(%%edi)\n\tmovaps %%xmm7, 112(%%edi)"
        : "=a"(*quotient), "=d"(*rest)
        : "a"(a), "c"(0), "S"(in), "D"(out), "b"(whole)
        : "memory", "cc", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)");
    return !memcmp(in, out, sizeof in) && !memcmp(whole, gxb_divide_back, sizeof whole);
}
static void test_divisions() {
    for (int level = 0; level < 3; ++level) {  // as always, no other thread, no interrupts
        uint32_t quotient[2], rest[2], flags = 0;
        KIRQL before = level == 1 ? KeRaiseIrqlToDpcLevel() : 0;
        if (level == 2) __asm__ volatile("cli");
        const bool first = test_division(7, &quotient[0], &rest[0]), second = test_division(-7, &quotient[1], &rest[1]);
        const bool kept = first && second;
        const uint32_t now = KeGetCurrentIrql();
        __asm__ volatile("pushfl\n\tpopl %0" : "=r"(flags));
        if (level == 1) KfLowerIrql(before);
        if (level == 2) __asm__ volatile("sti");
        const bool right = !quotient[0] && rest[0] == 7 && quotient[1] == ~0u && rest[1] == static_cast<uint32_t>(-7);
        gxb_log("divide test %d: numbers %s, x87 and SSE %s, level %u, interrupts %s", level, right ? "right" : "WRONG", kept ? "kept" : "LOST", now,
                flags & 0x200 ? "on" : "off");
    }
    const uint64_t start = gxb_time_ns();
    for (int i = 0; i < 1000; ++i) {
        int a = i, by = 0;
        __asm__ volatile("calll _gxb_divide_test" : "+a"(a), "+c"(by) : : "edx", "cc");
    }
    gxb_log("divide test: 1000 divisions by 0 in %u us", static_cast<uint32_t>((gxb_time_ns() - start) / 1000));
}
__attribute__((noinline)) static void test_inner(unsigned kind) {
    static KEVENT never;
    switch (kind) {
        case 0: *reinterpret_cast<volatile int*>(4) = 1; break;
        case 1: __asm__ volatile("ud2"); break;
        case 2: zero = 1 / zero; break;
        case 3: zero = test_deep(0); break;
        case 4: gxb_fatal("test: pool scene is full, asked 1000, free 10"); break;
        case 5: reinterpret_cast<void (*)()>(zero + 0x10)(); break;  // a call through a bad pointer
        case 6: for (;;) __asm__ volatile("pause"); break;           // hang, busy
        case 7:                                                      // hang, waiting
            KeInitializeEvent(&never, NotificationEvent, FALSE);
            KeWaitForSingleObject(&never, Executive, KernelMode, FALSE, nullptr);
            break;
        case 8: KeRaiseIrqlToDpcLevel(); *reinterpret_cast<volatile int*>(4) = 1; break;
        case 9: {                                                    // with the heap in pieces
            char* block = static_cast<char*>(HeapAlloc(GetProcessHeap(), 0, 64));
            memset(block - 256, 0xEE, 1024);
            *reinterpret_cast<volatile int*>(4) = 1;
            break;
        }
        case 10: RtlAssert(const_cast<char*>("test"), const_cast<char*>(__FILE__), __LINE__, nullptr); break;
        case 11: test_divisions(); break;  // no crash
    }
    __asm__ volatile("");
}
__attribute__((noinline)) static void test_middle(unsigned kind) {
    test_inner(kind);
    __asm__ volatile("");
}
__attribute__((noinline)) static void test_outer(unsigned kind) {
    test_middle(kind);
    __asm__ volatile("");
}
void gxb_crash_test(int kind) {
    static bool divided_once;  // this one comes back, and the button is still held
    if (kind == 11 && divided_once) return;
    divided_once = kind == 11;
    gxb_log("crash test %d", kind);
    gxb_log_flush();
    test_outer(static_cast<unsigned>(kind));
    __asm__ volatile("");
}
#endif

}

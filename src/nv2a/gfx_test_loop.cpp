// SPDX-License-Identifier: GPL-3.0-or-later
//
// Runs the graphics test on the console: memory, the driver, GXInit, then page after page until the caller ends the
// program. Only called in builds with GXB_GFX_TEST=1; the linker drops it from all others.
#include <stdio.h>
#include <xtl.h>

#include "gxb/clock.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/pad.h"
#include "nv2a/device.h"
#include "nv2a/gfx_test.h"
#include "nv2a/gfx_test_ways.h"

namespace gxb {
namespace nv2a {

char test_where[40];

namespace {

struct Average {              // over half a second, or nobody can read it
    uint32_t frames, frame_us, cpu_us, wait_us, push;
    void add(const Frame& f) {
        frames++, frame_us += f.frame_us, cpu_us += f.cpu_us, push += f.push_bytes;
        for (uint32_t us : f.wait_us) wait_us += us;
    }
};

// --- page 12's ways -------------------------------------------------------------------------------------
#define WAYS_FILE "E:\\UDATA\\" GXB_TITLE_ID_TEXT "\\bends.txt"
constexpr BendCopy kBends[TestWays::COUNT] = {BEND_565, BEND_8888, BEND_LINEAR};
enum { kPassed = 60, kWasThere = 10 };    // pictures without an error: it has passed; when the page is left early
TestWays ways;
unsigned way_pictures;
char way_title[40], way_states[64];

bool read_ways() {
    char text[32];
    DWORD bytes = 0;
    HANDLE file = CreateFileA(WAYS_FILE, GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    if (!ReadFile(file, text, sizeof text, &bytes, nullptr)) bytes = 0;
    CloseHandle(file);
    return ways.begin(text, bytes);
}
void write_ways() {
    char text[TestWays::HEAD + TestWays::COUNT];
    DWORD bytes = 0;
    ways.file(text);
    HANDLE file = CreateFileA(WAYS_FILE, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH, nullptr);
    const bool done = file != INVALID_HANDLE_VALUE && WriteFile(file, text, sizeof text, &bytes, nullptr) && bytes == sizeof text && FlushFileBuffers(file);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (!done) log_line("test: " WAYS_FILE " can't be written: after a stop the next start tries the same again");
}
void say_way() {
    snprintf(way_title, sizeof way_title, "WAY %u: %s", ways.now + 1, kTestWays[ways.now]);
    int used = 0;
    for (unsigned i = 0; i < TestWays::COUNT; i++) {
        const char* const word = ways.is[i] == TestWays::PASSED ? "PASSED" : ways.is[i] == TestWays::STOPPED ? "STOPPED THE CHIP" : ways.is[i] == TestWays::TRYING ? "NOW" : "NEW";
        used += snprintf(way_states + used, sizeof way_states - static_cast<size_t>(used), "%s%u %s", i ? ", " : "", i + 1, word);
    }
    test_way = way_title, test_way_states = way_states;
}
void set_way(char state, const char* word) {
    ways.is[ways.now] = state;
    write_ways();
    say_way();
    log_line("test: way %u, %s: %s", ways.now + 1, kTestWays[ways.now], word);
}
// Before the first picture with it. The word that it is being tried is on the disk then
void try_way() {
    way_pictures = 0;
    bend_copy = kBends[ways.now];
    if (ways.is[ways.now] == TestWays::PASSED) say_way();
    else set_way(TestWays::TRYING, "tried now");
    snprintf(test_where, sizeof test_where, "PAGE %u, %s", test_bent_page() + 1, way_title);
}
void leave_way() {
    if (ways.is[ways.now] == TestWays::TRYING) set_way(way_pictures >= kWasThere ? TestWays::PASSED : TestWays::NEW, "left before it was sure");
    // The other pages, such as the water, take one only if the chip has had it
    if (ways.is[ways.now] != TestWays::PASSED) bend_copy = BEND_LINEAR;
}
void way_drawn() {
    if (++way_pictures == kPassed && ways.is[ways.now] == TestWays::TRYING) set_way(TestWays::PASSED, "the chip takes it");
}

void at_page(unsigned page) {
    snprintf(test_where, sizeof test_where, "PAGE %u %s", page + 1, test_name(page));
    log_line("test: page %u, %s", page + 1, test_name(page));
}
unsigned tenths(uint32_t us, uint32_t frames) { return static_cast<unsigned>((us / frames + 50) / 100); }

}  // namespace

void test_run(int (*next)()) {
    if (!device_start(kTestCopies)) return;
    // The game isn't loaded in these builds, so the part of "frame" that it would use is free.
    void* const fifo = gxb_mem_take_pages("frame", "test, as the FIFO", GXB_POOL("frame", gx::kFifoUsed + 64), GXB_MEM_CACHED);
    TestMemory m = {nullptr, 0, kTestMemory};
    m.at = static_cast<uint8_t*>(gxb_mem_take("frame", "test pictures and meshes", GXB_POOL("frame", kTestMemory), 0, GXB_MEM_COMBINED));
    m.gpu = gxb_gpu_address(m.at);
    if (!test_load(m, fifo, gx::kFifoUsed + 64)) return log_line("test: kTestMemory is too small");

    char status[64] = "";
    Average now = {}, page_sum = {};
    unsigned page = 0, frames = 0;
    bool by_hand = false;
    const unsigned long long start = gxb_time_ns();
    unsigned long long since = start;
    if (read_ways()) page = test_bent_page();        // the last start stopped there
    if (ways.is[ways.now] == TestWays::PASSED) bend_copy = kBends[ways.now];
    at_page(page);
    if (page == test_bent_page()) try_way();
    uint32_t held = 0;
    for (;;) {
        const unsigned long long t = gxb_time_ns();
        const unsigned on_page = static_cast<unsigned>((t - since) / 1000000000u);
        int move = next();
        by_hand |= move != 0;
        if (!by_hand && on_page >= (page ? 10 : 20)) move = 1;
        const uint32_t pad = gxb_pad_any(), pressed = pad & ~held;
        held = pad;
        if (page == test_bent_page() && !move && pressed & GXB_PAD_X) {
            by_hand = true;
            leave_way(), ways.next(), try_way();
        }
        if (move) {
            if (page == test_bent_page()) leave_way();
            const Average& a = page_sum;
            if (a.frames)
                log_line("test: page %u: %u frames, frame %u us, cpu %u us, waits %u us, push %u bytes on average",
                         page + 1, static_cast<unsigned>(a.frames), static_cast<unsigned>(a.frame_us / a.frames), static_cast<unsigned>(a.cpu_us / a.frames),
                         static_cast<unsigned>(a.wait_us / a.frames), static_cast<unsigned>(a.push / a.frames));
            report();
            page = (page + test_pages() + static_cast<unsigned>(move)) % test_pages();
            page_sum = {};
            since = t;
            at_page(page);
            if (page == test_bent_page()) try_way();
        }
        test_draw(page, static_cast<float>(static_cast<double>(t - start) * 1e-9), status);
        if (page == test_bent_page()) way_drawn();
        now.add(last);
        if (frames++ > 1) page_sum.add(last);        // the first ones include loading
        if (frames == 3) {
            log_line("test: what a hang would log, to see that it can:");
            dump(gxb_log);
        }
        if (now.frames < 30) continue;
        const unsigned f = tenths(now.frame_us, now.frames), c = tenths(now.cpu_us, now.frames), w = tenths(now.wait_us, now.frames);
        snprintf(status, sizeof status, "%u.%u MS CPU %u.%u WAIT %u.%u PUSH %uK TILES %s", f / 10, f % 10, c / 10, c % 10, w / 10, w % 10,
                 static_cast<unsigned>(now.push / now.frames / 1024), tiled ? "OK" : "BAD");
        now = {};
    }
}

}  // namespace nv2a
}  // namespace gxb

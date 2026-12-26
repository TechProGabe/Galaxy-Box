// SPDX-License-Identifier: GPL-3.0-or-later
//
// Runs the graphics test on the console: memory, the driver, GXInit, then page after page until the caller ends the
// program. Only called in builds with GXB_GFX_TEST=1; the linker drops it from all others.
#include <stdio.h>

#include "gxb/clock.h"
#include "nv2a/device.h"
#include "nv2a/gfx_test.h"

namespace gxb {
namespace nv2a {

namespace {

struct Average {              // over half a second, or nobody can read it
    uint32_t frames, frame_us, cpu_us, wait_us, push;
    void add(const Frame& f) {
        frames++, frame_us += f.frame_us, cpu_us += f.cpu_us, push += f.push_bytes;
        for (uint32_t us : f.wait_us) wait_us += us;
    }
};
unsigned tenths(uint32_t us, uint32_t frames) { return static_cast<unsigned>((us / frames + 50) / 100); }

}  // namespace

int test_run(void (*log)(const char* line), int (*next)()) {
    if (!device_start(log, kTestCopies)) return 1;
    // GXB_NOT_A_POOL: only in test builds, where no game is loaded. The game brings this block itself.
    void* const fifo = VirtualAlloc(nullptr, gx::kFifoUsed + 64, MEM_COMMIT, PAGE_READWRITE);
    TestMemory m = {nullptr, 0, kTestMemory};
    m.at = device_memory("the test's textures and meshes", m.bytes, &m.gpu);
    if (!fifo || !m.at) return log_line("test: out of memory"), 1;
    if (!test_load(m, fifo, gx::kFifoUsed + 64)) return log_line("test: kTestMemory is too small"), 1;

    char status[64] = "";
    Average now = {}, page_sum = {};
    unsigned page = 0, frames = 0;
    bool by_hand = false;
    const unsigned long long start = gxb_time_ns();
    unsigned long long since = start;
    log_line("test: page 1, %s", test_name(0));
    for (;;) {
        const unsigned long long t = gxb_time_ns();
        const unsigned on_page = static_cast<unsigned>((t - since) / 1000000000u);
        int move = next();
        by_hand |= move != 0;
        if (!by_hand && on_page >= (page ? 10 : 20)) move = 1;
        if (move) {
            const Average& a = page_sum;
            uint32_t pixels = 0;
            query_result(1, &pixels);
            if (a.frames)
                log_line("test: page %u: %u frames, frame %u us, cpu %u us, waits %u us, push %u bytes on average; %u pixels passed the depth test",
                         page + 1, static_cast<unsigned>(a.frames), static_cast<unsigned>(a.frame_us / a.frames), static_cast<unsigned>(a.cpu_us / a.frames),
                         static_cast<unsigned>(a.wait_us / a.frames), static_cast<unsigned>(a.push / a.frames), static_cast<unsigned>(pixels));
            report();
            page = (page + test_pages() + static_cast<unsigned>(move)) % test_pages();
            page_sum = {};
            since = t;
            log_line("test: page %u, %s", page + 1, test_name(page));
        }
        // All of the frame counted, to see that visibility tests work beside the GX layer (for G14)
        query_begin();
        test_draw(page, static_cast<float>(static_cast<double>(t - start) * 1e-9), status);
        query_end(1);
        now.add(last);
        if (frames++ > 1) page_sum.add(last);        // the first ones include loading
        if (frames == 3) {
            log_line("test: what a hang would log, to see that it can:");
            dump(log);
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

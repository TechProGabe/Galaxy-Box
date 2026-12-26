// SPDX-License-Identifier: GPL-3.0-or-later
//
// Memory the GPU may still read is given back only when it has gone past it (card M05). The layer knows which draws read what,
// src/sdk/gx/draw.cpp; here is the waiting.
//
// Scenes are taken down by a worker while main goes on drawing, so this runs beside the thread that draws. By the Wii's rules
// (docs/threads.md) a less important thread runs only while main sleeps. Main sleeps between pictures, or inside the layer, where it
// waits for the GPU with a draw half done: then this one tries again a little later.
#include <stdint.h>

#include "gxb/clock.h"
#include "gxb/gpu.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "sdk/gx/backend.h"

extern "C" {
struct OSThread;
OSThread* OSGetCurrentThread(void);
long OSGetThreadPriority(OSThread* thread);
int OSSetThreadPriority(OSThread* thread, long priority);
int OSDisableInterrupts(void);
int OSRestoreInterrupts(int on);
void OSSleepTicks(long long ticks);
}

namespace {

constexpr long kMain = 16;
constexpr long long kRest = GXB_OS_TICKS_PER_SECOND / 5000;

}  // namespace

void gxb_gpu_let_go(const void* start, long bytes) {
    if (bytes <= 0 || !start || !gxb_gpu_can_see(start)) return;
    OSThread* const me = OSGetCurrentThread();
    if (!me) return;  // before the game's threads there is nothing drawn
    // A more important thread may have stopped main in the middle of a draw. Behind main in the queue it runs when main sleeps.
    const long priority = OSGetThreadPriority(me);
    if (priority < kMain) OSSetThreadPriority(me, kMain + 1);

    uint32_t fence = 0;
    gxb::gx::LetGo state;
    for (;;) {
        const int on = OSDisableInterrupts();
        state = gxb::gx::gx_let_go(start, static_cast<uint32_t>(bytes), gxb_gpu_address(start), &fence);
        OSRestoreInterrupts(on);
        if (state != gxb::gx::LET_GO_BUSY) break;
        OSSleepTicks(kRest);
    }
    if (state == gxb::gx::LET_GO_WAIT) {
        const uint64_t from = gxb_time_ns();
        while (!gxb::gx::gx_passed(fence)) OSSleepTicks(kRest);  // for ever if the GPU hangs; then no picture comes, and the watchdog reports
        gxb_log("gpu: %u us until it was done with %u KB", static_cast<unsigned>((gxb_time_ns() - from) / 1000), static_cast<unsigned>(bytes / 1024));
    }
    if (priority < kMain) OSSetThreadPriority(me, priority);
}

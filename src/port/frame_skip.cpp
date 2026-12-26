// SPDX-License-Identifier: GPL-3.0-only
//
// Work that a step leaves out because no picture shows it (O07). docs/performance.md, "What an undrawn step leaves out", says what and
// why nobody misses it. The rule: whatever a step puts off is done by the next step that is drawn, or by the first who asks for it.
#include "gxb/frame.h"

extern "C" void* OSGetCurrentThread(void);

namespace {

void* undrawn;  // the game's main thread while its step isn't the last before a picture, otherwise null
bool whole;

}  // namespace

extern "C" {

void gxb_frame_step(int left) { undrawn = left > 1 && !whole ? OSGetCurrentThread() : nullptr; }

// A worker that builds the next scene meanwhile makes models that may be calculated once and never again.
int gxb_frame_undrawn(void) { return undrawn && undrawn == OSGetCurrentThread(); }

void gxb_frame_whole_steps(int on) { whole = on != 0; }

}  // extern "C"

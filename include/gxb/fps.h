// SPDX-License-Identifier: GPL-3.0-only
//
// The FPS counter: pictures per second in the top left corner, for the setting fps_counter. src/port/fps.cpp.
#pragma once

#include "gxb/gpu.h"

// The rectangles of a number up to 99, dark behind and white digits. At most GXB_FPS_FILLS. Returns how many
enum { GXB_FPS_FILLS = 15 };
unsigned gxb_fps_fills(unsigned number, GxbFill* to);

// One more picture at this time. Returns the number to show: pictures in the last half second and more, times their rate
unsigned gxb_fps_count(unsigned long long now_ns);

void gxb_fps_install(void);

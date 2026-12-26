// SPDX-License-Identifier: GPL-3.0-only
//
// A script plays instead of the controller, and can start any stage (H03). Only in developer builds:
//   GXB_DEVELOPER=1 python3 tools/build.py
// The format is in docs/testing.md, "Pad scripts". Built-in types only, so that files on either side can include it.
#pragma once

#ifndef GXB_DEVELOPER
#define GXB_DEVELOPER 0
#endif

#if GXB_DEVELOPER
extern "C" {
void gxb_autopad_start(void);  // reads D:\script.txt. Without the file everything is as in a normal build
int gxb_autopad_on(void);      // a script plays. Then the saves are in memory only, and start empty

// For src/hw/pad.cpp, once at each read of the pads
struct GxbScriptPad {
    unsigned buttons;          // GXB_PAD_ bits
    float stick[4];            // left x, left y, right x, right y
};
const struct GxbScriptPad* gxb_autopad_read(void);

// Between the port's part (autopad.cpp) and the game's (autopad_game.cpp)
void gxb_autopad_step(void);                          // the game's next step begins
void gxb_autopad_place(const char* name);             // the game is there. The first time counts
int gxb_autopad_stage(const char* name, int scenario);  // 1: asked for. 0: not now. -1: there is no such stage
}
#endif

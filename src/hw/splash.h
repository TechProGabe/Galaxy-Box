// SPDX-License-Identifier: GPL-3.0-only
//
// The loading screen (U05) on the console: src/port/splash/scene.h with a clock, the chip and the screen. Before the game's own thread exists, on
// the main thread only, called by main.cpp.
#pragma once

namespace gxb::splash {

// After video::open(true), and before nv2a::device_start(). It costs no memory: the vertices are in the block that the driver
// takes for its vertex ring afterwards, the words in the last 7 KB of the game's MEM2, which nobody uses before the game starts.
// False: no memory for the game. Then the first loading screen has to do. `note`: what to say while there is no step. May be null.
__attribute__((noinline)) bool open(bool wide, const char* note);

// `progress`: 0 to 1000. Draws a picture if the one before is on the screen, else it only keeps what it was told: it never waits, so
// it can be called as often as wanted while something loads. Not so with an `error`, whose caller waits for a button: then it waits
// for the display. `step` null: the note. The texts have to stay where they are.
void show(const char* step, int progress, const char* error);

// A damaged piece of what is loading: it burns red from now on.
void damaged(int progress);

// The first line still stands under the closed cube, for 2.4 seconds: the time to ask for a check.
bool begins();

// Loading is over: fills the disc until the cube has burst and the screen has been up for 5.6 seconds, dives into it and leaves its
// last, dim picture on the screen and the chip idle. Afterwards the memory is free, and nothing here may be called again.
__attribute__((noinline)) void finish();

}  // namespace gxb::splash

// SPDX-License-Identifier: GPL-3.0-only
//
// The loading screen (U05) on the console: scene.h with a clock, the chip and the screen. Before the game's own thread exists, on
// the main thread only. src/hw/main.cpp calls it.
#pragma once

namespace gxb::splash {

// After video::open(true), and before nv2a::device_start(). Borrows scene.h's kMemory from the end of the game's MEM2, which nobody
// uses before the game starts, so it costs nothing. False: no memory for the game. Then the first loading screen has to do.
bool open(bool wide);

// `progress`: 0 to 1000. Draws a picture if the one before is on the screen, else it only keeps what it was told: it never waits, so
// it can be called as often as wanted while something loads. Not so with an `error`, whose caller waits for a button: then it waits
// for the display. The texts have to stay where they are.
void show(const char* step, int progress, const char* error);

// Loading is over: fills the galaxy until the screen has been up for 2 seconds, or `skip` says so, dives into it and leaves both
// buffers black and the chip idle. Afterwards the memory is free, and nothing here may be called again.
void finish(bool (*skip)());

}  // namespace gxb::splash

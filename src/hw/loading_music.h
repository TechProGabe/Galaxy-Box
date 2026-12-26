// SPDX-License-Identifier: GPL-3.0-only
//
// Music for the loading screen (U05): LOADING.GXM beside default.xbe, made by tools/loading_music.py. For src/hw/splash.cpp, on the main
// thread, before the game's sound begins.
#pragma once

namespace gxb::splash::music {

constexpr float kFadeIn = 1.0f, kFadeOut = 0.7f;  // seconds

// Fades in. Only the first call does anything, and nothing happens without the file, without sound, or with the music's volume at 0.
void play();
void work(float seconds);  // with each picture: `seconds` since the last one. Reads the next piece when one is over, in about 30 ms
void fade_out();
bool playing();            // it can still be heard
// Whatever it does: silence. The sound chip and its memory are then as gxbAudioStart() left them
void close();

}  // namespace gxb::splash::music

// SPDX-License-Identifier: GPL-3.0-or-later
//
// The host build has no sound: src/hw/audio.cpp without a chip. The game's sound system runs all the same.
#if GXB_HOST
#include "gxb/audio.h"
#include "gxb/game_audio.h"

float gxbMasterLevel = 1.0f;  // voices.cpp has it, which needs the game's sound system

extern "C" {

int gxb_audio_open(void*, unsigned int) { return 0; }
int gxb_audio_is_open(void) { return 0; }
int gxb_audio_stuck(void) { return 0; }
void gxb_audio_close(void) {}
void gxb_audio_rest(void) {}
int gxb_audio_start(const GxbWave*, const GxbSound*) { return -1; }
void gxb_audio_set(int, const GxbSound*) {}
int gxb_audio_playing(int) { return 0; }
int gxb_audio_start_together(const GxbWave*, const GxbSound*) { return -1; }
void gxb_audio_hold(int) {}
void gxb_audio_go(int) {}
int gxb_audio_place(int) { return -1; }
int gxb_audio_resting(int) { return 0; }
void gxb_audio_stop(int) {}
void gxb_audio_finish(int) {}
void gxb_audio_master(unsigned short) {}
void gxb_audio_work(void) {}
void gxb_audio_stats(GxbAudioStats* out) { *out = {}; }

}  // extern "C"
#endif

// SPDX-License-Identifier: GPL-3.0-only
//
// Where the game is, and starting any stage of it: for the list of stages (src/port/stage_list.h) and, in developer builds, for scripts
// (gxb/autopad.h). src/port/stages_game.cpp. Built-in types only, so that files on either side can include it.
#pragma once

extern "C" {
void gxb_stages_step(void);  // the game's next step begins
int gxb_stages_run(void);    // a scene runs: nothing is being loaded
int gxb_stages_start(const char* name, int scenario);  // 1: asked for. 0: not now. -1: there is no such stage

// Every change of the scene (the patch of GameSequenceProgress.cpp). 1: it isn't carried out, the list of stages opens instead
int gxb_stage_list_move(unsigned type, const char* stage, int scenario);
}

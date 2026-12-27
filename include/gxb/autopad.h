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
void gxb_autopad_again(const char* name);             // the same for what comes again: name1, name2 and so on
int gxb_autopad_stage(const char* name, int scenario);  // 1: asked for. 0: not now. -1: there is no such stage
void gxb_autopad_miss(void);                          // Mario loses a life, as if he had fallen out of the stage
void gxb_autopad_star(void);                          // the star that the stage is played for is won, and the stage left for it
int gxb_autopad_runs(void);                           // a scene runs: nothing is being loaded

// Plays by itself from here on (Q03, src/port/roam.cpp)
enum { GXB_ROAM_WARPS = 1,   // Mario is also set down at places he hasn't been at
       GXB_ROAM_HOME = 2 };  // he comes back to the stage he began in, however he got out of it
void gxb_roam(int seed, int ways);
void gxb_roam_step(void);                       // once in each step of the game
int gxb_roam_pad(struct GxbScriptPad* pad);     // at each read of the pads: 0 if it doesn't play
void gxb_roam_fault(const char* what);          // for tests of tools/owner/roam.py: crash, hang, leak or speed

// Where the game is, for a line in the log: "<stage>:<scenario>, step 512, after <stage>:<scenario>". Gives a number of its own for each scene
unsigned gxb_autopad_where(char* text, unsigned size);
void gxb_autopad_begins(const char* stage, int scenario);  // a scene runs from this step on

// The state of this thread's floating point units, for such a line: control and tag word of the old one, MXCSR of the new one. What MMX
// or an interrupt left behind is in the tags, ffff if there is nothing. 1: the modes are as gxb_float_mode_set made them
int gxb_autopad_float(unsigned* control, unsigned* tags, unsigned* sse);

// For the game's file loader: something is about to be read from the disk. While a scene runs that makes the picture wait, so it is
// logged: "[late] <stage> <file>" (docs/memory.md, "What loads when"). Any thread
void gxb_late_file(const char* path);

// The list of stages (H08, src/port/stage_list.h). Every change of the scene (the patch of GameSequenceProgress.cpp). 1: it isn't carried out, the list opens instead
int gxb_stage_list_move(unsigned type, const char* stage, int scenario);

// The state hash (H04): src/port/statehash.cpp makes it, autopad.cpp keeps it in the file state.bin
enum { GXB_STATE_PAD, GXB_STATE_RANDOM, GXB_STATE_GAME, GXB_STATE_PLAYER, GXB_STATE_PLACES, GXB_STATE_SPEEDS, GXB_STATE_STATES, GXB_STATE_CAMERA,
       GXB_STATE_PARTS };
struct GxbStateRecord {        // as in the file, little-endian
    unsigned scene, step;      // counted from 1 since the start, and from 0 since the scene runs
    unsigned actors;
    unsigned part[GXB_STATE_PARTS];
};
void gxb_statehash_step(void);     // the state as the last step left it
void gxb_statehash_details(void);  // all of it, for a script's "state" line
const struct GxbScriptPad* gxb_autopad_last(void);  // what the last read gave
void gxb_autopad_scene(unsigned number, const char* scene, const char* stage);
void gxb_autopad_record(const struct GxbStateRecord* record);
void gxb_autopad_details(const char* line, unsigned length);
}
#endif

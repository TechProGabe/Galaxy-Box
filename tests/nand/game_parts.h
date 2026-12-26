// SPDX-License-Identifier: GPL-3.0-only
//
// Between test_game.cpp, which has this computer's headers, and game_parts.cpp, which has the game's.
#pragma once

extern "C" {

// --- game_parts.cpp
void game_start(void);        // what GameSystem makes: NANDManager and SaveDataHandleSequence
void game_new_sequence(void);  // the program starts again, on the same thread
void game_frame(void);        // one frame of the game's save classes
void game_rest(void);         // 0.1 ms for the other threads
int game_active(void);
int game_result(void);        // SaveDataHandleSequence::_24: 2 done, 3 given up
void game_load(void);
void game_save(int ask);      // with the question first, or right away
void game_set(unsigned value);  // what there is to save
unsigned game_get(void);
void game_take(void);         // from what was loaded
int game_can_quit(void);      // isPermitToReset and isPreparedReset

// The window that is on the screen: 0 none, 1 a key closes it, 2 it stays, 3 yes and no.
int game_window(void);
const char* game_window_name(void);  // the message the game asked for
const wchar_t* game_window_text(int which);  // ours on it: 0 the text, 1 yes, 2 no; null if it is the disc's
void game_press(int yes);
extern int game_wants_menu;

// --- test_game.cpp
void test_fail(const char* what);
void* test_memory(unsigned long bytes);

}

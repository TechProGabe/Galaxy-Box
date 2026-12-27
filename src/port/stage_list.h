// SPDX-License-Identifier: GPL-3.0-only
//
// The list of stages (H08), only in developer builds. With "Debug mode" on in the options, X and Y together at the title open it over the game. A stage that was started from
// it comes back to it, however it ends. docs/testing.md, "The list of stages".
//
// Three parts, all with built-in types here, so that files on either side can include it:
//   stage_list.cpp        the list itself: what the buttons do, the loop that holds the program, visits and their lines in the log
//   stage_list_draw.cpp   what it looks like
//   stage_list_game.cpp   what it has to know of the game, and to ask of it
#pragma once

#include "gxb/autopad.h"

#if GXB_DEVELOPER

#include "gxb/options.h"

namespace gxb {

struct StageRow {
    const char* name;  // the game's own text, which stays where it is
    int scenarios;     // at least 1
};
constexpr int kStagesMost = 64;  // the game has room for no more either

enum class StageListEvent { kNone, kStart, kClose };

class StageList {
public:
    // The cursor stays where it was. `held`: what is down now, which counts for nothing until it was let go.
    void open(int count, const StageRow* rows, unsigned held);
    StageListEvent update(const OptionsInput& input, uint32_t now_ms);
    bool changed() {  // since the last call
        const bool was = changed_;
        changed_ = false;
        return was;
    }
    const StageRow* rows() const { return rows_; }
    int count() const { return count_; }
    int cursor() const { return cursor_; }
    int top() const { return top_; }
    int scenario() const { return scenario_; }
    bool luigi() const { return luigi_; }  // or Mario. Stays until Y is pressed again

private:
    void move(int by, bool round);
    const StageRow* rows_ = nullptr;
    int count_ = 0, cursor_ = 0, top_ = 0, scenario_ = 1;
    unsigned before_ = 0, direction_ = 0;
    uint32_t repeat_at_ = 0;
    bool changed_ = false, luigi_ = false;
};

constexpr int kStageLines = 11;  // rows on the screen

struct StageListWords {     // of the row under the cursor
    char galaxy[34];        // the disc's names in its language; empty when there are none
    char scenario[34];
    unsigned lacks_kb;      // what the stage needs beyond a console's memory, as measured; 0: it fits, or nobody knows
    bool back;              // after a stage: B goes to the title
    bool saves_off;         // a stage was started from the list before
};

// Into 640x480 XRGB pixels; `pitch` is in bytes.
void stage_list_draw(uint32_t* pixels, uint32_t pitch, const StageList& list, const StageListWords& words);
// One small line over the title. With the saves off it says so, also over the file select, where there's no list
void stage_list_hint(uint32_t* pixels, uint32_t pitch, bool title, bool saves_off);

}  // namespace gxb

extern "C" {

// --- the port's part, called by the game's ---
// The game's next step begins. 1: the title waits for A and B; 2: the rest of the title and of the file select; 0: anywhere else
void gxb_stage_list_step(int where);
// The game's scene runs since this step
void gxb_stage_list_scene(const char* stage, int scenario);

// --- called from src/port/options/game.cpp between two pictures ---
void gxb_stage_list_between(const GxbOptionsHost* host);
void gxb_stage_list_held(void);  // the options were open: that picture was no slow one
void gxb_stage_list_install(void);

// --- the game's part ---
int gxb_stage_list_rows(gxb::StageRow* rows, int most);
void gxb_stage_list_names(const char* stage, int scenario, char* galaxy, char* name, unsigned size);
int gxb_stage_list_can_leave(void);  // a scene runs, and nothing is being changed or saved
int gxb_stage_list_start(const char* stage, int scenario);  // as gxb_autopad_stage()
void gxb_stage_list_player(int luigi);  // whose game it is, only in memory. Before the start: the next scene loads his files
void gxb_stage_list_title(void);

// src/sdk/nand/nand.cpp: from now on the game's saves are read, and never written. For good
void gxb_save_off(void);
}
#endif

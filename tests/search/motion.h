// SPDX-License-Identifier: GPL-3.0-or-later
// "Is this animation running?" (O15): what test_search.cpp asks of the game's code as it was and as it is.
#pragma once

struct Motion {
    // The animations: Mario's own table and his files, a made-up table with equal names and equal hashes, or none, as other actors have
    enum Table { MARIO, LUIGI, MADE_UP, NO_TABLE, TABLES };
    const char* (*name)(int table, int number);  // of the table's animations, then of its files. Null after the last
    int (*groups)(int table);
    // What runs in the player and in the upper body's. -1: nothing, -2: a single file, which is `file` (-1: one that the actor hasn't),
    // -3: the same in a group of the player's own
    void (*set)(int table, int current, int file, bool has_upper, int upper);
    bool (*mario)(const char* name);   // MarioModule::isAnimationRun()
    bool (*player)(const char* name);  // XanimePlayer::isRun()
    unsigned (*hash)(const char* name);
    // Every name that the game's source asks for in a literal, asked in the same way. Null after the last
    const char* (*literal)(int number, bool* runs, unsigned* hash);
};
extern const Motion old_motion, new_motion;

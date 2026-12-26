// SPDX-License-Identifier: GPL-3.0-or-later
// What test_search.cpp asks of both sides, the game's files as they were and as they are.
#pragma once

struct Answer {
    const char *start, *moving, *stop;  // the text itself, not where it is: the two sides have their own
    int steps;
    bool riddle, in_sounds, in_any;
    bool operator==(const Answer& o) const;
};

struct Side {
    Answer (*effect)(const char* name);
    // The number of the area manager for a name, if there are `count` managers. `count`: none
    int (*manager)(const char* name, int count);
    const char* (*manager_name)(int number);     // null after the last
    const char* (*effect_name)(int table, int number);
    // The Remote or Nunchuk: samples a step, then everything that a caller can get
    void (*feed)(const float (*samples)[3], int count, bool nunchuk);
    void (*forget)();
    void (*read)(float* out, int past);          // 3 + 3 numbers, then: valid, past valid, stationary
    bool (*balanced)();
    // A table of sounds: names, their hashes, where each of the 17 kinds starts
    void (*sounds)(const char* const* names, const unsigned* hashes, int count, const unsigned* kinds);
    unsigned (*sound)(const char* name, unsigned hash);  // the ID
};

extern const Side old_side, new_side;

// SPDX-License-Identifier: GPL-3.0-or-later
//
// The voices of a movie (G15): two sides from a short ring that the audio thread keeps filled. docs/audio.md, "The sound of a movie".
#pragma once

#include "sdk/thp/movie.h"

namespace gxb::thp {

// All in one, because there is one movie at a time. Main writes, the audio thread reads; `movie` last.
struct Sound {
    Movie* volatile movie;             // null: none, and nothing of the last one is touched any more
    volatile unsigned serial;          // another for each movie
    volatile unsigned long long step;  // gxb_time_ns() of the game's last step: when it stands still, so does the movie
    volatile float volume;             // 0 to 1, as loud as the samples are
    volatile bool mono;
};
extern Sound sound;

void sound_round();  // the audio thread, in each of its rounds
// Where in the movie the sound is that is heard now, in 256ths of a frame. False: there is none to go by.
bool sound_heard(unsigned long long now, unsigned* where);
unsigned sound_restarts();  // how often the ring and the chip have lost each other, since boot

}  // namespace gxb::thp

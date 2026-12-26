// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sound that the CPU makes, played by ordinary voices: a short loop in the reserved part of the sample memory, written ahead of the
// place where the chip is and silenced behind it. So a thread that comes late is heard as a gap, and not as old sound once more.
// For the reverb, the Remote's speaker and movies, on the audio thread.
#pragma once

#include "gxb/audio.h"

namespace gxb {

class Ring {
public:
    static constexpr int kMostSides = 2;

    // `address` in the sample memory, `blocks` of 64 samples for each side, `lead` of them written before the voices begin. `hertz`: how
    // fast it is played, about.
    constexpr Ring(unsigned address, int blocks, int sides, int lead, int hertz)
        : address_(address), blocks_(blocks), sides_(sides), lead_(lead), half_ns_(static_cast<unsigned>(blocks * 32) * 1000000000ull / static_cast<unsigned>(hertz)) {}

    bool start(const GxbSound* sounds);  // one for each side. False: no voice is free
    void stop();
    bool on() const { return voices_[0] >= 0; }
    void set(const GxbSound* sounds);
    void put(const short* const* sides);  // the next 64 samples of each side
    // Once in each round: looks where the chip is and silences what it has played. When the two have lost each other, it begins again.
    // False: the chip didn't say.
    bool look(bool lost);
    int ahead() const { return static_cast<int>(written_ - played_); }  // blocks between the chip and the next put()
    unsigned written() const { return written_; }  // blocks since start(): the number of the next one
    unsigned played() const { return played_; }    // and of the one that the chip is in
    unsigned restarts() const { return restarts_; }
    void speed(int hertz) { half_ns_ = static_cast<unsigned>(blocks_ * 32) * 1000000000ull / static_cast<unsigned>(hertz); }  // before start()

private:
    void again();
    unsigned at(int side, unsigned block) const;

    unsigned address_;
    int blocks_, sides_, lead_;
    unsigned long long half_ns_;  // half a round
    int voices_[kMostSides] = {-1, -1};
    int index_[kMostSides] = {};
    unsigned written_ = 0, played_ = 0, cleared_ = 0;  // counted on, not round
    unsigned long long looked_ = 0;
    unsigned restarts_ = 0;
};

}  // namespace gxb

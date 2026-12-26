// SPDX-License-Identifier: GPL-3.0-or-later
//
// When the sequencer's steps are due. A step is 80 samples at the Wii's output rate, 2,497,777 + 2,428,881 / 3,202,847 ns, and it
// is counted exactly: after ten minutes or ten hours a step still begins within a nanosecond of where it belongs. Time comes from
// gxb_time_ns(), the clock that the picture uses too, and never from the chip, whose crystal is another one.
#pragma once

#include "gxb/audio.h"

namespace gxb::steps {

constexpr unsigned kSamples = 80;
constexpr unsigned kFrame = 7;  // the Wii's DAC worked in pieces of 7 steps
constexpr unsigned long long kUnits = kSamples * 1000000000ull * GXB_AUDIO_RATE_DEN;
constexpr unsigned kWhole = static_cast<unsigned>(kUnits / GXB_AUDIO_RATE_NUM);
constexpr unsigned kPart = static_cast<unsigned>(kUnits % GXB_AUDIO_RATE_NUM);
static_assert(kWhole == 2497777 && kPart == 2428881, "80 samples of 32,028.47 Hz");

// Up to 100 ms are caught up, in one go: the music stays in time with the picture and nobody hears that some notes came together.
// After a longer hold (a debugger, a disc error) the music goes on from where it was.
constexpr unsigned kMost = 40;

class Clock {
public:
    void start(unsigned long long now) { next_ = now, part_ = 0, running_ = true; }
    void stop() { running_ = false; }
    bool running() const { return running_; }
    unsigned long long next() const { return next_; }  // when the next step is due

    // How many steps to do now. `lost` is set to the ms that were given up, or 0.
    unsigned due(unsigned long long now, unsigned& lost) {
        unsigned count = 0;
        lost = 0;
        if (!running_) return 0;
        for (; count < kMost && now >= next_; ++count) forward();
        if (now >= next_) {
            lost = static_cast<unsigned>((now - next_) / 1000000) + 1;
            start(now);
        }
        return count;
    }

private:
    void forward() {
        next_ += kWhole;
        part_ += kPart;
        if (part_ >= GXB_AUDIO_RATE_NUM) part_ -= GXB_AUDIO_RATE_NUM, ++next_;
    }

    unsigned long long next_ = 0;
    unsigned part_ = 0;
    bool running_ = false;
};

}  // namespace gxb::steps

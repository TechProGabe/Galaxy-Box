// When the next picture may start, and how many game steps it gets (S08). Pure arithmetic, shared by src/port/frame.cpp and
// tests/video/. Why it works this way: docs/performance.md, "Pacing".
//
// A step is one field of the Wii's NTSC signal, 1001/60000 s: "60 Hz" on every NTSC screen, the Xbox's too, is 59.94. Steps of
// exactly 1/60 s would need an extra one every 17 seconds, and that is a visible jump.
//
// Time is counted in thirds of a nanosecond, in which a step is a whole number, so nothing is ever rounded away.
#pragma once

#include <stdint.h>

namespace gxb::core {

class Pacer {
public:
    static constexpr int64_t kStep = 50050000;
    // At 15 pictures a second and above the game keeps its speed. Below, it slows down: with more steps per picture, slow steps
    // would make the picture later still, and that one would need even more.
    static constexpr int kMost = 4;
    // A gap this long is a load or a pause, not a slow picture. The game goes on where it was.
    static constexpr int64_t kPause = 15 * kStep;

    // `least`: steps for each picture when there is time to spare. 2 draws 30 pictures a second, 1 draws 60.
    void start(uint64_t now, int least) {
        *this = Pacer();
        last_ = now;
        set_least(least);
    }
    void set_least(int least) {
        least_ = least < 1 ? 1 : least > kMost ? kMost : least;
        steps_ = least_;
    }
    int least() const { return least_; }

    // May the next picture start? `blanks`: vertical blanks since this one started. Fewer than its steps would put the next one
    // on the screen too soon after it, so pictures start on a blank, or at once when they are late. Half a step early by the
    // clock is fine: it and the screen don't agree to the microsecond.
    bool due(uint64_t now, uint32_t blanks) {
        advance(now);
        return blanks >= static_cast<uint32_t>(least_) && owed_ >= least_ * kStep - kStep / 2;
    }

    // Starts it. Call when due() says so. What is left over, always less than a step, goes to the next picture.
    int take(uint64_t now) {
        advance(now);
        // The same number as last time, as long as the rest stays between -3/8 and 3/4 of a step. That range is wider than a
        // step on purpose: where clock and screen drift past each other, one picture gets a step more, and not every second one
        // for a while.
        const int64_t rest = owed_ - steps_ * kStep;
        if (rest < -kStep * 3 / 8 || rest > kStep * 3 / 4) steps_ = static_cast<int>(floor_div(owed_ + kStep / 4, kStep));
        if (steps_ < least_) steps_ = least_;
        if (steps_ > kMost) {
            steps_ = kMost;
            lost_ns_ += static_cast<uint64_t>((owed_ - kMost * kStep) / 3);
            owed_ = kMost * kStep;
        }
        owed_ -= steps_ * kStep;
        return steps_;
    }

    // Time the game didn't make up for: pauses, and pictures slower than kMost steps.
    uint64_t lost_ns() const { return lost_ns_; }
    uint32_t pauses() const { return pauses_; }

private:
    static int64_t floor_div(int64_t a, int64_t b) { return a >= 0 ? a / b : -((b - 1 - a) / b); }

    void advance(uint64_t now) {
        // A clock that jumps back counts as standing still, and from there on it is right again.
        const uint64_t passed = now > last_ ? now - last_ : 0;
        last_ = now;
        if (passed <= static_cast<uint64_t>(kPause) / 3) {
            owed_ += static_cast<int64_t>(passed) * 3;
            return;
        }
        ++pauses_;
        lost_ns_ += passed + static_cast<uint64_t>((owed_ - least_ * kStep) / 3);
        steps_ = least_;
        owed_ = least_ * kStep;
    }

    uint64_t last_ = 0, lost_ns_ = 0;
    int64_t owed_ = 0;
    int least_ = 2, steps_ = 2;
    uint32_t pauses_ = 0;
};

}  // namespace gxb::core

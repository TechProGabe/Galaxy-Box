// The watchdog's decision, without a console. Shared by src/hw/watchdog.cpp and tests/crash/. Everyone else uses
// gxb/watchdog.h.
#pragma once

#include <stdint.h>

namespace gxb::core {

constexpr uint32_t kHangSeconds = 10, kLoadingHangSeconds = 60;

class HangCheck {
public:
    enum Result { kFine, kHang, kStillHung, kBack };

    // Once a second or so. `loading` is also true before the first frame.
    //
    // A hang needs two witnesses: gxb_time_ns() and the number of times this was called. The clock can jump, because S02
    // corrects it while the game runs; and calls bunch up after the disk kept this thread waiting.
    Result step(uint64_t now_ns, uint32_t frames, uint32_t progress, bool loading) {
        bool moved = !started || frames != last_frames || progress != last_progress;
        bool changed = loading != last_loading;  // the end of a load starts the shorter wait afresh
        started = true;
        last_frames = frames;
        last_progress = progress;
        last_loading = loading;
        if (moved || (changed && !hung)) {
            Result result = moved && hung ? kBack : kFine;
            if (result == kBack) stood_seconds = seconds(now_ns);
            hung = false;
            since_ns = now_ns;
            calls = 0;
            return result;
        }
        ++calls;
        stood_seconds = seconds(now_ns);
        if (hung) return kStillHung;
        uint32_t limit = loading ? kLoadingHangSeconds : kHangSeconds;
        if (stood_seconds < limit || calls < limit / 2) return kFine;
        hung = true;
        return kHang;
    }

    uint32_t stood_seconds = 0;  // how long nothing has moved, or had not when it came back

private:
    uint32_t seconds(uint64_t now_ns) const {
        return now_ns > since_ns ? static_cast<uint32_t>((now_ns - since_ns) / 1000000000u) : 0;
    }
    uint64_t since_ns = 0;
    uint32_t calls = 0, last_frames = 0, last_progress = 0;
    bool started = false, last_loading = false, hung = false;
};

}  // namespace gxb::core

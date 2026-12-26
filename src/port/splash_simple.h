// First loading screen (U01): CPU drawn into a 32-bit XRGB buffer.
//
// It is the first thing that ever runs, so it depends on nothing: no heap, files, C/C++ runtime,
// float formatting or platform headers. Both calls only write to the buffer (never read it), in
// whole 32-bit units, so uncached and write-combined memory are fine.
//
// Memory: no writable statics; 760 bytes of constant font table plus code. Stack: under 1 KB.
#pragma once

#include <stdint.h>

namespace gxb {

struct SplashTarget {
    uint32_t* pixels;  // 4-byte aligned
    uint32_t width;    // drawn size is capped at 4096x4096
    uint32_t height;
    uint32_t pitch;    // bytes per row, a multiple of 4; bytes past width are never written
};

struct SplashState {
    const char* step;     // current step, may be null
    int32_t progress;     // 0 to 1000, clamped
    const char* version;  // may be null
    uint32_t cpu_mhz;     // 0 = not known yet
    uint32_t memory_mb;   // 0 = not known yet
    const char* error;    // non-empty switches to the error screen; '\n' breaks a line
};

// Redraws the whole screen. Needed whenever anything but `progress` changes.
void splash_draw(const SplashTarget& target, const SplashState& state);

// Redraws only the bar and percentage, each pixel written once so it can't flicker. The result
// matches splash_draw as long as only `progress` changed since it. Does nothing on the error screen.
void splash_draw_progress(const SplashTarget& target, const SplashState& state);

// One line in the middle of a row, over what is there. A character is 8 * scale pixels wide
void splash_line(const SplashTarget& target, int32_t y, int32_t scale, const char* text);

}  // namespace gxb

// Which of the screen modes Direct3D offers is the right one (S08). Shared by src/hw/video.cpp and tests/video/.
#pragma once

namespace gxb::core {

struct Mode {
    unsigned width, height, refresh_hz;
    bool progressive;
    bool wide;    // tells the TV that the picture is 16:9
    bool other;   // field rendering or another pixel shape
};

// Direct3D offers only what cable and dashboard settings allow. Higher is better, below 0 is never used. Always 640x480 (D-07).
// Progressive, then 60 Hz, then the signal for 16:9: a picture of 640x480 looks the same with and without it, but some TVs
// switch by it.
constexpr int mode_score(const Mode& mode, bool want_wide) {
    if (mode.width != 640 || mode.height != 480 || mode.other || (mode.wide && !want_wide)) return -1;
    return (mode.progressive ? 4 : 0) + (mode.refresh_hz == 60 ? 2 : 0) + (mode.wide ? 1 : 0);
}

}  // namespace gxb::core

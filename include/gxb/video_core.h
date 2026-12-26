// Which of the screen modes Direct3D offers is the right one (S08), and where in it the game's picture goes (U09). Shared by
// src/hw/video.cpp and tests/video/.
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
// switch by it. Who wants 480i gets 480p only from a cable that has nothing else.
constexpr int mode_score(const Mode& mode, bool want_wide, bool want_interlaced = false) {
    if (mode.width != 640 || mode.height != 480 || mode.other || (mode.wide && !want_wide)) return -1;
    return (mode.progressive != want_interlaced ? 4 : 0) + (mode.refresh_hz == 60 ? 2 : 0) + (mode.wide ? 1 : 0);
}

struct Area {
    int x, y, width, height;
};
struct Wish {
    int width, height;  // percent of the game's picture. 0: as wide as on a Wii, all of its lines
    int across, down;   // pixels, to the right and down
};

// Pixel for pixel, an interlaced picture of 640 columns is wider on the TV than the Wii's, and the game puts things so close to
// the edge that a TV hides them. In microseconds of a TV line:
//   Wii    670 samples of 13.5 MHz, 686 in 16:9 (Petari's RenderMode.cpp)               49.6   50.8
//   Xbox   Conexant encoder: 1280 of 1552 clocks (RXDK-Libs, avmode.h)                 52.4
//          Focus: 640 columns made into 720 samples of 13.5 MHz (the same)             53.3   on the owner's console
//          the 1.6's: 640 of 780 (measured by others)                                  52.1
// So the Wii's picture is 95 % of ours, 97 % in 16:9. 608 columns is also what the game's 4:3 layouts are made for: they come out
// one to one. With the Focus it is 93 % and 95 %. The Wii's middle is some 3 pixels to the left of both chips': the Focus begins 125
// samples after the start of the sync (its registers: 122 + 128 of 1716 clocks), so its middle is at 485, the Wii's at 482. The
// owner's TV shows columns 30 to 600.
// 480p is another thing: 640 columns are 47.4 there, less than the Wii's.
constexpr int kAutoWidth = 608, kAutoWidthWide = 620, kAutoWidthFocus = 596, kAutoWidthFocusWide = 608, kAutoAcross = -4;

// Sides are multiples of 4, so that the picture begins on a whole pixel and a copy of half its size has whole ones. All of it stays
// on the screen: at 100 % there is no room to move across.
constexpr Area picture_area(int width, int height, const Wish& wish, bool progressive, bool wide, bool focus) {
    const auto part = [](int whole, int percent) { return (whole * percent + 200) / 400 * 4; };
    const auto within = [](int v, int most) { return v < 0 ? 0 : v > most ? most : v; };
    const bool wii = !wish.width && !progressive;
    const int most = focus ? (wide ? kAutoWidthFocusWide : kAutoWidthFocus) : wide ? kAutoWidthWide : kAutoWidth;
    const int w = wii ? most * width / 640 & ~3 : wish.width && wish.width < 100 ? part(width, wish.width) : width;
    const int h = wish.height && wish.height < 100 ? part(height, wish.height) : height;
    return {within((640 - w) / 2 + (wii ? kAutoAcross : 0) + wish.across, 640 - w), within((480 - h) / 2 + wish.down, 480 - h), w, h};
}

}  // namespace gxb::core

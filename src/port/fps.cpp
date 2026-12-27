// SPDX-License-Identifier: GPL-3.0-only
//
// The FPS counter (gxb/fps.h). Digits of seven strokes: rectangles are what the chip can fill by itself, so that counting costs the game
// no wait, which would make the number smaller.
#include "gxb/fps.h"

#include "gxb/clock.h"
#include "gxb/frame.h"
#include "gxb/settings.h"

namespace {

// Inside of what TVs show (src/port/options/draw.cpp: 52, 39)
constexpr unsigned short kX = 56, kY = 44, kWide = 12, kHigh = 22, kThick = 3, kGap = 5, kEdge = 4;
constexpr unsigned kWhite = 0xFFFFFF, kDark = 0x101018;
constexpr unsigned long long kSpan = 500000000ull, kPause = 1000000000ull;

unsigned long long since, before;
unsigned pictures, shown;

void draw() {
    if (!gxb_setting(GXB_SET_FPS_COUNTER) || gxb_frame_held()) {
        since = 0;
        return;
    }
    GxbFill fills[GXB_FPS_FILLS];
    gxb_fill(fills, gxb_fps_fills(gxb_fps_count(gxb_time_ns()), fills));
}

}  // namespace

unsigned gxb_fps_count(unsigned long long now) {
    if (!since || now - before > kPause) {  // just switched on, or the game stood still to load: that is no picture rate
        since = before = now;
        pictures = shown = 0;
        return shown;
    }
    before = now;
    ++pictures;
    if (now - since >= kSpan) {
        shown = static_cast<unsigned>((pictures * 1000000000ull + (now - since) / 2) / (now - since));
        since = now, pictures = 0;
    }
    return shown;
}

unsigned gxb_fps_fills(unsigned number, GxbFill* to) {
    // Top, top left, top right, middle, bottom left, bottom right, bottom
    static const unsigned char kStrokes[10] = {0x77, 0x24, 0x5D, 0x6D, 0x2E, 0x6B, 0x7B, 0x25, 0x7F, 0x6F};
    constexpr unsigned short kHalf = (kHigh - kThick) / 2;
    static const GxbFill kStroke[7] = {{0, 0, kWide, kThick, 0},
                                       {0, 0, kThick, kHalf + kThick, 0},
                                       {kWide - kThick, 0, kThick, kHalf + kThick, 0},
                                       {0, kHalf, kWide, kThick, 0},
                                       {0, kHalf, kThick, kHigh - kHalf, 0},
                                       {kWide - kThick, kHalf, kThick, kHigh - kHalf, 0},
                                       {0, kHigh - kThick, kWide, kThick, 0}};
    if (number > 99) number = 99;
    unsigned n = 0;
    to[n++] = {kX - kEdge, kY - kEdge, 2 * kWide + kGap + 2 * kEdge, kHigh + 2 * kEdge, kDark};
    for (unsigned place = 0; place < 2; ++place) {
        const unsigned digit = place ? number % 10 : number / 10;
        if (!place && !digit) continue;
        for (unsigned i = 0; i < 7; ++i) {
            if (!(kStrokes[digit] >> i & 1)) continue;
            GxbFill one = kStroke[i];
            one.x = static_cast<unsigned short>(one.x + kX + place * (kWide + kGap)), one.y = static_cast<unsigned short>(one.y + kY), one.rgb = kWhite;
            to[n++] = one;
        }
    }
    return n;
}

void gxb_fps_install(void) { gxb_frame_before_show(GXB_SHOW_FPS, draw); }

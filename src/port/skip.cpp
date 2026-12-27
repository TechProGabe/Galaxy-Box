// SPDX-License-Identifier: GPL-3.0-only
//
// Skipping movies and cutscenes with Start (gxb/skip.h).
#include "gxb/skip.h"

#include "gxb/log.h"
#include "gxb/pad.h"

#ifndef GXB_HOST
#include "gxb/frame.h"
#include "gxb/options.h"
#include "gxb/skin.h"
#include "gxb/video.h"
#include "hw/video.h"

extern "C" void GXDrawDone(void);
#endif

namespace {

constexpr int kHold = 60, kHintStays = 120;  // steps
constexpr unsigned kSticks = GXB_PAD_LSTICK | GXB_PAD_RSTICK;

bool asked;         // by a scene, since the pad was read
bool spent;         // Start has skipped something and is still held
int held_for, hint_left;
unsigned before;

}  // namespace

namespace gxb {
bool skip_due;  // the scene that asks next is skipped. Not hidden: tests/console/movie.cpp sets it, for a skip at an exact moment
}
using gxb::skip_due;

unsigned gxb_skip_pad(unsigned held) {
    const unsigned pressed = held & ~before;
    before = held;
    skip_due = false;  // whoever it was for has gone by itself
    if (!(held & GXB_PAD_START)) spent = false;
    const bool open = asked;
    asked = false;
    if (!open) {
        held_for = hint_left = 0;
        return spent ? GXB_PAD_START : 0;
    }
    if (hint_left) --hint_left;
    if (pressed & ~kSticks) hint_left = kHintStays;
    if (!(held & GXB_PAD_START) || spent) {
        held_for = 0;
    } else {
        hint_left = kHintStays;
        if (++held_for >= kHold) skip_due = spent = true, held_for = hint_left = 0;
    }
    return GXB_PAD_START;
}

int gxb_skip(void) {
    asked = true;
    if (!skip_due) return 0;
    skip_due = asked = false;  // no hint any more
    gxb_log("[skip] Start was held");
    return 1;
}

int gxb_skip_hint(void) { return asked && hint_left ? held_for * 100 / kHold : -1; }

#ifndef GXB_HOST
namespace {

// For each picture, before it is shown. The game draws the hint itself (gxb/skin.h), but for the moments in which it can't
void draw() {
    static bool drawn;
    static int alone;  // pictures in a row that should have it, and the game didn't draw it: it can begin between two of its pictures
    const int part = gxb_skip_hint();
    alone = gxb_skin_hinted() || part < 0 ? 0 : alone + 1;
    if (alone < 15 || gxb_frame_held() || !gxb::video::device) {  // tests run the program without one
        if (drawn) gxb_video_borders();     // the hint can be below the game's picture, where nothing else clears it
        drawn = false;
        return;
    }
    drawn = true;
    GXDrawDone();
    const gxb::video::Picture back = gxb::video::begin();
    gxb::skip_hint_draw(back.pixels, back.pitch, part);
}

}  // namespace

void gxb_skip_install(void) { gxb_frame_before_show(GXB_SHOW_SKIP_HINT, draw); }
#endif

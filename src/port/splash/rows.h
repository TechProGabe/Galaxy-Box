// SPDX-License-Identifier: GPL-3.0-only
//
// Where scene.cpp puts its numbers for the vertex program, and where a vertex's parts go. For scene.cpp and tests/splash.
#pragma once

namespace gxb::splash {

enum {
    C_VIEW = 0,     // 4: to the screen, and w
    C_BIRTH = 4,    // age = birth * x + y, within 0 and 1
    C_WAY = 5,      // the way out: from x, x + y at its end. z: how far it swings around the middle
    C_STREAK = 6,   // where a line's far end is from the star. w: the least w
    C_FLASH = 7,    // light of a star on its way
    C_LIGHT = 8,    // times the vertex's color
    C_NUMBERS = 9,  // 0, 1, 2, 3
    C_SIDE = 10,    // 1, 0, -1
    C_FADE = 11,    // light by w: x, y near the camera, z, w far off
    C_ROWS = 12
};
constexpr int kColorSlot = 3, kEndSlot = 9;  // the position and the birth are in 0

}  // namespace gxb::splash

// SPDX-License-Identifier: GPL-3.0-only
//
// Where scene.cpp puts its numbers for the vertex programs, and where a vertex's parts go. For scene.cpp and tests/splash.
//
// Two programs. The first turns everything that goes around the hole: a vertex is a distance, an angle and a height, and the time is one
// number for all. The second only passes on what is in pixels already.
#pragma once

namespace gxb::splash {

enum {
    C_VIEW = 0,     // 3: to the screen, x and y times w, and w
    C_TURN = 3,     // x: turns at distance 1 until now. y: 1/4. w: 4
    C_NUMBERS = 4,  // 0, 1, 2, 0.225
    C_REACH = 5,    // on the way to the screen a distance is d * x + y, a height is times z. w: the distance that is stored as 1
    C_HALF = 6,     // which half: sin * x has to be 0 or more. Light is y for that half and z on top for both. w: 0.5
    C_LOOK = 7,     // one side is brighter: cos * x. Where the disc ends: d * y + z. w: 1
    C_LIGHT = 8,    // times the vertex's color
    C_CORNER = 9,   // how far a soft light's corners are from its middle, in pixels
    C_ROWS = 10
};
constexpr int kColorSlot = 3, kCornerSlot = 9;  // the place is in 0
constexpr int kFlatProgram = 35;                // where the second one begins. Set by tests/splash --program
constexpr float kFarthest = 4;                  // C_REACH's w

}  // namespace gxb::splash

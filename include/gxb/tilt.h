// SPDX-License-Identifier: GPL-3.0-only
//
// Tilting the Wii Remote with the left stick (I03): the ray and the ball. src/port/tilt.cpp.
//
// The game reads where down is for the Remote in four places only, and in two of them it is held in another way:
//
//   the ray    flat, and twisted to the left and right. SurfRay::updateRotate steers by the sideways part of down, 1 on its side, and
//              up to 1.5 when it is turned over. The tutorial wants 0.65 to each side, and less than 0.25 for straight on
//   the ball   upright like a stick, and leaned. SphereAccelSensorController takes 5 to 25 degrees each way, from 10 degrees forward
//
// So the game says which of the two it is when it reads, and the ball also while Mario lands on it, so that the Remote is upright in time.
// Before the first ride it lies flat, and nothing here is in the way of a script's state hash.
#pragma once

#include "gxb/pad.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { GXB_TILT_FLAT, GXB_TILT_RAY, GXB_TILT_BALL };
/* The game is about to read how this player's Remote is tilted. Each step while it does; from the next one on it is held that way */
void gxb_tilt(int player, int held);

#ifdef __cplusplus
}

namespace gxb {

// Everything that shapes how it feels. docs/controls-and-ui.md says what to try first.
struct TiltFeel {
    float dead = 0.06f;           // of the push, beyond the pad's own dead zone: a push to the side that isn't quite straight stays level
    float curve = 0.4f;           // 0: the tilt follows the push. 1: its square, for finer steering near the middle
    float ray_weak = 0.7f;        // how hard a full push steers the ray at 50 %. Under 0.65 the tutorial couldn't be done
    float ray = 1.0f;             // the same at 100 %: the Remote on its side
    float ray_strong = 1.35f;     // and at 150 %: turned over a little, as far as the game still counts
    float ball_weak = 1.6f;       // the ball always gets its full speed from a full push. This is how much later at 50 %: a power of the push
    float ball_strong = 0.6f;     // and how much sooner at 150 %
    float turn_degrees = 9;       // the fastest turn of the Remote in a step. Faster ones would be a shake: the ray jumps, Mario spins
    int forgotten = 10;           // steps without a question until it is held level: a pause, a rail, the end of the ride
};
extern TiltFeel tilt_feel;

struct Vec;
void tilt_step(int player, const GxbPad& pad, Vec& remote, Vec& nunchuk);  // remote_hooks.tilt

}  // namespace gxb
#endif

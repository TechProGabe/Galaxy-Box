// SPDX-License-Identifier: GPL-3.0-only
//
// The right stick as the camera (I05), the "Right stick" row. src/port/camera_mode.cpp decides, src/sdk/wpad/pointer_game.cpp asks the
// game. Built-in types only. While the row says "pointer" nothing here changes anything.
//
// The game has no free camera: each place has its own, which turns in steps of an eighth of a circle with the D-pad where the place allows
// it, and there is a first person view. So the stick presses the D-pad, and the game goes on deciding what may turn.
//
// The stick still has to move the star pointer where nothing works without it. One rule for the player: WHEN THE STAR IS ON THE SCREEN,
// THE STICK MOVES IT. It is there
//   - wherever Mario can't be moved: menus, the galaxy map, domes, the cannon, a pod, a bubble, held by a pull star
//   - while the game explains the pointer
//   - while something is on the screen that A grabs with it: a pull star in reach, a pod that Mario sits in
//   - while the right trigger is held: a light pull aims, further down it shoots. That is where a thumb and a finger can do both, and
//     the left trigger, which crouches and lets go of a pull star, stays as it is.
// Then it goes back to the middle, unseen, and the stick is the camera again.
#pragma once

#include "gxb/pad.h"

namespace gxb {

// The numbers to tune, as in PointerFeel. The first three are the rows of the options.
struct CameraFeel {
    int on = 0;                  // "Right stick": 1 is the camera. The default is the pointer (D-30).
    int invert_x = 0;            // "Invert camera X"
    int invert_y = 0;            // "Invert camera Y"

    // --- turning ---
    float turn_push = 0.6f;      // How far to the side the stick has to go for a step.
    float turn_back = 0.35f;     // And how far back before the next push counts. Closer to turn_push: a second push comes sooner.
    float turn_first = 0.4f;     // Held, it turns on after these seconds,
    float turn_next = 0.25f;     // and then as often as this. A step takes the game a sixth of a second, so 0.17 is without a stop.

    // --- first person ---
    float look_push = 0.8f;      // How far up the stick has to go,
    float look_seconds = 0.15f;  // and for how long, so that a careless push doesn't do it.

    // --- the right trigger, 0 to 255 ---
    int aim_on = 24;             // From here the stick moves the pointer,
    int aim_off = 12;            // until it is let go to here.
    int shoot_on = 128;          // From here it is the Remote's B, which shoots.
    int shoot_off = 96;

    float keep_seconds = 0.5f;   // For so long after the last need of it the pointer stays, and until the stick is let go.
    float bits_near = 1250.0f;   // Star bits as close to Mario as this come by themselves, as nobody sweeps them up. He is about 160 tall. 0: none
    bool grab_bits = true;       // The settings' auto_star_bits. false: only the pointer gets them, whatever the stick is
};
extern CameraFeel camera_feel;

// remote_hooks.camera: player 1's pad, once per step, before the game or the pointer get it. `game` becomes what the game sees, `pointer`
// what pointer_step() does. True: the pointer goes to the middle.
bool camera_step(GxbPad& game, GxbPad& pointer, float seconds);

void camera_wants_pointer();  // something that needs the pointer is on the screen, in this step
bool camera_has_stick();      // the pointer isn't drawn then

struct CameraScene {
    bool pointer;       // the game needs it
    bool first_person;
};
enum { kCameraLeft, kCameraRight, kCameraLook };

}  // namespace gxb

// src/sdk/wpad/pointer_game.cpp, or the test
void gxb_camera_scene(gxb::CameraScene* scene);
bool gxb_camera_can(int what);  // whether the place allows it now

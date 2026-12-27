// SPDX-License-Identifier: GPL-3.0-only
//
// The right stick as the camera (I05). Interface, numbers and reasons: gxb/camera_mode.h. Memory: 60 bytes of statics, no heap.
//
// It counts the game's steps, as the pointer does, so a script gives the same run at any picture rate.
#include "gxb/camera_mode.h"

#include <math.h>

namespace gxb {

CameraFeel camera_feel;

namespace {

constexpr int kRightTrigger = 7;  // in GxbPad::pressure

struct State {
    unsigned times;      // the pad's, to notice another one
    bool camera;         // whose the stick is
    bool asked;          // camera_wants_pointer() in this step
    bool aiming, shooting;
    bool ready;          // the stick was in the middle since it became the camera, or since the view changed
    bool first_person;
    bool looked;         // this push up has had its try
    int turning;         // the view goes to the left at -1, to the right at 1
    float unneeded;      // seconds since something needed the pointer
    float held, next;    // seconds of this push, and when it turns again
    float up;            // seconds
};
State state;

bool between(bool before, int pressure, int on, int off) { return pressure >= (before ? off : on); }

void trigger(State& s, GxbPad& game) {
    const CameraFeel& feel = camera_feel;
    // A pad that doesn't say how far it is pulled can only do both
    const int pressure = game.pressure[kRightTrigger] ? game.pressure[kRightTrigger] : game.held & GXB_PAD_R ? 255 : 0;
    s.aiming = between(s.aiming, pressure, feel.aim_on, feel.aim_off);
    s.shooting = between(s.shooting, pressure, feel.shoot_on, feel.shoot_off);
    game.held = s.shooting ? game.held | GXB_PAD_R : game.held & ~GXB_PAD_R;
}

// To the right, the view goes right, as in Mario's eyes and as elsewhere on this console. The camera itself then flies to the left, which
// is the D-pad's left. The D-pad stays as it was.
void turn(State& s, GxbPad& game, float x, float seconds) {
    const CameraFeel& feel = camera_feel;
    if (s.turning && x * static_cast<float>(s.turning) < feel.turn_back) s.turning = 0;
    bool press = false;
    if (!s.turning) {
        if (fabsf(x) < feel.turn_push || fabsf(x) < fabsf(game.ry)) return;
        s.turning = x < 0 ? -1 : 1;
        s.held = 0, s.next = feel.turn_first;
        press = true;  // also where the place forbids it: the game then says so, once
    } else {
        s.held += seconds;
        if (s.held < s.next) return;
        s.next += feel.turn_next;
        press = gxb_camera_can(s.turning < 0 ? kCameraRight : kCameraLeft);
    }
    if (press) game.held |= s.turning < 0 ? GXB_PAD_RIGHT : GXB_PAD_LEFT;
}

void look(State& s, GxbPad& game, float seconds) {
    const CameraFeel& feel = camera_feel;
    if (game.ry < feel.look_push || fabsf(game.rx) > 0.5f * game.ry) {
        s.up = 0;
        if (game.ry < feel.turn_back) s.looked = false;
        return;
    }
    s.up += seconds;
    if (s.looked || s.up < feel.look_seconds) return;
    s.looked = true;
    // Only when it will work, which is when Mario stands still. Else each careless push while he runs would be a buzz
    if (gxb_camera_can(kCameraLook)) game.held |= GXB_PAD_UP;
}

void camera(State& s, GxbPad& game, bool first_person, float seconds) {
    const CameraFeel& feel = camera_feel;
    if (first_person != s.first_person) s.first_person = first_person, s.ready = false, s.turning = 0;
    // Its click takes the camera back: behind Mario, or out of his eyes
    if (game.held & GXB_PAD_RSTICK) game.held |= first_person ? GXB_PAD_DOWN : GXB_PAD_LSTICK;
    if (fabsf(game.rx) < feel.turn_back && fabsf(game.ry) < feel.turn_back) s.ready = true;
    if (!s.ready) return;
    const float x = feel.invert_x ? -game.rx : game.rx;
    if (!first_person) {
        turn(s, game, x, seconds);
        look(s, game, seconds);
        return;
    }
    // Mario's eyes follow the left stick, and now either one. The game's own way is that of a plane: up looks down. Here up looks up
    game.lx += x, game.ly += feel.invert_y ? game.ry : -game.ry;
    const float push = hypotf(game.lx, game.ly);
    if (push > 1) game.lx /= push, game.ly /= push;
}

}  // namespace

void camera_wants_pointer() { state.asked = true; }

bool camera_has_stick() { return state.camera; }

bool camera_step(GxbPad& game, GxbPad& pointer, float seconds) {
    const CameraFeel& feel = camera_feel;
    State& s = state;
    const bool asked = s.asked;
    s.asked = false;
    if (!feel.on || game.times != s.times) {
        s = {};
        s.times = game.times;
        if (!feel.on) return false;
    }
    CameraScene scene = {};
    gxb_camera_scene(&scene);
    trigger(s, game);

    // A pull star that comes into view while the camera turns doesn't take the stick out of the thumb's push
    const bool pushed = pointer.rx != 0 || pointer.ry != 0;
    bool to_the_middle = false;
    if (scene.pointer || s.aiming || (asked && !(s.camera && pushed))) {
        s.camera = false, s.unneeded = 0;
    } else if (!s.camera) {
        s.unneeded += seconds;
        if (s.unneeded >= feel.keep_seconds && !pushed) {
            s.camera = to_the_middle = true;
            s.ready = s.looked = false, s.turning = 0, s.up = 0;
            s.first_person = scene.first_person;
        }
    }
    if (s.camera) {
        camera(s, game, scene.first_person, seconds);
        pointer.rx = pointer.ry = 0;
        pointer.held &= ~static_cast<unsigned>(GXB_PAD_RSTICK | GXB_PAD_R);
    } else if (!scene.pointer) {
        pointer.held |= GXB_PAD_R;  // it is in use, so it is drawn
    }
    return to_the_middle;
}

}  // namespace gxb

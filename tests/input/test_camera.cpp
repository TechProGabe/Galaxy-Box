// SPDX-License-Identifier: GPL-3.0-only
//
// The right stick as the camera (src/port/camera_mode.cpp) with a made-up game behind it: what a thumb and a finger do, which buttons the
// game sees, and that the star pointer can always be had.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gxb/camera_mode.h"

static int steps;
#define CHECK(what) \
    do { \
        if (!(what)) printf("%s:%d: failed in %s, step %d: %s\n", __FILE__, __LINE__, __func__, steps, #what), exit(1); \
    } while (0)

static gxb::CameraScene scene;
static bool can[3];  // by kCameraLeft, kCameraRight, kCameraLook
void gxb_camera_scene(gxb::CameraScene* out) { *out = scene; }
bool gxb_camera_can(int what) { return can[what]; }

constexpr unsigned kDpad = GXB_PAD_UP | GXB_PAD_DOWN | GXB_PAD_LEFT | GXB_PAD_RIGHT;
constexpr int kRight = 7;

static GxbPad pad, game, pointer;
static bool star;  // a pull star is on the screen
static bool middle;
static int pressed[4], held[4];  // how often up, down, left and right went down since count(), and for how many steps
static unsigned before;

static void step(int times = 1) {
    while (times--) {
        ++steps;
        if (star) gxb::camera_wants_pointer();
        game = pointer = pad;
        middle = gxb::camera_step(game, pointer, 1 / 60.0f);
        for (int i = 0; i < 4; ++i) pressed[i] += (game.held & ~before) >> i & 1;
        for (int i = 0; i < 4; ++i) held[i] += game.held >> i & 1;
        before = game.held;
        CHECK(hypotf(game.lx, game.ly) < 1.001f);
        // The stick is the one or the other, never both and never neither
        if (gxb::camera_feel.on) CHECK(gxb::camera_has_stick() ? !pointer.rx && !pointer.ry : pointer.rx == pad.rx && pointer.ry == pad.ry);
    }
}
static void count() { memset(pressed, 0, sizeof(pressed)), memset(held, 0, sizeof(held)); }
static int all() { return pressed[0] + pressed[1] + pressed[2] + pressed[3]; }
static void stick(float x, float y, int times) { pad.rx = x, pad.ry = y, step(times); }

// Another pad: everything begins anew, with the stick as the camera after a moment.
static void fresh() {
    const unsigned times = pad.times + 1;
    pad = GxbPad();
    pad.connected = 1, pad.times = times;
    scene = {false, false};
    can[0] = can[1] = can[2] = true;
    star = false;
    gxb::camera_feel = gxb::CameraFeel();
    gxb::camera_feel.on = 1;
    step(40);
    CHECK(gxb::camera_has_stick());
    count();
}

static unsigned seed = 7;
static unsigned any() { return seed = seed * 1664525u + 1013904223u, seed >> 8; }
static void any_pad() {
    pad.held = any() & 0xFF00FF & ~(any() & any());
    pad.pressure[kRight] = any() % 3 ? 0 : any() & 255;
    const float angle = static_cast<float>(any() % 628) / 100, far = static_cast<float>(any() % 5) / 4;
    pad.rx = far * cosf(angle), pad.ry = far * sinf(angle), pad.lx = -pad.rx, pad.ly = pad.ry;
}

// With the row on "pointer" the game and the pointer get the pad to the bit, whatever happens.
static void off() {
    fresh();
    gxb::camera_feel.on = 0;
    for (int i = 0; i < 20000; ++i) {
        any_pad();
        scene = {any() % 2 == 0, any() % 2 == 0}, star = any() % 2;
        if (any() % 50 == 0) ++pad.times;
        step();
        CHECK(!middle && !gxb::camera_has_stick() && !memcmp(&game, &pad, sizeof(pad)) && !memcmp(&pointer, &pad, sizeof(pad)));
    }
}

static void turns() {
    fresh();
    stick(1, 0, 6), stick(0, 0, 20);
    CHECK(pressed[2] == 1 && all() == 1);  // a push is one step, and the view goes to the right
    stick(-1, 0, 6), stick(0, 0, 20);
    CHECK(pressed[3] == 1 && all() == 2);
    gxb::camera_feel.invert_x = 1, count();
    stick(1, 0, 6), stick(0, 0, 20);
    CHECK(pressed[3] == 1 && all() == 1);
    gxb::camera_feel.invert_x = 0, count();
    stick(0.5f, 0, 60);
    CHECK(all() == 0);  // not far enough
    stick(1, 0, 60);  // held for a second: at once, after 0.4 s and then every 0.25 s
    CHECK(pressed[2] == 4 && all() == 4);
    stick(-1, 0, 2);
    CHECK(pressed[3] == 1);  // straight to the other side
    fresh();
    can[0] = can[1] = false;  // the place forbids it: one press, so that the game says so, and no more
    stick(1, 0, 120);
    CHECK(all() == 1);
    stick(0, 0, 5), stick(-1, 0, 120);
    CHECK(all() == 2);
    fresh();
    pad.held = GXB_PAD_LEFT, step(5);
    CHECK(game.held == GXB_PAD_LEFT);  // the D-pad stays what it was
}

static void first_person() {
    fresh();
    stick(0, 1, 5), stick(0, 0, 5);
    CHECK(all() == 0);  // too short
    stick(0, 1, 60);
    CHECK(pressed[0] == 1 && held[0] == 1 && all() == 1);  // once in a push
    stick(0, 0, 5), can[2] = false;
    stick(0, 1, 60);
    CHECK(all() == 1);  // Mario runs: no buzz
    can[2] = true, stick(0.7f, 0.7f, 60), stick(0, -1, 60);
    CHECK(pressed[0] == 1 && pressed[1] == 0);

    fresh();
    stick(0, 1, 20);
    scene.first_person = true, step(30);
    CHECK(!game.lx && !game.ly);  // the push that led there doesn't yet look around
    stick(0, 0, 5), stick(0, 1, 5);
    CHECK(game.lx == 0 && game.ly == -1);  // up looks up, which the game has the other way
    gxb::camera_feel.invert_y = 1, step();
    CHECK(game.ly == 1);
    gxb::camera_feel.invert_y = 0;
    stick(1, 0, 5);
    CHECK(game.lx == 1 && !(game.held & kDpad));
    pad.ly = 0.5f, stick(0, 0, 1);
    CHECK(game.ly == 0.5f);  // the left stick as ever
    pad.lx = 0.8f, pad.ly = 0, stick(0.8f, 0, 1);
    CHECK(fabsf(game.lx - 1) < 0.001f);  // both together are no more than one stick can say
    pad.lx = pad.rx = 0, pad.held = GXB_PAD_RSTICK, step();
    CHECK(game.held & GXB_PAD_DOWN && !(game.held & GXB_PAD_LSTICK));  // a click leaves
    pad.held = 0, scene.first_person = false, step(5);
    pad.held = GXB_PAD_RSTICK, step();
    CHECK(game.held & GXB_PAD_LSTICK && !(game.held & GXB_PAD_DOWN) && !(pointer.held & GXB_PAD_RSTICK));  // and else it is C
}

// A light pull aims, a deeper one shoots; let go, the pointer stays a moment and goes back unseen.
static void right_trigger() {
    fresh();
    pad.pressure[kRight] = 20, step(5);
    CHECK(gxb::camera_has_stick());
    pad.pressure[kRight] = 60, pad.held = GXB_PAD_R, step();
    CHECK(!gxb::camera_has_stick() && !(game.held & GXB_PAD_R) && pointer.held & GXB_PAD_R);
    stick(1, 0, 60);
    CHECK(all() == 0 && pointer.rx == 1);
    pad.pressure[kRight] = 200, step();
    CHECK(game.held & GXB_PAD_R);
    pad.pressure[kRight] = 110, step();
    CHECK(game.held & GXB_PAD_R);
    pad.pressure[kRight] = 60, step();
    CHECK(!(game.held & GXB_PAD_R));
    pad.pressure[kRight] = 0, pad.held = 0, step(100);
    CHECK(!gxb::camera_has_stick());  // the stick is still pushed
    stick(0, 0, 1);
    CHECK(gxb::camera_has_stick() && middle);
    step();
    CHECK(!middle);
    pad.held = GXB_PAD_R, step();  // a pad without a measure: it does both
    CHECK(!gxb::camera_has_stick() && game.held & GXB_PAD_R);
}

// Whatever needs the pointer has it at once, but a pull star that comes into view doesn't cut off a push of the camera.
static void no_lockout() {
    fresh();
    scene.pointer = true, stick(1, 0, 1);
    CHECK(!gxb::camera_has_stick() && all() == 0);
    scene.pointer = false, step(100);
    CHECK(!gxb::camera_has_stick());
    stick(0, 0, 1);
    CHECK(gxb::camera_has_stick());
    stick(1, 0, 5), star = true, step(30);
    CHECK(gxb::camera_has_stick());
    stick(0, 0, 1);
    CHECK(!gxb::camera_has_stick());
    stick(1, 0, 60);
    CHECK(!gxb::camera_has_stick());
    stick(0, 0, 60);
    CHECK(!gxb::camera_has_stick());
    star = false, step(20);
    CHECK(!gxb::camera_has_stick());  // half a second
    step(12);
    CHECK(gxb::camera_has_stick());

    // From any state: a pulled trigger, a menu, and a star with the stick let go
    for (int i = 0; i < 3000; ++i) {
        for (int n = static_cast<int>(any() % 40); n >= 0; --n) {
            any_pad();
            scene = {any() % 8 == 0, any() % 4 == 0}, star = any() % 4 == 0;
            if (any() % 200 == 0) ++pad.times;
            step();
        }
        const int way = static_cast<int>(any() % 3);
        scene.pointer = way == 0, star = way == 2;
        pad.pressure[kRight] = way == 1 ? 40 : 0, pad.held = 0;
        if (way == 2) pad.rx = pad.ry = 0, step();
        step();
        CHECK(!gxb::camera_has_stick());
    }
}

int main() {
    off();
    turns();
    first_person();
    right_trigger();
    no_lockout();
    printf("camera: off to the bit, steps by the stick, Mario's eyes, the light pull, and the pointer from everywhere, %d steps: fine\n", steps);
}

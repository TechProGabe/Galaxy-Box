// SPDX-License-Identifier: GPL-3.0-only
//
// Tilting the Wii Remote with the left stick (I03). Interface, numbers and reasons: gxb/tilt.h. About 80 bytes of statics, no heap.
//
// Works in the game's axes, those of WPadAcceleration: x to the right, y toward the player's end, z out of the back. Lying flat, down is z.
// Steps are counted, not seconds, so that a script gives the same run whatever the picture rate.
#include "gxb/tilt.h"

#include <math.h>

#include "gxb/settings.h"
#include "sdk/wpad/remote.h"

namespace gxb {

TiltFeel tilt_feel;

namespace {

constexpr float kDegree = 0.017453293f;
// SurfRay.cpp: each step the rate of turning becomes 0.95 (rate + steering), and 0 if that is under 0.1. So less steering than this does nothing
constexpr float kRayBegins = 0.106f;
// SphereAccelSensorController.cpp: where the ball is level, where it begins to move and where it has its full speed, in degrees
constexpr float kBallLevel = 10, kBallBegins = 5, kBallFull = 25;

struct Hand {
    Vec down;
    int held;   // GXB_TILT_*
    int asked;  // steps since the game asked
};
constexpr Hand kFlat = {{0, 0, 1}, GXB_TILT_FLAT, 0};
Hand hands[2] = {kFlat, kFlat};

float shaped(float push) {
    const TiltFeel& feel = tilt_feel;
    push = push > 1 ? 1 : push;
    push = push > feel.dead ? (push - feel.dead) / (1 - feel.dead) : 0;
    return push * (1 - feel.curve) + push * push * feel.curve;
}

// The value at 50, 100 or 150 percent, and between them
float at_strength(float weak, float middle, float strong) {
    const float t = static_cast<float>(gxb_setting(GXB_SET_TILT_STRENGTH) - 100) / 50;
    return t < 0 ? middle + (middle - weak) * t : middle + (strong - middle) * t;
}

Vec ray(const GxbPad& pad) {
    const float push = shaped(fabsf(pad.lx));
    const float steer = push > 0 ? kRayBegins + push * (at_strength(tilt_feel.ray_weak, tilt_feel.ray, tilt_feel.ray_strong) - kRayBegins) : 0;
    // SurfRay: the sideways part, and once it is on its side also how far it is turned over
    float x = steer, z;
    if (steer <= 1) {
        z = sqrtf(1 - steer * steer);
    } else {
        const float angle = 45 * kDegree + asinf(steer * 0.70710678f);
        x = sinf(angle), z = cosf(angle);
    }
    return {pad.lx < 0 ? -x : x, 0, z};
}

Vec ball(const GxbPad& pad) {
    const float push = hypotf(pad.lx, pad.ly);
    const float speed = powf(shaped(push), at_strength(tilt_feel.ball_weak, 1, tilt_feel.ball_strong));
    const auto lean = [&](float part) {
        const float to = push > 0 ? part / push * speed : 0;
        return to == 0 ? 0 : (to > 0 ? kBallBegins : -kBallBegins) + to * (kBallFull - kBallBegins);
    };
    const float side = lean(pad.lx) * kDegree, ahead = (kBallLevel + lean(pad.ly)) * kDegree;
    const Vec v = {cosf(ahead) * tanf(side), -cosf(ahead), sinf(ahead)};
    const float length = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
    return {v.x / length, v.y / length, v.z / length};
}

// From one direction toward another, by so many degrees at most. The two are never opposite: tilt_step() sees to that
Vec turned(const Vec& from, const Vec& to, float degrees) {
    const float dot = from.x * to.x + from.y * to.y + from.z * to.z, most = cosf(degrees * kDegree);
    if (dot >= most) return to;
    // What of `to` is across `from`
    Vec across = {to.x - from.x * dot, to.y - from.y * dot, to.z - from.z * dot};
    const float length = sqrtf(across.x * across.x + across.y * across.y + across.z * across.z), part = sinf(degrees * kDegree) / length;
    return {from.x * most + across.x * part, from.y * most + across.y * part, from.z * most + across.z * part};
}

}  // namespace

void tilt_step(int player, const GxbPad& pad, Vec& remote, Vec&) {
    Hand& hand = hands[player & 1];
    if (hand.held == GXB_TILT_FLAT) return;
    // Nobody asks in a pause or on a rail. It is held level then, and not flat: a ball would start with a push otherwise
    static const GxbPad let_go = {};
    const GxbPad& by = hand.asked < tilt_feel.forgotten ? pad : let_go;
    hand.asked += hand.asked < tilt_feel.forgotten;
    Vec want = hand.held == GXB_TILT_RAY ? ray(by) : ball(by);
    // From one side to the other over level, not upside down, which is the shorter way at a strength over 100 %
    if (hand.held == GXB_TILT_RAY && want.x * hand.down.x < 0) want = kFlat.down;
    hand.down = turned(hand.down, want, tilt_feel.turn_degrees);
    // KPAD's axes: WPadAcceleration::update turns them into the game's
    remote = {-hand.down.x, -hand.down.z, hand.down.y};
}

}  // namespace gxb

extern "C" void gxb_tilt(int player, int held) {
    gxb::Hand& hand = gxb::hands[player & 1];
    hand.held = held, hand.asked = 0;
}

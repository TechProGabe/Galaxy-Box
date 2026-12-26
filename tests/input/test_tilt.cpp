// The left stick as the Remote's tilt (src/port/tilt.cpp), read by the game's own ray and ball: SurfRay, its tutorial, Tamakoro and
// SphereAccelSensorController from Petari, compiled for this computer, down to where they add to a velocity. The course is made up: a flat
// plane with gates, and for a driver somebody who pushes the stick toward the next gate.
#define private public
#define protected public
#include <Game/Ride/SphereAccelSensorController.hpp>
#include <Game/Ride/SurfRay.hpp>
#include <Game/Ride/SurfRayTutorial.hpp>
#include <Game/Ride/Tamakoro.hpp>
#include <Game/Ride/TamakoroTutorial.hpp>
#include <Game/System/GameSystem.hpp>
#include <Game/System/GameSystemObjHolder.hpp>
#include <Game/System/WPad.hpp>
#include <Game/System/WPadHVSwing.hpp>
#include <Game/System/WPadHolder.hpp>
#include <Game/Util/GamePadUtil.hpp>
#include <Game/Util/SingletonHolder.hpp>
#undef private
#undef protected

#include "gxb/pad.h"
#include "gxb/settings.h"
#include "gxb/tilt.h"
#include "sdk/wpad/remote.h"

extern "C" int printf(const char*, ...);
extern "C" void exit(int);
extern "C" void* calloc(__SIZE_TYPE__, __SIZE_TYPE__);

static int steps;
#define CHECK(what) \
    do { \
        if (!(what)) printf("%s:%d: failed in %s, step %d: %s\n", __FILE__, __LINE__, __func__, steps, #what), exit(1); \
    } while (0)

// --- the pad, and what else the code asks for ---

static GxbPad pads[GXB_PADS];
static int strength = 100;
extern "C" {
void gxb_pad_poll() {}
const GxbPad* gxb_pad_get(int port) { return &pads[port]; }
void gxb_pad_rumble(int, int) {}
void gxb_log(const char*, ...) {}
u8 SCGetAspectRatio() { return 0; }
}
void SpkSystem_connect(s32) {}
int gxb_setting(int which) { return which == GXB_SET_TILT_STRENGTH ? strength : 0; }

// Of the game's math, what steering calls: the same in plain C++, since much of the original is for the Xbox or the Wii. The ground is flat.
static f32 blend[3];
namespace MR {
bool normalizeOrZero(TVec3f* v);  // game_parts.cpp
bool isBindedGround(const LiveActor*) { return true; }
void setBckBlendWeight(f32 a, f32 b, f32 c) { blend[0] = a, blend[1] = b, blend[2] = c; }
f32 getInterpolateValue(f32 t, f32 start, f32 end) { return start + (end - start) * t; }
bool normalizeOrZero(TVec2f* v) {
    const f32 length = __builtin_sqrtf(v->x * v->x + v->y * v->y);
    if (length > 0) v->x /= length, v->y /= length;
    return length <= 0;
}
void separateScalarAndDirection(f32* length, TVec3f* direction, const TVec3f& v) {
    *length = v.length(), *direction = v;
    normalizeOrZero(direction);
}
}  // namespace MR
void JMAVECScaleAdd(const Vec* a, const Vec* b, Vec* out, f32 by) { *out = {a->x * by + b->x, a->y * by + b->y, a->z * by + b->z}; }
extern "C" {
f32 PSVECMag(const Vec* v) { return __builtin_sqrtf(v->x * v->x + v->y * v->y + v->z * v->z); }
void PSVECNormalize(const Vec* v, Vec* out) {
    const f32 by = 1 / PSVECMag(v);
    *out = {v->x * by, v->y * by, v->z * by};
}
}

static f32 size(f32 x) { return x < 0 ? -x : x; }
static bool near(f32 a, f32 b, f32 most) { return size(a - b) <= most; }

static WPadHolder* holder;
static int swings;
static void step(int times = 1) {
    while (times--) {
        ++steps, holder->update();
        swings += MR::isPadSwing(0);
    }
}
static void stick(f32 x, f32 y) { pads[0].lx = x, pads[0].ly = y; }
static TVec3f down() {
    TVec3f v;
    MR::getCorePadAcceleration(&v, 0);
    return v;
}

// --- the ray ---

static SurfRay* new_ray() {
    // Not its constructor, which needs the whole game: the parts that steering reads
    SurfRay* ray = static_cast<SurfRay*>(calloc(1, sizeof(SurfRay)));
    ray->mFront.set(0.0f, 0.0f, -1.0f), ray->mBaseUp.set(0.0f, 1.0f, 0.0f), ray->mBaseSide.set(1.0f, 0.0f, 0.0f);
    ray->mTwistBufferSize = 8, ray->mTwistBuffer = static_cast<f32*>(calloc(8, sizeof(f32)));
    ray->mSurfSpeed = 20.0f;
    return ray;
}
static void ride(SurfRay* ray) {
    step();
    ray->updateRotate();
    ray->mPosition.scaleAdd(ray->mSurfSpeed, ray->mFront, ray->mPosition);
}
// How far it turns to the right in a step, in degrees
static f32 turning(SurfRay* ray) {
    const TVec3f before = ray->mFront;
    ride(ray);
    return (ray->mFront.z * before.x - ray->mFront.x * before.z) * 57.29578f;
}

static void ray_steers() {
    SurfRay* ray = new_ray();
    // Straight on without a push, and with one that isn't quite straight ahead
    stick(0, 0);
    for (int i = 0; i < 60; ++i) ride(ray);
    CHECK(ray->mSteerRate == 0.0f && ray->mFront.x == 0.0f && !ray->isTwistStart());
    stick(0.05f, 1);
    for (int i = 0; i < 60; ++i) ride(ray);
    CHECK(ray->mSteerRate == 0.0f && ray->mFront.x == 0.0f);

    // Right is right, further is faster, both sides are the same, and let go it is level soon
    f32 last = 0.0f;
    static const f32 kPush1[] = {0.1f, 0.2f, 0.4f, 0.6f, 0.8f, 1.0f};
    for (f32 push : kPush1) {
        f32 turn[2];
        for (int side = 0; side < 2; ++side) {
            stick(side ? -push : push, 0);
            for (int i = 0; i < 120; ++i) turn[side] = turning(ray);
            stick(0, 0);
            int level = 0;
            while (size(down().x) > 0.02f) ride(ray), ++level;
            CHECK(level <= 30);
            for (int i = 0; i < 150; ++i) ride(ray);
            CHECK(ray->mSteerRate == 0.0f && turning(ray) == 0.0f);
        }
        CHECK(near(turn[0], -turn[1], 0.02f) && turn[0] > last + 0.05f);
        printf("  the ray, pushed %.1f: turns %.2f degrees a step\n", static_cast<double>(push), static_cast<double>(turn[0]));
        last = turn[0];
    }

    // The setting
    f32 before = 0.0f;
    static const int kPercent2[] = {50, 80, 100, 120, 150};
    for (int percent : kPercent2) {
        strength = percent, stick(1, 0);
        for (int i = 0; i < 120; ++i) ride(ray);
        const f32 now = ray->mSteerAccel;
        CHECK(now > before + 0.05f && now < 1.5f);
        before = now;
    }
    strength = 100;
}

static void ray_tutorial() {
    SurfRayTutorial* tutorial = static_cast<SurfRayTutorial*>(calloc(1, sizeof(SurfRayTutorial)));
    static const int kPercent3[] = {50, 100, 150};
    for (int percent : kPercent3) {
        strength = percent;
        static const int kWay4[] = {0, -1, 1};
        for (int way : kWay4) {
            stick(static_cast<f32>(way), 0);
            int held = 0;
            for (int i = 0; i < 160; ++i) {
                step();
                gxb_tilt(0, GXB_TILT_RAY);
                MR::getCorePadAcceleration(&tutorial->mPadAccel, 0);
                const bool good = way ? way < 0 ? tutorial->isSuccessTurnLeft() : tutorial->isSuccessTurnRight() : tutorial->isSuccessStraight();
                held = good ? held + 1 : 0;
                CHECK(!(way >= 0 && tutorial->isSuccessTurnLeft() && i > 40) && !(way <= 0 && tutorial->isSuccessTurnRight() && i > 40));
            }
            CHECK(held > 100);  // it wants 90 steps without a break of 10
        }
    }
    strength = 100, stick(0, 0), step(60);
}

// A track that winds from side to side, 800 each way, and bends as sharply as a ray at 50 % still can at this speed, or nearly. The driver
// looks a second ahead on it and pushes toward that.
static f32 middle(f32 z) { return __builtin_sinf(-z * 6.2831853f / 8000.0f) * 800.0f; }
static void ray_course() {
    static const int kPercents[] = {50, 100, 150};
    for (int percent : kPercents) {
        strength = percent;
        SurfRay* ray = new_ray();
        f32 worst = 0.0f;
        int i = 0;
        for (; ray->mPosition.z > -40000.0f && i < 4000; ++i) {
            const f32 beside = size(ray->mPosition.x - middle(ray->mPosition.z));
            worst = beside > worst && i > 100 ? beside : worst;  // it starts across the track
            const f32 z = ray->mPosition.z - 1200.0f;
            TVec3f way(middle(z) - ray->mPosition.x, 0.0f, -1200.0f);
            way.scale(1.0f / way.length());
            const f32 off = ray->mFront.x * way.z - ray->mFront.z * way.x;  // the sine of the angle; to the right is positive
            const f32 push = off * 4.0f;
            stick(push > 1 ? 1 : push < -1 ? -1 : push, 0);
            ride(ray);
        }
        printf("  the ray at %d %%: five bends to each side in %d steps, at most %.0f beside the middle\n", percent, i, static_cast<double>(worst));
        CHECK(ray->mPosition.z <= -40000.0f && worst < 300.0f);
    }
    strength = 100, stick(0, 0);
}

// --- the ball ---

static Tamakoro* new_ball() {
    Tamakoro* ball = static_cast<Tamakoro*>(calloc(1, sizeof(Tamakoro)));
    ball->mAccelSensorCtrl = new SphereAccelSensorController();
    ball->mGravity.set(0.0f, -1.0f, 0.0f);
    return ball;
}
static void roll(Tamakoro* ball) {
    step();
    ball->addVelocityOperate();
    ball->mVelocity.scale(0.99f);  // sGroundFric
    ball->mPosition.add(ball->mVelocity);
}

static void ball_rolls() {
    // From lying flat: upright before Mario has landed, without a swing, and the first question already gets "level"
    swings = 0, stick(0, 0);
    TamakoroTutorial* tutorial = static_cast<TamakoroTutorial*>(calloc(1, sizeof(TamakoroTutorial)));
    for (int i = 0; i < 14; ++i) gxb_tilt(0, GXB_TILT_BALL), step();  // Tamakoro::exeBindStartLand
    Tamakoro* ball = new_ball();
    for (int i = 0; i < 60; ++i) {
        roll(ball);
        CHECK(ball->mAccelRate == 0.0f);
    }
    CHECK(!swings);
    tutorial->TamakoroTutorial::control();  // by name: it has no vtable here
    CHECK(tutorial->mPadAccel.y < -0.8660254f);  // hRaiseCheckDegree: 30 degrees from upright

    // Every way is the stick's way, seen by the camera, which looks along -z here; and as fast as the push
    static const f32 kWays[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {0.70710678f, 0.70710678f}, {-0.70710678f, 0.70710678f}, {0.70710678f, -0.70710678f}, {-0.70710678f, -0.70710678f}};
    f32 last = 0.0f;
    static const f32 kPush6[] = {0.05f, 0.3f, 0.6f, 1.0f};
    for (f32 push : kPush6) {
        f32 slowest = 2.0f, fastest = 0.0f;
        for (auto& way : kWays) {
            stick(way[0] * push, way[1] * push);
            for (int i = 0; i < 60; ++i) roll(ball);
            const f32 rate = ball->mAccelRate;
            slowest = rate < slowest ? rate : slowest, fastest = rate > fastest ? rate : fastest;
            if (push > 0.1f) CHECK(ball->mAccelDir.x * way[0] - ball->mAccelDir.z * way[1] > 0.996f);
        }
        printf("  the ball, pushed %.2f: %.2f to %.2f of its full push\n", static_cast<double>(push), static_cast<double>(slowest), static_cast<double>(fastest));
        CHECK(fastest - slowest < 0.04f && (push < 0.1f ? fastest == 0.0f : slowest > last + 0.05f));
        last = fastest;
    }
    CHECK(last > 0.98f);
    // Full speed at every strength, sooner or later on the way there
    f32 half = 0.0f;
    static const int kPercent7[] = {50, 100, 150};
    for (int percent : kPercent7) {
        strength = percent;
        stick(0, 1);
        for (int i = 0; i < 60; ++i) roll(ball);
        CHECK(ball->mAccelRate > 0.98f);
        stick(0, 0.5f);
        for (int i = 0; i < 60; ++i) roll(ball);
        CHECK(ball->mAccelRate > half + 0.05f);
        half = ball->mAccelRate;
    }
    strength = 100;

    // Let go: level again. How long that takes is most of what "it stops when I say so" is
    stick(0, 1);
    for (int i = 0; i < 60; ++i) roll(ball);
    stick(0, 0);
    int level = 0;
    while (roll(ball), ball->mAccelRate > 0.0f) ++level;
    printf("  the ball is level %d steps after the stick is let go\n", level);
    CHECK(level <= 12);

    // A pause with the stick held: nobody asks, so it goes back to level and not flat, and there is no swing on either side of it
    stick(1, 0), roll(ball), swings = 0;
    step(120);
    CHECK(size(down().x) < 0.02f && down().y < -0.9f);
    for (int i = 0; i < 30; ++i) roll(ball);
    stick(0, 0), step(120), roll(ball);
    CHECK(ball->mAccelRate == 0.0f && !swings);
}

static void ball_course() {
    static const int kPercent8[] = {50, 100, 150};
    for (int percent : kPercent8) {
        strength = percent;
        Tamakoro* ball = new_ball();
        stick(0, 0);
        for (int i = 0; i < 30; ++i) roll(ball);
        ball->mPosition.zero(), ball->mVelocity.zero();
        f32 widest = 0.0f;
        int corner = 0, i = 0;
        // A path with right angles, 500 to each side of the middle, and a stop at its end
        static const f32 kPath[][2] = {{0, 0}, {0, -3000}, {3000, -3000}, {3000, -6000}, {0, -6000}, {0, -9000}};
        for (; i < 9000; ++i) {
            const f32 *from = kPath[corner], *to = kPath[corner + 1];
            const f32 left_x = to[0] - ball->mPosition.x, left_z = to[1] - ball->mPosition.z;
            const f32 left = __builtin_sqrtf(left_x * left_x + left_z * left_z);
            const f32 beside = from[0] == to[0] ? size(ball->mPosition.x - from[0]) : size(ball->mPosition.z - from[1]);
            if (corner ? left < 2700.0f : true) widest = beside > widest ? beside : widest;
            const f32 speed = __builtin_sqrtf(ball->mVelocity.x * ball->mVelocity.x + ball->mVelocity.z * ball->mVelocity.z);
            if (left < 150.0f && (corner < 4 || speed < 2.0f)) {
                if (++corner == 5) break;
                continue;
            }
            // Wanted speed: slower near a corner. The push is what is missing from it
            const f32 want = left * 0.02f > 14.0f ? 14.0f : left * 0.02f + 1.0f;
            f32 x = (left_x / left * want - ball->mVelocity.x) * 0.25f, z = (left_z / left * want - ball->mVelocity.z) * 0.25f;
            const f32 push = __builtin_sqrtf(x * x + z * z);
            if (push > 1) x /= push, z /= push;
            stick(x, -z);
            roll(ball);
        }
        printf("  the ball at %d %%: five corners in %d steps, at most %.0f beside the middle\n", percent, i, static_cast<double>(widest));
        CHECK(corner == 5 && widest < 500.0f);
    }
    strength = 100, stick(0, 0);
}

// --- both ---

// Any stick at any time: 1 g the whole time, and no swing, which would make Mario spin or the ray jump
static void no_swings() {
    unsigned seed = 5;
    swings = 0;
    step(60);
    static const int kHeld9[] = {GXB_TILT_BALL, GXB_TILT_RAY, GXB_TILT_BALL, GXB_TILT_RAY};
    for (int held : kHeld9) {
        for (int i = 0; i < 6000; ++i) {
            seed = seed * 1664525u + 1013904223u;
            if (seed >> 8 & 1 && i % 3 == 0) {
                const f32 a = static_cast<f32>(seed >> 12 & 1023) * 0.0061359f, r = seed >> 22 & 1 ? 1.0f : 0.5f;
                stick(__builtin_cosf(a) * r, __builtin_sinf(a) * r);
            }
            if (i % 700 < 600) gxb_tilt(0, held);
            step();
            const TVec3f v = down();
            const f32 g = v.length();
            CHECK(g < 1.01f && g > 0.6f);  // KPAD's smoothing cuts the corner when it turns fast
        }
        // From one side to the other, as fast as a thumb can
        for (int i = 0; i < 600; ++i) stick(i / 25 & 1 ? 1 : -1, 0), gxb_tilt(0, held), step();
    }
    CHECK(!swings);
    // And X still is one, also while it is tilted
    static const int kHeld10[] = {GXB_TILT_BALL, GXB_TILT_RAY};
    for (int held : kHeld10) {
        static const f32 kX11[] = {-1.0f, 0.0f, 1.0f};
        for (f32 x : kX11) {
            stick(x, 0);
            for (int i = 0; i < 60; ++i) gxb_tilt(0, held), step();
            swings = 0;
            pads[0].held = GXB_PAD_X, gxb_tilt(0, held), step(), pads[0].held = 0;
            for (int i = 0; i < 20; ++i) gxb_tilt(0, held), step();
            CHECK(swings > 0);
        }
    }
}

int main() {
    GameSystem* system = static_cast<GameSystem*>(calloc(1, sizeof(GameSystem)));
    system->mObjHolder = static_cast<GameSystemObjHolder*>(calloc(1, sizeof(GameSystemObjHolder)));
    SingletonHolder<GameSystem>::sInstance = system;
    holder = system->mObjHolder->mWPadHolder = new WPadHolder();
    pads[0].connected = 1, pads[0].times = 1;
    gxb::remote_hooks.tilt = gxb::tilt_step;
    step(60);
    // Before the first ride: exactly as without this part, whatever the stick does
    stick(1, 1), step(60);
    TVec3f v = down();
    CHECK(v.x == 0.0f && v.y == 0.0f && v.z == 1.0f);
    ball_rolls();
    ball_course();
    ray_steers();
    ray_tutorial();
    ray_course();
    no_swings();
    printf("tilt: the ray and the ball follow the stick, %d steps\n", steps);
    return 0;
}

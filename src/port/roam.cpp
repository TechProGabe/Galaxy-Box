// SPDX-License-Identifier: GPL-3.0-only
//
// Plays by itself (Q03), to find what breaks after the first seconds of a level: a script's line "roam SEED WARPS". Developer builds only.
// tools/owner/roam.py runs it over all stages; docs/testing.md, "Roaming", says what it does.
//
// It presses buttons and nothing else, so what goes wrong could go wrong for a player too. Two things a player can't do: WARPS sets Mario
// down beside something he hasn't been at, which loads and draws parts that he would seldom reach; and he never runs out of lives, because
// a game over would only show the same few screens again and again.
//
// What he does depends on the seed and on the game's state, which is the same in every run. So a seed repeats a run to the step.
//
// Memory: 6 KB of statics (`xbe`), in developer builds only.
#include "gxb/autopad.h"

#if GXB_DEVELOPER
#include <cmath>
#include <cstdio>
#include <cstring>

#define private public
#define protected public
#include "Game/LiveActor/AllLiveActorGroup.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Player/Mario.hpp"
#include "Game/Player/MarioActor.hpp"
#include "Game/Player/MarioHolder.hpp"
#undef protected
#undef private
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/System/HeapMemoryWatcher.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/GravityUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/Util/StarPointerUtil.hpp"
#include "JSystem/JKernel/JKRExpHeap.hpp"
#include "JSystem/JKernel/JKRSolidHeap.hpp"

#include "gxb/log.h"
#include "gxb/pad.h"
#include "port/stage_list.h"

// Classes are known by their tables, as in src/sdk/wpad/pointer_game.cpp
extern "C" const char _ZTV10SpinDriver[], _ZTV15SuperSpinDriver[], _ZTV9PowerStar[], _ZTV11EarthenPipe[], _ZTV14GCaptureTarget[], _ZTV10MarioActor[];

namespace {

constexpr int kSecond = 60;
constexpr int kMost = 2048;           // of the scene's actors. No stage has more
constexpr f32 kReached = 160.0f;      // Mario is about 160 tall
constexpr f32 kFarthest = 1.0e6f;     // no stage is that large
constexpr int kReport = 10 * kSecond;
constexpr int kStarAfter = 60 * kSecond;  // before that he doesn't look for the power star: it ends the level

enum Kind { kThing, kLaunch, kStar, kPipe, kPull };

struct {
    bool on;
    bool warps;
    char stage[32];
    int scenario;
    u32 random;
    int steps;                  // since the line
    int reads;                  // of the pad since the last step
    GxbScriptPad pad;
} self;

struct {
    int goal = -1;              // its number among the scene's actors
    Kind kind;
    f32 best;                   // how near he has been
    int since;                  // steps without getting nearer
    int busy;                   // steps left at the goal
    int jump, spin, crouch;     // steps left of holding a button
    int aside;                  // steps left of going around something
    f32 angle;
    int stuck, falls, quiet;    // steps: runs against something, has no ground, can't be moved
    int pause;                  // steps of the pause menu left
    int next_warp, next_pause, next_options, next_miss, next_talk;
    TVec3f was;
} now;

struct {
    unsigned reached, tried, launches, warps, misses, returns, lost;
    f32 way;
    unsigned ground, all;       // steps, of the last report
    bool bound, dead;
} sum;

u8 visits[kMost];

u32 any() {
    self.random ^= self.random << 13, self.random ^= self.random >> 17, self.random ^= self.random << 5;
    return self.random;
}
int upto(int n) { return static_cast<int>(any() % static_cast<u32>(n)); }
f32 part() { return static_cast<f32>(any() & 0xFFFF) / 65536.0f; }
int seconds(int from, int to) { return from * kSecond + upto((to - from) * kSecond); }

// Petari's <cmath> has little of its own
f32 long_of(f32 x, f32 y) { return __builtin_sqrtf(x * x + y * y); }
f32 wave(f32 x) { return static_cast<f32>(sin(static_cast<double>(x))); }
bool finite(const TVec3f& v) { return __builtin_isfinite(v.x) && __builtin_isfinite(v.y) && __builtin_isfinite(v.z); }

const AllLiveActorGroup* actors() { return MR::isExistSceneObj(SceneObj_AllLiveActorGroup) ? MR::getAllLiveActorGroup() : nullptr; }
const LiveActor* actor(int i) {
    const AllLiveActorGroup* const all = actors();
    return all && i >= 0 && i < all->mObjNum ? static_cast<const LiveActor*>(all->mObjArray[i]) : nullptr;
}
bool is(const LiveActor* a, const char* table) { return *reinterpret_cast<const char* const*>(a) == table + 8; }
Kind kind_of(const LiveActor* a) {
    if (is(a, _ZTV10SpinDriver) || is(a, _ZTV15SuperSpinDriver)) return kLaunch;
    if (is(a, _ZTV9PowerStar)) return kStar;
    if (is(a, _ZTV11EarthenPipe)) return kPipe;
    return is(a, _ZTV14GCaptureTarget) ? kPull : kThing;
}
const char* name_of(Kind kind) {
    static const char* const names[] = {"thing", "launch star", "power star", "pipe", "pull star"};
    return names[kind];
}

// Something with a place of its own. Those at 0 are helpers without one, those at Mario belong to him.
bool can_be_goal(const LiveActor* a, const TVec3f& mario) {
    const TVec3f& p = a->mPosition;
    if (a->mFlag.mIsDead || is(a, _ZTV10MarioActor) || !finite(p) || (p.x == 0.0f && p.y == 0.0f && p.z == 0.0f)) return false;
    if (__builtin_fabsf(p.x) > kFarthest || __builtin_fabsf(p.y) > kFarthest || __builtin_fabsf(p.z) > kFarthest) return false;
    if (kind_of(a) == kStar && self.steps < kStarAfter) return false;
    return p.distance(mario) > 60.0f;
}

void visited(int i) {
    if (i >= 0 && i < kMost && visits[i] < 250) ++visits[i];
}

void choose(const TVec3f& mario) {
    const AllLiveActorGroup* const all = actors();
    f32 least = 0;
    now.goal = -1;
    for (int i = 0; all && i < all->mObjNum && i < kMost; ++i) {
        const LiveActor* const a = actor(i);
        if (!can_be_goal(a, mario)) continue;
        const Kind kind = kind_of(a);
        static const f32 kWorth[] = {1.0f, 0.15f, 0.2f, 0.3f, 0.3f};
        const f32 far = a->mPosition.distance(mario), score = (far + 200.0f) * kWorth[kind] * static_cast<f32>(1 + 3 * visits[i]) * (0.6f + 0.8f * part());
        if (far > (kind == kThing ? 6000.0f : 15000.0f)) continue;
        if (now.goal < 0 || score < least) now.goal = i, least = score, now.kind = kind;
    }
    now.best = 1.0e9f, now.since = now.busy = 0;
    if (now.goal >= 0) ++sum.tried;
}

// Down beside something he has been at least often.
void warp(const TVec3f& mario) {
    const AllLiveActorGroup* const all = actors();
    int least = 256, found = -1;
    u32 count = 0;
    for (int i = 0; all && i < all->mObjNum && i < kMost; ++i) {
        const LiveActor* const a = actor(i);
        if (!can_be_goal(a, mario) || a->mFlag.mIsHiddenModel) continue;
        if (visits[i] < least) least = visits[i], count = 0;
        if (visits[i] == least && any() % ++count == 0) found = i;
    }
    now.next_warp = self.steps + seconds(25, 50);
    if (found < 0) return;
    const LiveActor* const a = actor(found);
    TVec3f down(0.0f, -1.0f, 0.0f), to = a->mPosition;
    MR::calcGravityVectorOrZero(MR::getMarioHolder()->getMarioActor(), to, &down, nullptr, 0);
    if (down.squared() < 0.01f) down.set(0.0f, -1.0f, 0.0f);
    to -= down * 200.0f;
    ++sum.warps;
    gxb_log("[roam] step %d: set down at %.0f %.0f %.0f, beside %s %d, table %08x", self.steps, to.x, to.y, to.z, name_of(kind_of(a)), found,
            *reinterpret_cast<const u32*>(a));
    MR::setPlayerPosAndWait(to);
    now.goal = found, now.kind = kind_of(a), now.best = 1.0e9f, now.since = now.busy = 0, now.falls = 0;
}

// The stick that moves Mario along `way`, as the game itself turns a stick into a direction.
void steer(const TVec3f& way, f32 turned) {
    Mario* const mario = MR::getMarioHolder()->getMarioActor()->mMario;
    const TVec3f smooth = mario->_398;  // the game counts the calls
    TVec3f right, up;
    MR::calcPlayerWorldPadDir(&right, 1.0f, 0.0f);
    MR::calcPlayerWorldPadDir(&up, 0.0f, 1.0f);
    mario->_398 = smooth;
    f32 x = way.dot(right), y = way.dot(up);
    const f32 all = long_of(x, y);
    if (!(all > 0.001f)) x = part() - 0.5f, y = part() - 0.5f;
    else x /= all, y /= all;
    const f32 c = wave(1.5707963f + turned), s = wave(turned);
    self.pad.stick[0] = x * c - y * s, self.pad.stick[1] = x * s + y * c;
}

void point_at(const TVec3f& at) {
    TVec2f screen;
    const TVec2f* const pointer = MR::getStarPointerScreenPosition(0);
    if (!pointer || !MR::calcScreenPosition(&screen, at)) return;
    const f32 x = screen.x - pointer->x, y = pointer->y - screen.y, far = long_of(x, y);
    if (!(far > 12.0f)) return;
    const f32 push = far > 120.0f ? 1.0f : 0.5f;
    self.pad.stick[2] = x / far * push, self.pad.stick[3] = y / far * push;
}

void heaps(char* text, unsigned size) {
    const HeapMemoryWatcher* const w = SingletonHolder<HeapMemoryWatcher>::get();
    const auto free = [](JKRHeap* heap) { return heap ? static_cast<int>(heap->getTotalFreeSize()) : 0; };
    snprintf(text, size, "%d %d %d %d %d %d", free(w->mStationedHeapNapa), free(w->mStationedHeapGDDR), free(w->mGameHeapNapa), free(w->mGameHeapGDDR),
             free(w->mSceneHeapNapa), free(w->mSceneHeapGDDR));
}

void report() {
    char free[96];
    heaps(free, sizeof free);
    const TVec3f& p = *MR::getPlayerPos();
    gxb_log("[roam] step %d in %s:%d: at %.0f %.0f %.0f, way %.0f, ground %u%%, reached %u of %u, launches %u, warps %u, misses %u, returns %u, lost %u, free %s",
            self.steps, SingletonHolder<GameSystem>::get()->mSceneController->mCurrSceneControlInfo.mStage,
            static_cast<int>(SingletonHolder<GameSystem>::get()->mSceneController->mCurrSceneControlInfo.mScenarioNo), p.x, p.y, p.z, sum.way,
            sum.all ? sum.ground * 100 / sum.all : 0, sum.reached, sum.tried, sum.launches, sum.warps, sum.misses, sum.returns, sum.lost, free);
    sum.ground = sum.all = 0;
}

// Windows, talks, cutscenes, whatever waits for the player.
void wait_for_the_game() {
    ++now.quiet;
    now.goal = -1, now.pause = 0;
    if (now.quiet % 40 < 6) self.pad.buttons |= GXB_PAD_A;
    if (now.quiet % 90 == 60 && upto(3) == 0) self.pad.stick[1] = upto(2) ? 1.0f : -1.0f;
    if (now.quiet % 900 > 810) self.pad.buttons = GXB_PAD_START;  // skips what can be skipped (U10)
}

void act(const TVec3f& mario) {
    const LiveActor* const a = actor(now.goal);
    if (!a || a->mFlag.mIsDead || kind_of(a) != now.kind) {  // taken, broken, or gone
        if (now.goal >= 0) visited(now.goal), ++sum.reached;
        choose(mario);
        return;
    }
    const TVec3f way = a->mPosition - mario;
    const f32 far = way.length();
    const TVec3f& down = *MR::getPlayerGravity();
    const f32 above = -way.dot(down);
    const TVec3f flat = way + down * above;

    if (now.kind == kPull && far < 2500.0f) {
        point_at(a->mPosition);
        if (self.steps % 200 > 30) self.pad.buttons |= GXB_PAD_A;
        if (++now.busy > 12 * kSecond) visited(now.goal), choose(mario);
        return;
    }
    if (far < now.best - 40.0f) now.best = far, now.since = 0;
    if (++now.since > (now.kind == kThing ? 5 : 10) * kSecond) {  // no way there from here
        visited(now.goal);
        return choose(mario);
    }
    if (far < (now.kind == kLaunch ? 350.0f : kReached)) {
        if (!now.busy) {
            now.busy = now.kind == kThing ? 40 + upto(80) : 4 * kSecond;
            ++sum.reached;
        }
        if (self.steps % 24 < 4) self.pad.buttons |= now.kind == kThing && upto(3) == 0 ? GXB_PAD_A : GXB_PAD_X;
        if (now.kind == kPipe && above < 60.0f && now.jump == 0) now.jump = 20;
        if (--now.busy == 0) visited(now.goal), choose(mario);
        return steer(flat, 0.0f);
    }

    // Against a wall: a jump, then around it to one side
    const bool ground = MR::isOnGroundPlayer();
    if (mario.distance(now.was) < 1.5f) ++now.stuck;
    else if (now.stuck) --now.stuck;
    if (now.stuck == 20 && ground) now.jump = 25;
    if (now.stuck > 50 && !now.aside) now.aside = 30 + upto(60), now.angle = (upto(2) ? 1.0f : -1.0f) * (0.8f + 1.4f * part()), now.stuck = 0;
    if (now.aside) --now.aside;
    steer(flat, now.aside ? now.angle : 0.0f);
    if (ground && !now.jump && (above > 150.0f && far < 700.0f ? self.steps % 30 == 0 : upto(150) == 0)) now.jump = 6 + upto(20);
    if (ground && !now.crouch && upto(500) == 0) now.crouch = 24, now.jump = 0;  // a long jump
    if (!now.spin && upto(140) == 0) now.spin = 5;
}

void play() {
    self.pad = GxbScriptPad{};
    if (!gxb_autopad_runs() || !MR::isEqualSceneName("Game")) return;
    const SceneControlInfo& scene = SingletonHolder<GameSystem>::get()->mSceneController->mCurrSceneControlInfo;
    if (strcmp(scene.mStage, self.stage)) {  // after a star, or the last life
        if (gxb_stage_list_can_leave() && gxb_stage_list_start(self.stage, self.scenario) == 1) ++sum.returns, gxb_log("[roam] step %d: back from %s", self.steps, scene.mStage);
        else wait_for_the_game();
        now.goal = -1;
        return;
    }
    if (!MR::isExistSceneObj(SceneObj_MarioHolder) || !MR::isExistMario()) return wait_for_the_game();
    if (MR::getPlayerLeft() < 4) MR::incPlayerLeft();
    const TVec3f mario = *MR::getPlayerPos();
    if (!finite(mario)) {
        if (self.steps % kSecond == 0) gxb_log("[roam] step %d: Mario's place is no number", self.steps);
        return;
    }
    const f32 moved = mario.distance(now.was);
    const bool dead = MR::isPlayerDead(), bound = MR::isPlayerInBind();
    if (dead && !sum.dead) ++sum.misses, now.goal = -1, now.falls = 0, now.next_warp = self.steps + seconds(20, 40);
    if (bound && !sum.bound && now.goal >= 0 && now.kind == kLaunch) ++sum.launches;
    sum.dead = dead, sum.bound = bound;
    ++sum.all;
    if (MR::isOnGroundPlayer()) ++sum.ground;
    if (moved < 200.0f) sum.way += moved;

    // The pause menu: its buttons lead out of the stage, so Start and Start again
    if (now.pause) {
        if (--now.pause < 6 || now.pause > 114) self.pad.buttons = GXB_PAD_START;
        now.was = mario;
        return;
    }
    if (dead || MR::isDemoActive() || MR::isOffPlayerControl() || MR::isNormalTalking() || MR::isSystemTalking()) {
        wait_for_the_game();
        now.was = mario;
        return;
    }
    now.quiet = 0;
    if (bound) {  // a launch star's flight, a pipe, a cannon, a pull star, somebody's grip
        if (self.steps % 30 < 5) self.pad.buttons |= upto(4) ? GXB_PAD_X : GXB_PAD_A;
        self.pad.stick[0] = wave(static_cast<f32>(self.steps) * 0.02f), self.pad.stick[1] = wave(1.5707963f + static_cast<f32>(self.steps) * 0.013f);
        if (now.goal >= 0 && now.kind == kPull) {
            self.pad.buttons |= GXB_PAD_A;
            if (++now.busy > 12 * kSecond) self.pad.buttons = GXB_PAD_L, visited(now.goal), now.goal = -1;
        }
        now.falls = 0, now.was = mario;
        return;
    }
    if (MR::isOnGroundPlayer() || MR::isPlayerSwimming() || moved < 0.5f) now.falls = 0;
    else if (++now.falls == 12 * kSecond) {
        ++sum.lost;
        gxb_log("[roam] step %d: 12 seconds without ground, at %.0f %.0f %.0f", self.steps, mario.x, mario.y, mario.z);
        if (self.warps) now.next_warp = 0;
    } else if (now.falls > 20 * kSecond) {
        now.falls = 0, gxb_autopad_miss();
    }
    if (self.warps && self.steps >= now.next_warp) {
        warp(mario);
        now.was = *MR::getPlayerPos();
        return;
    }
    if (self.steps >= now.next_pause) now.next_pause = self.steps + seconds(50, 100), now.pause = 120;
    if (self.steps >= now.next_miss) now.next_miss = self.steps + seconds(150, 260), gxb_log("[roam] step %d: a miss", self.steps), gxb_autopad_miss();
    if (self.steps >= now.next_options) {
        now.next_options = self.steps + seconds(90, 200);
        self.pad.buttons = GXB_PAD_BACK;  // let go in the next step, and then the screen opens
        return;
    }
    act(mario);
    if (now.crouch) {
        --now.crouch, self.pad.buttons |= GXB_PAD_L;
        if (now.crouch < 14) self.pad.buttons |= GXB_PAD_A;
    } else if (now.jump) {
        --now.jump, self.pad.buttons |= GXB_PAD_A;
    }
    if (now.spin) --now.spin, self.pad.buttons |= GXB_PAD_X;
    if (upto(400) == 0) self.pad.buttons |= GXB_PAD_R;
    if (self.steps % 600 > 520) self.pad.buttons |= self.steps % 1200 > 600 ? GXB_PAD_LEFT : GXB_PAD_WHITE;  // the camera
    if (now.kind != kPull) self.pad.stick[2] = wave(static_cast<f32>(self.steps) * 0.031f), self.pad.stick[3] = wave(1.5707963f + static_cast<f32>(self.steps) * 0.023f);
    now.was = mario;
}

// The pads are read, and the game does no step: something is being loaded, or the options are open. They are turned over and closed.
// Nothing is pressed that would check all files or leave the game.
void hold() {
    self.pad = GxbScriptPad{};
    if (self.reads % 12 > 4) return;
    static const u32 kButtons[] = {GXB_PAD_DOWN, GXB_PAD_DOWN, GXB_PAD_UP, GXB_PAD_R, GXB_PAD_L};
    static u32 button;
    if (self.reads % 12 == 0) button = self.reads > 150 ? GXB_PAD_B : kButtons[upto(5)];
    self.pad.buttons = button;
}

}  // namespace

extern "C" {

void gxb_roam(int seed, int warps) {
    const SceneControlInfo& scene = SingletonHolder<GameSystem>::get()->mSceneController->mCurrSceneControlInfo;
    self = {};
    self.on = true, self.warps = warps;
    self.random = static_cast<u32>(seed) * 0x9E3779B1u ^ 0x47584230u;
    if (!self.random) self.random = 1;
    strncpy(self.stage, scene.mStage, sizeof self.stage - 1);
    self.scenario = static_cast<int>(scene.mScenarioNo);
    now = {}, sum = {};
    now.next_warp = seconds(20, 40), now.next_pause = seconds(15, 60), now.next_options = seconds(30, 120), now.next_miss = seconds(90, 200);
    for (u8& seen : visits) seen = 0;
    gxb_log("[roam] seed %d in %s:%d%s", seed, self.stage, self.scenario, warps ? ", with warps" : "");
}

void gxb_roam_step() {
    if (!self.on) return;
    self.reads = 0;
    ++self.steps;
    play();
    if (self.steps % kReport == 0 && gxb_autopad_runs() && MR::isExistSceneObj(SceneObj_MarioHolder)) report();
}

int gxb_roam_pad(GxbScriptPad* pad) {
    if (!self.on) return 0;
    if (++self.reads > 3) hold();
    *pad = self.pad;
    return 1;
}

// For the tests of the tool: something goes wrong on purpose.
void gxb_roam_fault(const char* what) {
    gxb_log("[roam] a fault on purpose: %s", what);
    if (!strcmp(what, "crash")) *reinterpret_cast<volatile int*>(12) = 1;
    if (!strcmp(what, "hang")) {
        for (volatile int i = 0;; i = i + 1) {
        }
    }
    if (!strcmp(what, "leak")) SingletonHolder<HeapMemoryWatcher>::get()->mSceneHeapNapa->alloc(512, 4);
    if (!strcmp(what, "speed")) MR::getMarioHolder()->getMarioActor()->mVelocity.set(0.0f, 5.0e6f, 0.0f);
}

}  // extern "C"
#endif

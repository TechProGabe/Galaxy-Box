// SPDX-License-Identifier: GPL-3.0-only
//
// Plays by itself (Q03), to find what breaks after the first seconds of a level: a script's line "roam SEED", with "warps" and "home" after
// it. Developer builds only. tools/owner/roam.py runs it over all stages; docs/testing.md, "Roaming", says what it does.
//
// It goes where the game leads: from the observatory into a dome, there to the galaxies, to the list of a galaxy's stars and into the
// galaxy; out of it with a star, a miss or by the pause menu; and so on. With "home" it goes back to the stage that it began in instead.
//
// It presses buttons and nothing else, so what goes wrong could go wrong for a player too. What a player can't do: "warps" sets Mario
// down beside something he hasn't been at, which loads and draws parts that he would seldom reach; a miss now and then comes without a
// reason; from the files it goes back to where it began; and with "home" he never runs out of lives, because a game over would only show
// the same few screens again and again.
//
// What he does depends on the seed and on the game's state, which is the same in every run. So a seed repeats a run to the step.
//
// Memory: 15 KB of the image (`xbe`), 2 KB of that variables, in developer builds only.
#include "gxb/autopad.h"

#if GXB_DEVELOPER
#include <cmath>
#include <cstdio>
#include <cstring>

#define private public
#define protected public
#include "Game/AreaObj/AreaForm.hpp"
#include "Game/AreaObj/AreaObj.hpp"
#include "Game/AreaObj/AreaObjContainer.hpp"
#include "Game/LiveActor/AllLiveActorGroup.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/MapObj/MiniatureGalaxyHolder.hpp"
#include "Game/Player/Mario.hpp"
#include "Game/Player/MarioActor.hpp"
#include "Game/Player/MarioHolder.hpp"
#include "Game/System/GameDataHolder.hpp"
#undef protected
#undef private
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/GameDataFunction.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/System/GameSequenceDirector.hpp"
#include "Game/System/GameSequenceProgress.hpp"
#include "Game/System/HeapMemoryWatcher.hpp"
#include "Game/System/StarPointerOnOffController.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/GravityUtil.hpp"
#include "Game/Util/MapUtil.hpp"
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
extern "C" const char _ZTV17AstroDomeBlueStar[];

bool gxbRemoteInMenu();  // src/sdk/wpad/game.cpp

namespace {

constexpr int kSecond = 60;
constexpr int kMost = 2048;           // of the scene's actors. No stage has more
constexpr f32 kReached = 160.0f;      // Mario is about 160 tall
constexpr f32 kFarthest = 1.0e6f;     // no stage is that large
constexpr int kReport = 10 * kSecond;
constexpr int kStarAfter = 60 * kSecond;  // before that he doesn't look for the power star: it ends the level

constexpr int kDoors = 32;            // of a stage: places that lead to another one
constexpr char kDoor[] = "AstroChangeStageCube";

enum Kind { kThing, kLaunch, kStar, kPipe, kPull, kWayOut };
enum Leave { kByStar, kByMiss, kByMenu };

struct {
    bool on;
    bool warps, home, leaks;
    char stage[32];             // where it began
    int scenario;
    char here[32];              // the stage that `visits` is about
    int here_scenario;
    u32 random;
    int steps;                  // since the line
    int reads;                  // of the pad since the last step
    GxbScriptPad pad;
} self;

struct {
    int goal = -1;              // its number among the scene's actors, or kMost + that of a door
    Kind kind;
    f32 best;                   // how near he has been
    int since;                  // steps without getting nearer
    int busy;                   // steps left at the goal
    int jump, spin, crouch;     // steps left of holding a button
    int aside;                  // steps left of going around something
    f32 angle;
    int stuck, falls, quiet;    // steps: runs against something, has no ground, can't be moved
    int menu;                   // steps in a menu
    int away;                   // steps in a stage that he only passes through
    Leave leave;                // how he will leave the galaxy
    int next_warp, next_pause, next_options, next_miss, next_leave;
    TVec3f was;
} now;

struct {
    unsigned reached, tried, launches, warps, misses, returns, lost, scenes, menus;
    f32 way;
    unsigned ground, all;       // steps, of the last report
    bool bound, dead;
} sum;

u8 visits[kMost + kDoors];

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
    return is(a, _ZTV14GCaptureTarget) || is(a, _ZTV17AstroDomeBlueStar) ? kPull : kThing;
}
const char* name_of(Kind kind) {
    static const char* const names[] = {"thing", "launch star", "power star", "pipe", "pull star", "door"};
    return names[kind];
}

// Something with a place of its own. Those at 0 are helpers without one, those at Mario belong to him.
bool can_be_goal(const LiveActor* a, const TVec3f& mario) {
    const TVec3f& p = a->mPosition;
    if (a->mFlag.mIsDead || is(a, _ZTV10MarioActor) || !finite(p)) return false;
    if (p.x == 0.0f && p.y == 0.0f && p.z == 0.0f && kind_of(a) != kPull) return false;
    if (__builtin_fabsf(p.x) > kFarthest || __builtin_fabsf(p.y) > kFarthest || __builtin_fabsf(p.z) > kFarthest) return false;
    if (kind_of(a) == kStar && self.steps < kStarAfter) return false;
    return p.distance(mario) > 60.0f;
}

// Doors: areas in the observatory and its domes. With "home" he leaves them alone as far as he can.
int doors() {
    if (self.home || !MR::isExistSceneObj(SceneObj_AreaObjContainer)) return 0;
    const AreaObjMgr* const all = MR::getSceneObj<AreaObjContainer>(SceneObj_AreaObjContainer)->getManager(kDoor);
    const int n = all ? all->getNumAreaObj() : 0;
    return n < kDoors ? n : kDoors;
}
bool door(int i, TVec3f* at) {
    const AreaObj* const a = MR::getSceneObj<AreaObjContainer>(SceneObj_AreaObjContainer)->getManager(kDoor)->getAreaObj(i);
    if (!a->isValid() || a->mFormType > AreaForm::Type_Cube2) return false;
    a->getForm<AreaFormCube>()->calcWorldPos(at);
    return true;
}

void visited(int i) {
    if (i >= 0 && i < kMost + kDoors && visits[i] < 250) ++visits[i];
}

// The less, the sooner he goes there.
f32 worth(Kind kind, f32 far, int i) {
    static const f32 kWorth[] = {1.0f, 0.15f, 0.2f, 0.3f, 0.3f, 0.15f};
    if (kind == kWayOut && MR::isEqualStageName("AstroDome")) return (far + 200.0f) * 4.0f * (0.6f + 0.8f * part());  // the galaxies are there
    return (far + 200.0f) * kWorth[kind] * static_cast<f32>(1 + 3 * visits[i]) * (0.6f + 0.8f * part());
}

void choose(const TVec3f& mario) {
    const AllLiveActorGroup* const all = actors();
    f32 least = 0;
    now.goal = -1;
    for (int i = 0; all && i < all->mObjNum && i < kMost; ++i) {
        const LiveActor* const a = actor(i);
        if (!can_be_goal(a, mario)) continue;
        const Kind kind = kind_of(a);
        const f32 far = a->mPosition.distance(mario), score = worth(kind, far, i);
        if (far > (kind == kThing ? 6000.0f : 15000.0f)) continue;
        if (now.goal < 0 || score < least) now.goal = i, least = score, now.kind = kind;
    }
    TVec3f at;
    for (int i = 0; i < doors(); ++i) {
        if (!door(i, &at)) continue;
        const f32 score = worth(kWayOut, at.distance(mario), kMost + i);
        if (now.goal < 0 || score < least) now.goal = kMost + i, least = score, now.kind = kWayOut;
    }
    now.best = 1.0e9f, now.since = now.busy = 0;
    if (now.goal >= 0) ++sum.tried;
}

// Whether Mario can stand above a place: where there is gravity, and ground in its direction. `to` is a little above that ground.
bool ground_at(const TVec3f& place, TVec3f* to) {
    TVec3f down(0.0f, 0.0f, 0.0f), hit;
    MR::calcGravityVectorOrZero(MR::getMarioHolder()->getMarioActor(), place, &down, nullptr, 0);
    if (!finite(down) || down.squared() < 0.5f) return false;
    if (!MR::getFirstPolyOnLineToMap(&hit, nullptr, place - down * 150.0f, down * 1500.0f)) return false;
    *to = hit - down * 60.0f;
    return finite(*to);
}

void set_down(const TVec3f& to, int goal, Kind kind) {
    ++sum.warps;
    gxb_log("[roam] step %d: set down at %.0f %.0f %.0f, beside %s %d", self.steps, to.x, to.y, to.z, name_of(kind), goal);
    MR::setPlayerPosAndWait(to);
    now.goal = goal, now.kind = kind, now.best = 1.0e9f, now.since = now.busy = now.falls = 0;
}

// Down beside something he has been at least often, a door before anything else. star: beside the power star.
bool warp(const TVec3f& mario, bool star = false) {
    const AllLiveActorGroup* const all = actors();
    TVec3f at, to;
    now.next_warp = self.steps + seconds(25, 50);
    for (int i = 0; !star && i < doors(); ++i) {
        if (visits[kMost + i] || !door(i, &at) || !ground_at(at, &to)) continue;
        const f32 aside = wave(static_cast<f32>(self.steps));
        return set_down(to + TVec3f(300.0f * aside, 0.0f, 300.0f * wave(static_cast<f32>(self.steps) + 1.5707963f)), kMost + i, kWayOut), true;
    }
    for (int tries = 0; tries < 12; ++tries) {
        int least = 256, found = -1;
        u32 count = 0;
        for (int i = 0; all && i < all->mObjNum && i < kMost; ++i) {
            const LiveActor* const a = actor(i);
            if (star ? kind_of(a) != kStar || a->mFlag.mIsDead : !can_be_goal(a, mario) || a->mFlag.mIsHiddenModel) continue;
            if (visits[i] < least) least = visits[i], count = 0;
            if (visits[i] == least && any() % ++count == 0) found = i;
        }
        if (found < 0) return false;
        const LiveActor* const a = actor(found);
        if (ground_at(a->mPosition, &to) || star) return set_down(star ? a->mPosition : to, found, kind_of(a)), true;
        visited(found);  // it hangs over nothing
    }
    return false;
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

// False if it isn't on the screen.
bool point_at(const TVec3f& at) {
    TVec2f screen;
    const TVec2f* const pointer = MR::getStarPointerScreenPosition(0);
    if (!pointer || !MR::calcScreenPosition(&screen, at)) return false;
    const f32 x = screen.x - pointer->x, y = pointer->y - screen.y, far = long_of(x, y);
    if (!(far > 12.0f)) return true;
    const f32 push = far > 120.0f ? 1.0f : 0.5f;
    self.pad.stick[2] = x / far * push, self.pad.stick[3] = y / far * push;
    return true;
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
    gxb_log("[roam] step %d in %s:%d: at %.0f %.0f %.0f, to %s %d, way %.0f, ground %u%%, reached %u of %u, launches %u, warps %u, misses %u, returns %u, lost %u, scenes %u, menus %u, free %s",
            self.steps, SingletonHolder<GameSystem>::get()->mSceneController->mCurrSceneControlInfo.mStage,
            static_cast<int>(SingletonHolder<GameSystem>::get()->mSceneController->mCurrSceneControlInfo.mScenarioNo), p.x, p.y, p.z, name_of(now.kind), now.goal, sum.way,
            sum.all ? sum.ground * 100 / sum.all : 0, sum.reached, sum.tried, sum.launches, sum.warps, sum.misses, sum.returns, sum.lost, sum.scenes, sum.menus, free);
    sum.ground = sum.all = 0;
}

// Windows, talks, cutscenes, whatever waits for the player.
void wait_for_the_game() {
    ++now.quiet;
    now.goal = -1;
    if (now.quiet % 40 < 6) self.pad.buttons |= GXB_PAD_A;
    if (now.quiet % 90 == 60 && upto(3) == 0) self.pad.stick[1] = upto(2) ? 1.0f : -1.0f;
    if (now.quiet % 900 > 810) self.pad.buttons = GXB_PAD_START;  // skips what can be skipped (U10)
}

// Every menu, the list of a galaxy's stars, the galaxies in a dome and the windows with a question: the D-pad goes from one button to the
// next, A takes it. Where that leads is up to the seed: also back, to the options, out of the game to the files.
void choose_in_menu() {
    static u32 way;
    static bool takes, back;
    static int was;
    const int menu = SingletonHolder<GameSystem>::get()->mSequenceDirector->mGameSequenceProgress->mStarPointerOnOffController->mMode;
    if (now.menu++ == 0) ++sum.menus;
    if (now.menu == 1 || menu != was) gxb_log("[roam] step %d: menu %d", self.steps, menu);
    was = menu;
    const int at = now.menu % 30;
    if (at == 1) {
        static const u32 kWays[] = {GXB_PAD_UP, GXB_PAD_LEFT, GXB_PAD_RIGHT, GXB_PAD_DOWN, GXB_PAD_DOWN};
        way = kWays[upto(5)], takes = upto(3) > 0, back = upto(25) == 0;
    }
    // In a dome A only takes galaxies, not the button to leave: what is behind them is worth more
    const bool dome = menu == StarPointerMode_SphereSelectorOnReaction || menu == StarPointerMode_SphereSelectorFinger;
    if (at == 13 && dome && !MiniatureGalaxyFunction::getPointingMiniatureGalaxy()) takes = false;
    if (at < 6) self.pad.buttons = way;
    else if (at >= 14 && at < 20) self.pad.buttons = takes ? GXB_PAD_A : back ? GXB_PAD_B : 0;
    now.goal = -1;
}

bool place(int goal, TVec3f* at) {
    if (goal >= kMost) return now.kind == kWayOut && goal - kMost < doors() && door(goal - kMost, at);
    const LiveActor* const a = actor(goal);
    if (!a || a->mFlag.mIsDead || kind_of(a) != now.kind) return false;
    *at = a->mPosition;
    return true;
}

void act(const TVec3f& mario) {
    TVec3f at;
    if (!place(now.goal, &at)) {  // taken, broken, or gone
        if (now.goal >= 0) visited(now.goal), ++sum.reached;
        choose(mario);
        return;
    }
    const TVec3f way = at - mario;
    const f32 far = way.length();
    const TVec3f& down = *MR::getPlayerGravity();
    const f32 above = -way.dot(down);
    const TVec3f flat = way + down * above;

    if (now.kind == kPull && far < 2500.0f && point_at(at)) {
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

// Another stage, or the same one again
void arrive(const SceneControlInfo& scene) {
    if (strcmp(scene.mStage, self.here) || scene.mScenarioNo != self.here_scenario) {
        strncpy(self.here, scene.mStage, sizeof self.here - 1);
        self.here_scenario = static_cast<int>(scene.mScenarioNo);
        for (u8& seen : visits) seen = 0;
        ++sum.scenes;
        gxb_log("[roam] step %d: now in %s:%d", self.steps, self.here, self.here_scenario);
    }
    now.goal = -1, now.falls = now.quiet = now.menu = 0;
    if (self.home) return;
    now.leave = static_cast<Leave>(upto(3));
    now.next_leave = self.steps + (MR::isStageAstroLocation() ? seconds(60, 120) : seconds(10, 25));  // the observatory has doors
    now.next_warp = self.steps + seconds(5, 15);
}

// Out of a galaxy, or of the observatory to the files. Asked again until it has worked.
bool leaves(const TVec3f& mario) {
    if (self.home || self.steps < now.next_leave) return false;
    now.next_leave = self.steps + 5 * kSecond;
    if (now.leave == kByStar && self.warps && warp(mario, true)) return now.next_leave += 10 * kSecond, now.leave = kByMenu, true;
    if (now.leave == kByMiss) return gxb_log("[roam] step %d: a miss", self.steps), gxb_autopad_miss(), now.next_leave += 20 * kSecond, true;
    now.leave = kByMenu;
    self.pad.buttons = GXB_PAD_START;
    return true;
}

void play() {
    self.pad = GxbScriptPad{};
    static bool ran;
    const bool runs = gxb_stages_run();
    if (gxbRemoteInMenu() && (!runs || !MR::isStageFileSelect())) {
        ran = runs;
        return choose_in_menu();
    }
    now.menu = 0;
    if (!runs || !MR::isEqualSceneName("Game")) {
        ran = false;
        if (self.steps % 90 < 4) self.pad.buttons = GXB_PAD_A;  // somebody without patience
        return;
    }
    const SceneControlInfo& scene = SingletonHolder<GameSystem>::get()->mSceneController->mCurrSceneControlInfo;
    if (!ran) arrive(scene), now.away = 0;
    ran = true;
    const bool files = MR::isStageFileSelect();
    if (files || (self.home && strcmp(scene.mStage, self.stage))) {  // after a star, the last life, or the pause menu
        if (++now.away > (files ? 8 : 2) * kSecond && gxb_stage_list_can_leave() && gxb_stages_start(self.stage, self.scenario) == 1) {
            ++sum.returns, now.away = 0;
            gxb_log("[roam] step %d: back from %s", self.steps, scene.mStage);
        } else if (!files) {
            wait_for_the_game();
        }
        now.goal = -1;
        return;
    }
    if (!MR::isExistSceneObj(SceneObj_MarioHolder) || !MR::isExistMario()) return wait_for_the_game();
    if (self.home && MR::getPlayerLeft() < 4) MR::incPlayerLeft();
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
    if (leaves(mario)) {
        now.was = *MR::getPlayerPos();
        return;
    }
    if (self.steps >= now.next_pause) {
        now.next_pause = self.steps + seconds(50, 100), self.pad.buttons = GXB_PAD_START;
        return;
    }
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

void gxb_roam(int seed, int ways) {
    const SceneControlInfo& scene = SingletonHolder<GameSystem>::get()->mSceneController->mCurrSceneControlInfo;
    self = {};
    self.on = true, self.warps = ways & GXB_ROAM_WARPS, self.home = ways & GXB_ROAM_HOME;
    self.random = static_cast<u32>(seed) * 0x9E3779B1u ^ 0x47584230u;
    if (!self.random) self.random = 1;
    strncpy(self.stage, scene.mStage, sizeof self.stage - 1);
    self.scenario = static_cast<int>(scene.mScenarioNo);
    now = {}, sum = {};
    now.next_warp = seconds(20, 40), now.next_pause = seconds(15, 60), now.next_options = seconds(30, 120), now.next_miss = seconds(90, 200);
    now.next_leave = 1 << 30;
    arrive(scene);
    gxb_log("[roam] seed %d in %s:%d%s%s", seed, self.stage, self.scenario, self.warps ? ", with warps" : "", self.home ? ", home again" : "");
}

void gxb_roam_step() {
    if (!self.on) return;
    self.reads = 0;
    ++self.steps;
    if (self.leaks && gxb_stages_run()) SingletonHolder<HeapMemoryWatcher>::get()->mSceneHeapNapa->alloc(64, 4);
    play();
    if (self.steps % kReport == 0 && gxb_stages_run() && MR::isExistSceneObj(SceneObj_MarioHolder)) report();
}

int gxb_roam_pad(GxbScriptPad* pad) {
    if (!self.on) return 0;
    if (++self.reads > 3) hold();
    *pad = self.pad;
    return 1;
}

// For the tests of the tool: something goes wrong on purpose.
void gxb_roam_fault(const char* what) {
    gxb_log("[roam] on purpose: %s", what);
    if (!strcmp(what, "crash")) *reinterpret_cast<volatile int*>(12) = 1;
    if (!strcmp(what, "hang")) {
        for (volatile int i = 0;; i = i + 1) {
        }
    }
    if (!strcmp(what, "door")) return gxb_autopad_door();
    if (!strcmp(what, "luigi")) {  // not a fault: the save's name says whose it is, and the next scene loads his files
        if (char* const name = strstr(GameDataFunction::getCurrentGameDataHolder()->mName, "mario")) memcpy(name, "luigi", 5);
    }
    if (!strcmp(what, "leak")) self.leaks = true;  // 64 bytes in every step
    if (!strcmp(what, "speed")) {  // of all, since most of them set their own again. Mario always does. Not the ground
        for (int i = 0; i < kMost; ++i)
            if (LiveActor* const a = const_cast<LiveActor*>(actor(i)); a && !a->mFlag.mIsDead && !a->mCollisionParts) a->mVelocity.set(0.0f, 5.0e6f, 0.0f);
    }
}

}  // extern "C"
#endif

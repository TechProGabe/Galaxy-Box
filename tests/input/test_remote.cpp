// The synthetic Remote (src/sdk/wpad/) read by the game's own classes: WPadHolder, WPad and everything in it, GamePadUtil and the
// pause button check, from Petari, compiled for this computer. And next to Nintendo's KPAD.c, from Petari too, fed the same raw data.
#define private public
#define protected public
#include <Game/System/GameSystem.hpp>
#include <Game/System/GameSystemObjHolder.hpp>
#include <Game/System/PauseButtonCheckerInGame.hpp>
#include <Game/System/WPad.hpp>
#include <Game/System/WPadAcceleration.hpp>
#include <Game/System/WPadButton.hpp>
#include <Game/System/WPadHVSwing.hpp>
#include <Game/System/WPadHolder.hpp>
#include <Game/System/WPadPointer.hpp>
#include <Game/System/WPadRumble.hpp>
#include <Game/System/WPadStick.hpp>
#include <Game/Util/GamePadUtil.hpp>
#include <Game/Util/SingletonHolder.hpp>
#include <revolution/kpad.h>
#undef private
#undef protected

#include "gxb/pad.h"
#include "gxb/skip.h"
#include "sdk/wpad/remote.h"

extern "C" int printf(const char*, ...);
extern "C" void exit(int);
extern "C" void* calloc(__SIZE_TYPE__, __SIZE_TYPE__);

#define CHECK(what) \
    do { \
        if (!(what)) printf("%s:%d: failed in %s, step %d: %s\n", __FILE__, __LINE__, __func__, steps, #what), exit(1); \
    } while (0)

// --- the pads, and what else the code asks for ---

static int steps, polls;
static GxbPad pads[GXB_PADS];
static int motor[GXB_PADS];
static int spoke[4];  // connects minus disconnects that reached the speaker code

extern "C" {
void gxb_pad_poll() { ++polls; }
const GxbPad* gxb_pad_get(int port) { return &pads[port]; }
void gxb_pad_rumble(int port, int percent) { motor[port] = percent; }
void gxb_log(const char*, ...) {}
u8 SCGetAspectRatio() { return 0; }
}
void gxb_pointer_scene(int, gxb::PointerScene* scene) { *scene = {608, 456, true, true, false, false, false, false, false}; }
void SpkSystem_connect(s32 chan) { ++spoke[chan]; }

static unsigned seed = 1;
static int pick(int n) {
    seed = seed * 1664525u + 1013904223u;
    return static_cast<int>((seed >> 8) % static_cast<unsigned>(n));
}
static f32 size(f32 x) { return x < 0 ? -x : x; }
static bool near(f32 a, f32 b, f32 most = 0.002f) { return size(a - b) <= most; }

static void plug(int port) { ++pads[port].times, pads[port].connected = 1; }
static void pull(int port) {
    unsigned times = pads[port].times;
    pads[port] = GxbPad();
    pads[port].times = times;
}

static WPadHolder* holder;
static void step(int times = 1) {
    while (times--) ++steps, holder->update();
}
static void quiet() {
    const unsigned times = pads[0].times;
    pads[0] = GxbPad();
    pads[0].times = times, pads[0].connected = 1;
    step(60);
}

// --- what the game sees at first, with a pad, and after it is pulled ---

static void connecting() {
    step(3);
    CHECK(!MR::isConnectedWPad(0) && holder->mReadDataInfoArray[0].getValidStatusCount() == 0);
    plug(2);  // any port will do
    step();
    CHECK(MR::isConnectedWPad(0) && MR::getWPad(0)->mIsSubPadConnected && !MR::isConnectedWPad(1) && gxb::remote_port(0) == 2);
    int samples = 0;
    for (int i = 0; i < 60; ++i) {
        step();
        s32 count = MR::getWPad(0)->getValidStatusCount();
        CHECK(count == 3 || count == 4);
        samples += count;
        for (s32 s = 0; s < count; ++s) {
            const KPADStatus& status = *MR::getWPad(0)->getKPadStatus(s);
            CHECK(status.dev_type == WPAD_DEV_FREESTYLE && status.wpad_err == WPAD_ERR_NONE && status.data_format == WPAD_FMT_FREESTYLE_ACC_DPD);
        }
        for (s32 chan = 1; chan < 4; ++chan) CHECK(holder->mReadDataInfoArray[chan].getValidStatusCount() == 0);
    }
    CHECK(samples == 200 && polls == steps);

    pads[2].held = GXB_PAD_A | GXB_PAD_L, pads[2].lx = 1;
    MR::getWPad(0)->getRumbleInstance()->vibratePatternIfNotExist(&pads, "最強");
    step(3);
    CHECK(MR::getPlayerLevelA() && MR::getPlayerStickX() == 1 && motor[2] == 100);

    // Pulled in the middle of it: everything is let go, once, and the game's callback has heard it.
    pull(2);
    step();
    CHECK(!MR::isConnectedWPad(0) && !MR::getWPad(0)->mIsSubPadConnected);
    CHECK(!MR::getPlayerLevelA() && MR::testSubPadReleaseZ(0) && MR::getPlayerStickX() == 0 && !MR::isCorePadPointInScreen(0));
    step();
    CHECK(!MR::testSubPadReleaseZ(0) && !MR::getWPad(0)->mStick->isChanged());
    step(5);
    CHECK(holder->mReadDataInfoArray[0].getValidStatusCount() == 0 && !MR::testPadButtonAnyWithoutHome(0));
    plug(0);
    step();
    CHECK(MR::isConnectedWPad(0) && gxb::remote_port(0) == 0);

    // A pad that lies in another port takes over when something is pressed on it, and that press does nothing yet.
    plug(3);
    step(5);
    CHECK(gxb::remote_port(0) == 0);
    pull(0);
    step(30);
    CHECK(!MR::isConnectedWPad(0));
    pads[3].held = GXB_PAD_A;
    step();
    CHECK(MR::isConnectedWPad(0) && gxb::remote_port(0) == 3 && !MR::getPlayerLevelA());
    pads[3].held = 0, step(), pads[3].held = GXB_PAD_A, step();
    CHECK(MR::getPlayerTriggerA());

    // Swapped between two steps, in the same port: a new pad, so the game hears both.
    int before = spoke[0];
    pull(3), plug(3), step();
    CHECK(MR::isConnectedWPad(0) && gxb::remote_port(0) == 3 && spoke[0] == before + 1);

    // Two players: only when asked for (I04).
    plug(1), step(5);
    CHECK(!MR::isConnectedWPad(1));
    gxb::remote_players(2), step(10);
    CHECK(MR::isConnectedWPad(1) && gxb::remote_port(1) == 1 && MR::isCorePadPointInScreen(1));
    pads[1].held = GXB_PAD_A, step();
    CHECK(MR::testCorePadTriggerA(1) && !MR::testCorePadTriggerA(0));
    pads[1].held = 0, pull(3), step(10);
    CHECK(!MR::isConnectedWPad(0) && MR::isConnectedWPad(1));
    pads[1].held = GXB_PAD_START, step();  // the co-star goes on alone
    CHECK(MR::isConnectedWPad(0) && !MR::isConnectedWPad(1) && gxb::remote_port(0) == 1);
    gxb::remote_players(1), pull(1), step(3), plug(0), step();
    CHECK(gxb::remote_port(0) == 0);
    quiet();
}

// Any plugs and unplugs of any pads: the game's idea of who is connected always matches a pad that is there.
static void random_plugs() {
    gxb::remote_players(2);
    for (int i = 0; i < 200000; ++i) {
        for (int port = 0; port < GXB_PADS; ++port) {
            if (pick(60) == 0) {
                if (pads[port].connected) pull(port); else plug(port);
            } else if (pads[port].connected && pick(20) == 0) {
                pads[port].held = 1u << pick(24) & 0xFF00FFu;
            }
        }
        if (pick(5000) == 0) gxb::remote_players(1 + pick(2));
        step();
        int one = gxb::remote_port(0), two = gxb::remote_port(1);
        CHECK(one < 0 || one != two);
        for (int chan = 0; chan < 2; ++chan) {
            int port = gxb::remote_port(chan);
            CHECK(MR::isConnectedWPad(chan) == (port >= 0) && MR::getWPad(chan)->mIsSubPadConnected == (port >= 0));
            if (port >= 0) CHECK(pads[port].connected);
            if (port < 0 && MR::getWPad(chan)->getValidStatusCount() == 0) CHECK(!MR::testPadButtonAnyWithoutHome(chan) && MR::getSubPadStickX(chan) == 0);
        }
    }
    for (int port = 0; port < GXB_PADS; ++port) pull(port);
    gxb::remote_players(1), step(5), plug(0), step();
    quiet();
}

// --- buttons and the stick, through the functions the game's actions call ---

static bool can_spin, in_menu, can_grab;
// The game never asks for these two.
static bool core_left(s32 chan) { return MR::getWPad(chan)->mButton->testButtonLeft(); }
static bool core_right(s32 chan) { return MR::getWPad(chan)->mButton->testButtonRight(); }

static void buttons() {
    struct {
        unsigned xbox;
        bool (*held)(s32);
        bool (*trigger)(s32);
    } table[] = {
        {GXB_PAD_A, MR::testCorePadButtonA, MR::testCorePadTriggerA},
        {GXB_PAD_R, MR::testCorePadButtonB, MR::testCorePadTriggerB},
        {GXB_PAD_B, MR::testCorePadButtonB, MR::testCorePadTriggerB},  // in menus
        {GXB_PAD_L, MR::testSubPadButtonZ, MR::testSubPadTriggerZ},
        {GXB_PAD_WHITE, MR::testSubPadButtonC, MR::testSubPadTriggerC},
        {GXB_PAD_LSTICK, MR::testSubPadButtonC, MR::testSubPadTriggerC},
        {GXB_PAD_UP, MR::testCorePadButtonUp, MR::testCorePadTriggerUp},
        {GXB_PAD_DOWN, MR::testCorePadButtonDown, MR::testCorePadTriggerDown},
        {GXB_PAD_LEFT, core_left, MR::testCorePadTriggerLeft},
        {GXB_PAD_RIGHT, core_right, MR::testCorePadTriggerRight},
        {GXB_PAD_START, MR::testCorePadButtonPlus, MR::testCorePadTriggerPlus},
        {GXB_PAD_BACK, MR::testCorePadButtonMinus, MR::testCorePadTriggerMinus},
    };
    for (auto& row : table) {
        bool longer = row.xbox == GXB_PAD_START || row.xbox == GXB_PAD_BACK;
        pads[0].held = row.xbox, step();
        CHECK(row.held(0) && row.trigger(0));
        step();
        CHECK(row.held(0) && !row.trigger(0));
        pads[0].held = 0, step(longer ? 20 : 1);
        CHECK(!row.held(0) && !row.trigger(0) && !MR::testPadButtonAnyWithoutHome(0));
    }
    // All of them at random. Each function follows its own buttons and no others.
    unsigned before = 0;
    int plus = 0, minus = 0;
    for (int i = 0; i < 20000; ++i) {
        unsigned held = before;
        if (pick(3) == 0) held ^= 1u << pick(24) & 0xFF00FFu;
        pads[0].held = held, step();
        // White with Back is for a picture of the screen (gxb/shot.h) and no C
        auto game = [](unsigned h) { return h & GXB_PAD_BACK ? h & ~GXB_PAD_WHITE : h; };
        auto was = [&](unsigned bits) { return (game(before) & bits) != 0; };
        auto is = [&](unsigned bits) { return (game(held) & bits) != 0; };
        for (auto& row : table) {
            unsigned bits = 0;
            for (auto& other : table) bits |= other.held == row.held ? other.xbox : 0;
            if (row.xbox == GXB_PAD_START || row.xbox == GXB_PAD_BACK) {
                int& left = row.xbox == GXB_PAD_START ? plus : minus;
                bool old = was(bits) || left > 0;
                left = is(bits) && !was(bits) ? 14 : left ? left - 1 : 0;
                CHECK(row.held(0) == (is(bits) || left > 0) && row.trigger(0) == (row.held(0) && !old));
            } else {
                CHECK(row.held(0) == is(bits) && row.trigger(0) == (is(bits) && !was(bits)));
            }
        }
        CHECK(MR::testSubPadReleaseZ(0) == (was(GXB_PAD_L) && !is(GXB_PAD_L)));
        CHECK(!MR::testCorePadButton1(0) && !MR::testCorePadButton2(0) && !MR::testCorePadTriggerHome(0));
        before = held;
    }
    quiet();

    pads[0].lx = 0.5f, pads[0].ly = -0.75f, step();
    CHECK(MR::getPlayerStickX() == 0.5f && MR::getPlayerStickY() == -0.75f);
    CHECK(MR::testSubPadStickTriggerRight(0) && MR::testSubPadStickTriggerDown(0) && !MR::testSubPadStickTriggerUp(0));
    pads[0].lx = 0, pads[0].ly = 1, step();
    CHECK(MR::testSubPadStickTriggerUp(0) && !MR::testSubPadStickTriggerLeft(0));

    // B: cancels in menus, spins in play. What it was when pressed is what it stays.
    quiet();
    can_spin = true;
    pads[0].held = GXB_PAD_B, step();
    CHECK(MR::isCorePadSwing(0) && !MR::testCorePadButtonB(0));
    can_spin = false, step();
    CHECK(!MR::testCorePadButtonB(0));
    quiet();

    // The right trigger: A with the pointer on a pull star, for as long as it is held, and else the Remote's B
    can_grab = true;
    pads[0].held = GXB_PAD_R, step();
    CHECK(MR::testCorePadButtonA(0) && MR::testCorePadTriggerA(0) && !MR::testCorePadButtonB(0));
    can_grab = false, step(40);
    CHECK(MR::testCorePadButtonA(0) && !MR::testCorePadTriggerA(0) && !MR::testCorePadButtonB(0));
    pads[0].held = 0, step();
    CHECK(!MR::testCorePadButtonA(0) && !MR::testCorePadButtonB(0));
    pads[0].held = GXB_PAD_R, step();
    CHECK(!MR::testCorePadButtonA(0) && MR::testCorePadTriggerB(0));
    can_grab = true, step(5);  // shooting goes on when a star gets under the pointer
    CHECK(!MR::testCorePadButtonA(0) && MR::testCorePadButtonB(0));
    pads[0].held = GXB_PAD_R | GXB_PAD_A, step();
    CHECK(MR::testCorePadTriggerA(0) && MR::testCorePadButtonB(0));
    quiet();
    // The co-star has no pull stars and always shoots
    plug(1), gxb::remote_players(2), step(5);
    pads[1].held = GXB_PAD_R, step();
    CHECK(MR::testCorePadButtonB(1) && !MR::testCorePadButtonA(1));
    pads[1].held = 0, gxb::remote_players(1), pull(1), step(5);
    can_grab = false;
    quiet();
}

// --- spins ---

struct Swings {
    int first = 0, length = 0, edges = 0, triggers = 0, other = 0;
};

// Presses `button` every `every` steps, `presses` times, and watches a hand until it is quiet again.
static Swings swing(unsigned button, int every, int presses) {
    Swings seen;
    const bool nunchuk = button == GXB_PAD_Y;
    bool before = false;
    for (int i = 0; i < every * presses + 40; ++i) {
        pads[0].held = i % every < (every + 1) / 2 && i / every < presses ? button : 0;
        step();
        bool now = nunchuk ? MR::isSubPadSwing(0) : MR::isCorePadSwing(0);
        seen.other += nunchuk ? MR::isCorePadSwing(0) : MR::isSubPadSwing(0);
        if (now && !seen.edges) seen.first = i;
        seen.edges += now && !before, seen.length += now;
        seen.triggers += nunchuk ? MR::getWPad(0)->mSubPadSwing->mIsTriggerSwing : MR::isCorePadSwingTrigger(0);
        before = now;
        CHECK(MR::isPadSwing(0) == (MR::isCorePadSwing(0) || MR::isSubPadSwing(0)));
        TVec3f felt;
        MR::getCorePadAcceleration(&felt, 0);
        CHECK(felt.x == 0 && near(felt.z, 1));  // steering a ray reads these two; a spin must not turn it
    }
    CHECK(!before);
    return seen;
}

static void spins() {
    for (int i = 0; i < 300; ++i) {  // without a press nothing swings, whatever else is done
        pads[0].held = (1u << pick(24) & 0xFF00FFu) & ~static_cast<unsigned>(GXB_PAD_X | GXB_PAD_Y);
        pads[0].lx = (pick(201) - 100) / 100.0f, pads[0].rx = (pick(201) - 100) / 100.0f;
        step();
        CHECK(!MR::isPadSwing(0) && !MR::isCorePadSwingTrigger(0));
    }
    quiet();
    for (int phase = 0; phase < 6; ++phase) {
        step();  // so that each of 3, 3 and 4 samples is the first
        Swings one = swing(GXB_PAD_X, 1, 1);
        CHECK(one.first == 0 && one.length >= 5 && one.length <= 7 && one.edges == 1 && one.triggers == 1 && !one.other);
        step();
        one = swing(GXB_PAD_Y, 1, 1);
        CHECK(one.first <= 1 && one.length >= 4 && one.length <= 7 && one.edges == 1 && one.triggers == 1 && !one.other);
    }
    // Again and again. From 14 steps apart every press is a swing of its own, also for swimming, which asks for the trigger.
    const unsigned hands[] = {GXB_PAD_X, GXB_PAD_Y};
    for (unsigned button : hands) {
        for (int every = 14; every < 60; ++every) {
            Swings many = swing(button, every, 12);
            CHECK(many.edges == 12 && many.triggers == 12 && !many.other);
        }
        for (int every = 2; every < 14; ++every) {  // faster than the game can tell apart: as many as it can
            Swings many = swing(button, every, 60);
            CHECK(many.edges == many.triggers && many.edges >= every * 60 / 16 - 1 && !many.other);
        }
    }
    quiet();
}

// --- pause ---

static void pausing() {
    PauseButtonCheckerInGame checker;
    // Start tapped for one step, at any moment around a spin.
    const unsigned hands[] = {0, GXB_PAD_X, GXB_PAD_Y}, signs[] = {GXB_PAD_START, GXB_PAD_BACK};
    for (unsigned spin : hands) {
        for (unsigned button : signs) {
            for (int when = -30; when <= 30; ++when) {
                int paused = 0;
                for (int i = -30; i < 60; ++i) {
                    pads[0].held = (i == 0 ? spin : 0) | (i == when ? button : 0);
                    step();
                    checker.update();
                    paused += button == GXB_PAD_START ? checker.isPermitToPlusPause() : checker.isPermitToMinusPause();
                }
                CHECK(paused == 1);
            }
        }
    }
    // And while spinning again and again.
    for (int every = 2; every < 30; ++every) {
        for (int when = 0; when < 30; ++when) {
            int paused = 0;
            for (int i = 0; i < 90; ++i) {
                pads[0].held = (i % every < (every + 1) / 2 ? GXB_PAD_X : 0) | (i == when + 20 ? GXB_PAD_START : 0);
                step();
                checker.update();
                paused += checker.isPermitToPlusPause();
            }
            CHECK(paused == 1);
        }
    }
    quiet();
}

// --- pointer ---

static void pointer() {
    WPadPointer& pointer = *MR::getWPad(0)->mPointer;
    CHECK(MR::isCorePadPointInScreen(0) && !pointer.mIsPointerMoved && MR::getCorePadDistanceToDisplay(0) == 1);
    TVec2f at, level, before;
    MR::getCorePadPointingPos(&at, 0);
    pointer.getHorizonVec(&level);
    CHECK(level.x == 1 && level.y == 0);
    pads[0].held = GXB_PAD_RSTICK, step(), pads[0].held = 0, step();
    MR::getCorePadPointingPos(&at, 0);
    CHECK(at.x == 0 && at.y == 0);

    pads[0].rx = -1, step(60);
    MR::getCorePadPointingPos(&at, 0);
    CHECK(at.x == -1 && at.y == 0 && MR::isCorePadPointInScreen(0));
    pads[0].rx = 0, step();
    pads[0].rx = 1;
    int took = 0;
    for (; at.x < 1; ++took) {
        before = at;
        step();
        MR::getCorePadPointingPos(&at, 0);
        CHECK(at.x > before.x && at.x - before.x < 0.06f && pointer.mIsPointerMoved);
        // Every sample of the step is there, oldest last in time order, evenly spaced: the game draws its trail from them.
        s32 past = MR::getCorePadEnablePastCount(0);
        CHECK(past == MR::getWPad(0)->getValidStatusCount());
        for (s32 i = 1; i < past; ++i) {
            TVec2f newer, older;
            MR::getCorePadPastPointingPos(&newer, i - 1, 0), MR::getCorePadPastPointingPos(&older, i, 0);
            CHECK(newer.x > older.x || newer.x == 1);
        }
    }
    CHECK(took >= 46 && took <= 56);  // about 0.8 s from edge to edge

    pads[0].rx = 0, pads[0].ry = 1, step(60);  // up is up
    MR::getCorePadPointingPos(&at, 0);
    CHECK(at.x == 1 && at.y == -1 && !pointer.mIsPointerMoved);
    for (int i = 0; i < 20000; ++i) {
        if (pick(20) == 0) pads[0].rx = (pick(201) - 100) / 100.0f, pads[0].ry = (pick(201) - 100) / 100.0f;
        if (pick(200) == 0) MR::resetWPad();  // a new scene
        step();
        MR::getCorePadPointingPos(&at, 0);
        CHECK(MR::isCorePadPointInScreen(0) && size(at.x) <= 1 && size(at.y) <= 1);
    }
    quiet();
}

// In menus the left stick moves the pointer too, and the game sees no stick. In play it is as if none of this were there.
static void menu_stick() {
    TVec2f at, before, play, menu;
    auto where = [](TVec2f& to) { MR::getCorePadPointingPos(&to, 0); };
    auto center = [] { pads[0].held = GXB_PAD_RSTICK, step(), pads[0].held = 0, step(); };
    auto no_stick = [] { return MR::getSubPadStickX(0) == 0 && MR::getSubPadStickY(0) == 0; };

    center();
    pads[0].lx = 1, step(10), where(at);
    CHECK(at.x == 0 && at.y == 0 && MR::getSubPadStickX(0) > 0.9f);
    // It was steering when the menu came: nothing moves until it has been let go
    in_menu = true, step(10), where(at);
    CHECK(at.x == 0 && at.y == 0 && no_stick());
    pads[0].lx = 0, step(), pads[0].lx = 1, step(10), where(menu);
    CHECK(menu.x > 0.1f && menu.y == 0 && no_stick());
    CHECK(!MR::testSubPadStickTriggerRight(0));  // no page turns
    // Mario has it back at once, and the pointer stays
    in_menu = false, step(10), where(at);
    CHECK(at.x == menu.x && at.y == 0 && MR::getSubPadStickX(0) > 0.9f);
    pads[0].lx = 0, step();

    // The same way and speed as the right one, whichever way; both together aren't faster
    in_menu = true;
    const float ways[][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {0.6f, 0.8f}, {-0.3f, 0.2f}};
    for (auto& way : ways) {
        center(), pads[0].rx = way[0], pads[0].ry = way[1], step(12), where(play), pads[0].rx = pads[0].ry = 0;
        center(), pads[0].lx = way[0], pads[0].ly = way[1], step(12), where(menu);
        CHECK(play.x == menu.x && play.y == menu.y && (play.x != 0 || play.y != 0) && no_stick());
        pads[0].lx = pads[0].ly = 0;
    }
    center(), pads[0].rx = 1, step(12), where(play);
    pads[0].rx = 0, center(), pads[0].rx = pads[0].lx = 1, step(12), where(menu);
    CHECK(play.x == menu.x);
    pads[0].rx = pads[0].lx = 0, center();

    // The co-star's left stick does nothing there
    plug(1), gxb::remote_players(2), step(5);
    MR::getCorePadPointingPos(&before, 1);
    pads[1].lx = 1, step(10);
    MR::getCorePadPointingPos(&at, 1);
    CHECK(at.x == before.x && at.y == before.y);
    pads[1].lx = 0, gxb::remote_players(1), pull(1), step(5);
    in_menu = false;
    quiet();
}

static void rumble() {
    CHECK(motor[0] == 0);
    CHECK(MR::getWPad(0)->getRumbleInstance()->vibratePatternIfNotExist(&pads, "強"));
    int shaking = 0;
    for (int i = 0; i < 120; ++i) step(), shaking += motor[0] == 100;
    CHECK(shaking > 3 && shaking < 100 && motor[0] == 0);
    MR::getWPad(0)->getRumbleInstance()->vibratePatternIfNotExist(&pads, "最強【長】");
    step(2);
    CHECK(motor[0] == 100);
    MR::getWPad(0)->getRumbleInstance()->pause();  // as the game's pause does
    CHECK(motor[0] == 0);
    MR::getWPad(0)->getRumbleInstance()->stop();
    quiet();
}

// --- tilt: nothing yet, but what I03 gives reaches the game ---

static void lean(int, const GxbPad& pad, gxb::Vec& remote, gxb::Vec&) {
    remote.x = 0.6f * pad.lx;
    remote.y = -0.8f;
}
static void tilt() {
    gxb::remote_hooks.tilt = lean;
    pads[0].lx = 1;
    step(30);
    TVec3f felt;
    MR::getCorePadAcceleration(&felt, 0);
    CHECK(near(felt.x, -0.6f) && near(felt.z, 0.8f) && near(felt.y, 0));
    gxb::remote_hooks.tilt = nullptr;
    quiet();
}

// --- next to Nintendo's KPAD ---

extern "C" {
void ref_KPADInit();
s32 ref_KPADRead(s32, KPADStatus*, u32);
void ref_KPADSetAccParam(s32, f32, f32);
void ref_KPADSetBtnRepeat(s32, f32, f32);

static WPADFSStatus raw;
static WPADSamplingCallback sampled;
const s16 kUnit = 9000;  // 1 g. A real Remote says about 100, which would hide small differences
void ref_WPADInit() {}
s32 ref_WPADGetStatus() { return WPAD_STATE_SETUP; }
s32 ref_WPADProbe(s32, u32* type) {
    if (type) *type = WPAD_DEV_FREESTYLE;
    return WPAD_ERR_NONE;
}
void ref_WPADRead(s32, void* out) { *static_cast<WPADFSStatus*>(out) = raw; }
u32 ref_WPADGetDataFormat(s32) { return WPAD_FMT_FREESTYLE_ACC_DPD; }
s32 ref_WPADSetDataFormat(s32, u32) { return WPAD_ERR_NONE; }
void ref_WPADGetAccGravityUnit(s32, u32, WPADAcc* unit) { unit->x = unit->y = unit->z = kUnit; }
WPADSamplingCallback ref_WPADSetSamplingCallback(s32, WPADSamplingCallback callback) {
    sampled = callback;
    return nullptr;
}
BOOL ref_WPADIsDpdEnabled(s32) { return TRUE; }
s32 ref_WPADControlDpd(s32 chan, u32, WPADCallback callback) { return callback(chan, WPAD_ERR_NONE), WPAD_ERR_NONE; }
u8 ref_WPADGetDpdSensitivity() { return 3; }
u8 ref_WPADGetSensorBarPosition() { return WPAD_SENSOR_BAR_POS_TOP; }
void ref_WPADControlMotor(s32, u32) {}
int ref_OSDisableInterrupts() { return 0; }
int ref_OSRestoreInterrupts(int) { return 0; }
void ref_OSRegisterVersion(const char*) {}
}

static s16 counts(f32 g, f32 limit) {
    g = g < -limit ? -limit : g > limit ? limit : g;
    return static_cast<s16>(g * kUnit + (g < 0 ? -0.5f : 0.5f));
}

static void like_nintendos() {
    ref_KPADInit();
    ref_KPADSetAccParam(0, 0.0f, 0.15f);  // what the game sets
    ref_KPADSetBtnRepeat(0, 1.0f / 2.4f, 1.0f / 6.0f);
    raw.dev = WPAD_DEV_FREESTYLE, raw.err = WPAD_ERR_NONE;
    raw.obj[0].x = 452, raw.obj[1].x = 571;  // the sensor bar straight ahead
    raw.obj[0].y = raw.obj[1].y = 383;
    raw.obj[0].size = raw.obj[1].size = 5, raw.obj[1].traceId = 1;
    KPADStatus theirs[120], ours[120];
    ref_KPADRead(0, theirs, 120);

    pull(0), step(5), plug(0);
    gxb::Shake remote(gxb::Shake::kRemote), nunchuk(gxb::Shake::kNunchuk);
    unsigned before = 0;
    int repeats = 0, seen = 0, tapped[2] = {};
    for (int i = 0; i < 30000; ++i) {
        if (pick(i / 5000 % 2 ? 90 : 4) == 0) pads[0].held ^= 1u << pick(24) & 0xFF00FFu;
        if (pads[0].held & ~before & GXB_PAD_X) remote.press();
        if (pads[0].held & ~before & GXB_PAD_Y) nunchuk.press();
        const unsigned signs[] = {GXB_PAD_START, GXB_PAD_BACK};
        for (int s = 0; s < 2; ++s) tapped[s] = pads[0].held & ~before & signs[s] ? 14 : tapped[s] ? tapped[s] - 1 : 0;
        if (tapped[0] || tapped[1]) remote.forget();
        before = pads[0].held;
        ++steps;
        s32 count = KPADRead(0, ours, 120);
        for (s32 s = 0; s < count; ++s) {
            gxb::Vec a = remote.sample(), b = nunchuk.sample();
            raw.button = static_cast<u16>(ours[0].hold & KPAD_BUTTON_MASK);
            raw.accX = counts(-a.x, 3.4f), raw.accY = counts(a.z, 3.4f), raw.accZ = counts(1 - a.y, 3.4f);
            raw.fsAccX = counts(-b.x, 2.1f), raw.fsAccY = counts(b.z, 2.1f), raw.fsAccZ = counts(1 - b.y, 2.1f);
            sampled(0);
        }
        CHECK(ref_KPADRead(0, theirs, 120) == count);
        for (s32 s = 0; s < count; ++s) {
            const KPADStatus &t = theirs[s], &o = ours[s];
            CHECK(o.hold == t.hold && o.trig == t.trig && o.release == t.release);
            CHECK(near(o.acc.x, t.acc.x) && near(o.acc.y, t.acc.y) && near(o.acc.z, t.acc.z));
            CHECK(near(o.acc_value, t.acc_value) && near(o.acc_speed, t.acc_speed));
            const auto &to = t.ex_status.fs, &oo = o.ex_status.fs;
            CHECK(near(oo.acc.x, to.acc.x) && near(oo.acc.y, to.acc.y) && near(oo.acc.z, to.acc.z));
            CHECK(near(oo.acc_value, to.acc_value) && near(oo.acc_speed, to.acc_speed));
            CHECK(o.dev_type == t.dev_type && o.wpad_err == t.wpad_err && o.data_format == t.data_format);
            if (t.dpd_valid_fg == 2) {
                ++seen;
                CHECK(o.dpd_valid_fg == 2 && near(o.horizon.x, t.horizon.x) && near(o.horizon.y, t.horizon.y));
            }
        }
        repeats += (theirs[0].hold & KPAD_BUTTON_RPT) != 0;
    }
    CHECK(repeats > 1000 && seen > 50000);
    KPADStatus few[2];
    pads[0].held = GXB_PAD_RSTICK, ++steps, KPADRead(0, ours, 120);
    pads[0].held = 0, pads[0].rx = 1, ++steps;
    CHECK(KPADRead(0, few, 2) == 2 && few[0].pos.x > few[1].pos.x);  // the newest ones when there is less room
    CHECK(KPADRead(3, few, 2) == 0);
    quiet();
}

// --- skipping a movie with Start (src/port/skip.cpp) ---

static void skipping() {
    PauseButtonCheckerInGame checker;
    int skipped = 0, paused = 0, seen = 0, hints = 0, part = 0;
    const auto play = [&](unsigned held, bool scene, int times) {
        skipped = paused = seen = hints = 0;
        while (times--) {
            pads[0].held = held;
            step();
            skipped += scene && gxb_skip();
            checker.update();
            paused += checker.isPermitToPlusPause();
            seen += MR::testCorePadButtonPlus(0);
            part = gxb_skip_hint();
            hints += part >= 0;
        }
    };
    gxb::remote_hooks.taken = gxb_skip_pad;
    quiet();
    // Untouched, the scene stays clean, and a push of a stick is no press
    play(0, true, 100); CHECK(!skipped && !hints);
    pads[0].lx = 1;
    play(GXB_PAD_LSTICK, true, 100); CHECK(!skipped && !hints);
    pads[0].lx = 0;
    // A press shows for two seconds how it works, and the game gets it all the same
    play(GXB_PAD_A, true, 1); CHECK(hints == 1 && part == 0 && MR::getPlayerTriggerA());
    play(0, true, 200); CHECK(hints == 119 && !skipped);
    // Start let go too soon, twice: it doesn't add up
    for (int i = 0; i < 2; ++i) {
        play(GXB_PAD_START, true, 59); CHECK(!skipped && !seen && part == 98);
        play(0, true, 30); CHECK(!skipped && !seen && part == 0);
    }
    // For long enough: once, and in the scene that follows it takes a new press. The game sees nothing of it, so nothing pauses
    play(GXB_PAD_START, true, 60); CHECK(skipped == 1 && !seen && part < 0);
    play(GXB_PAD_START, false, 30); CHECK(!seen);
    play(GXB_PAD_START, true, 200); CHECK(!skipped && !seen && !hints);
    play(GXB_PAD_START, false, 100); CHECK(!paused && !seen);
    play(0, false, 1);
    play(GXB_PAD_START, false, 60); CHECK(paused == 1 && !hints);
    play(0, false, 60);
    // The scene ends by itself while Start is held
    play(GXB_PAD_START, true, 59); CHECK(!skipped);
    play(GXB_PAD_START, false, 100); CHECK(!paused && !seen && !hints);
    CHECK(!gxb_skip());
    play(0, false, 60);
    // Held since before the scene, it counts from there on
    play(GXB_PAD_START, false, 60); CHECK(paused == 1);
    play(GXB_PAD_START, true, 60); CHECK(!skipped);
    play(GXB_PAD_START, true, 1); CHECK(skipped == 1);
    gxb::remote_hooks.taken = nullptr;
    quiet();
}

// A scene of the game that is on its way to its end (src/port/scenes_game.cpp): the player's buttons are away, and ours turn its pages
static void scenes() {
    int asked = 0, hints = 0, triggers = 0, held = 0, others = 0;
    const auto play = [&](unsigned pad, bool talk, int times) {
        asked = hints = triggers = held = others = 0;
        while (times--) {
            pads[0].held = pad;
            step();
            asked += talk && gxb_skip_talk();
            hints += gxb_skip_hint() >= 0;
            triggers += MR::testCorePadTriggerA(0);
            held += MR::testCorePadButtonA(0);
            others += MR::testCorePadButtonB(0) || MR::testCorePadButtonPlus(0);
        }
    };
    gxb::remote_hooks.taken = gxb_skip_pad;
    gxb::remote_hooks.given = gxb_skip_given;
    quiet();
    // Who reads turns the pages with A, and isn't told of Start. Any other button does tell
    play(GXB_PAD_A, true, 30); CHECK(!hints && triggers == 1 && held == 30);
    play(GXB_PAD_A | GXB_PAD_B, true, 30); CHECK(hints == 30);
    play(0, true, 200);
    play(GXB_PAD_START, true, 60); CHECK(asked == 1 && !others);
    // On its way: whatever the player does, the game sees only our A, and that only where it waits for one
    const int ways[] = {GXB_SKIP_SLOW, GXB_SKIP_FAST};
    for (const int how : ways) {
        gxb_skip_run(how);
        CHECK(gxb_skip_fast() == (how == GXB_SKIP_FAST));
        play(GXB_PAD_A | GXB_PAD_B | GXB_PAD_START, false, 100); CHECK(!triggers && !held && !others && hints == 100);
        gxb_skip_press_a(1);
        play(GXB_PAD_A | GXB_PAD_B, false, 160); CHECK(triggers == 10 && held >= 130 && held <= 140 && !others);
        gxb_skip_press_a(0);
        play(GXB_PAD_A, false, 40); CHECK(!triggers && !held);
    }
    // Over: what is still held then is the player's again, but for Start
    play(GXB_PAD_START, false, 10);
    gxb_skip_run(GXB_SKIP_NOT);
    play(GXB_PAD_START, false, 30); CHECK(!others && !hints);
    play(GXB_PAD_B, false, 10); CHECK(others == 10);
    gxb::remote_hooks.taken = nullptr;
    gxb::remote_hooks.given = nullptr;
    quiet();
}

int main() {
    GameSystem* system = static_cast<GameSystem*>(calloc(1, sizeof(GameSystem)));
    system->mObjHolder = static_cast<GameSystemObjHolder*>(calloc(1, sizeof(GameSystemObjHolder)));
    SingletonHolder<GameSystem>::sInstance = system;
    holder = system->mObjHolder->mWPadHolder = new WPadHolder();
    gxb::remote_hooks.in_play = [] { return can_spin; };
    gxb::remote_hooks.in_menu = [] { return in_menu; };
    gxb::remote_hooks.grabs = [] { return can_grab; };
    gxb::remote_hooks.pointer = gxb::pointer_step;

    connecting();
    random_plugs();
    buttons();
    spins();
    pausing();
    skipping();
    scenes();
    pointer();
    menu_stick();
    rumble();
    tilt();
    like_nintendos();
    printf("remote: plugs, buttons, spins, pause, skipping, pointer, left stick in menus, rumble, tilt, KPAD.c: ok, %d steps\n", steps);
    return 0;
}

// SPDX-License-Identifier: GPL-3.0-only
//
// Skipping the scenes that the game plays itself (U10, gxb/skip.h): `DemoDirector`'s demos. Built with the game's headers.
//
// None is cut. Its flags, switches, places and music hang on steps in its middle and on the ends of its animations, so it runs to its end, only
// fast: the same steps, many of them for each picture, behind black and in silence. What a step does doesn't depend on that, so everything is as if
// it had been watched. Where it waits for A (somebody talks, a letter, the window with the stars) we press A, as a player who doesn't read would. A
// question is never answered: the scene is seen again as long as the game asks something.
//
// Which demos: only the long ones, by the time in their tables, and the prologue. In a galaxy the hint would be on the screen all the time: its
// scenes are many and short. docs/controls-and-ui.md has the list.
#ifndef GXB_HOST
#define private public  // the game has no way to ask whether a demo waits
#define protected public
#include "Game/Demo/DemoDirector.hpp"
#include "Game/Demo/DemoExecutor.hpp"
#include "Game/Demo/DemoTimeKeeper.hpp"
#include "Game/NPC/TalkDirector.hpp"
#undef private
#undef protected
#include "Game/AudioLib/AudSystem.hpp"
#include "Game/AudioLib/AudWrap.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/GameSequenceFunction.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include <cstring>

#include "gxb/autopad.h"
#include "gxb/clock.h"
#include "gxb/frame.h"
#include "gxb/game_audio.h"
#include "gxb/log.h"
#include "gxb/pad.h"
#include "gxb/skip.h"
#include "sdk/wpad/remote.h"

#define NERVE(name)                          \
    class name : public Nerve {              \
    public:                                  \
        virtual void execute(Spine*) const;  \
        static name sInstance;               \
    }
namespace NrvTalkDirector {
NERVE(TalkDirectorNrvTalk);
NERVE(TalkDirectorNrvSlct);
}  // namespace NrvTalkDirector
namespace NrvGameSystemSceneController {
NERVE(GameSystemSceneControllerNormal);
}
extern "C" bool gxb_save_busy(void);  // src/sdk/nand/nand.cpp
bool gxbRemoteInMenu();               // src/sdk/wpad/game.cpp

namespace {

// The game's names for its demos are Japanese, in Shift-JIS.
constexpr char kPictureBook[] = "\x83\x76\x83\x8d\x83\x8d\x81\x5b\x83\x4f\x83\x66\x83\x82";  // the prologue's, and the letter after it
constexpr char kReading[] = "\x83\x8d\x83\x5b\x83\x62\x83\x5e\x98\x4e\x93\xc7";          // Rosalina's book, which the player opened to read

constexpr int kLong = 60 * 12;                          // steps, without what is waited for
constexpr int kMostSteps = 60 * 60 * 5;                 // the longest scene is far shorter. Something waits for what doesn't come
constexpr unsigned long long kMostTime = 40000000000ull;  // ns
constexpr float kLouder = 1.0f / 20;                    // a step, afterwards

struct {
    bool on;
    const char* name;
    const NameObj* starter;
    int steps;
    unsigned long long since;
} run;
float loud = 1.0f;

bool is(const char* name, const char* other) { return !strcmp(name, other); }

// Nothing is being loaded
bool plays() {
    GameSystem* const system = SingletonHolder<GameSystem>::get();
    GameSystemSceneController* const c = system ? system->mSceneController : nullptr;
    return c && c->mScene && !c->mNextNerve && c->isCurrentNerve(GET_NERVE(GameSystemSceneController, GameSystemSceneControllerNormal)) &&
           MR::isEqualSceneName("Game") && MR::isExistSceneObj(SceneObj_DemoDirector);
}

int length(const DemoTimeKeeper& time) {
    int steps = 0;
    for (int i = 0; i < time.mNumPartInfos; ++i) steps += time.mMainPartInfos[i].mTotalStep;
    return steps;
}

bool can_be_skipped(const DemoDirector& demo) {
    if (!demo.mIsActive || !demo._30) return false;
    if (is(demo._30, kPictureBook)) return true;
    // _38: with the game's black bars, which it puts around what is only watched
    return demo._38 && demo.mExecutor && demo.mExecutor->mTimeKeeper && length(*demo.mExecutor->mTimeKeeper) >= kLong && !is(demo._30, kReading);
}

TalkDirector* talks() { return MR::isExistSceneObj(SceneObj_TalkDirector) ? MR::getSceneObj<TalkDirector>(SceneObj_TalkDirector) : nullptr; }

// The player has to choose, or something else has the screen: a movie, a save, a map
bool taken() {
    TalkDirector* const talk = talks();
    return (talk && talk->isNerve(GET_NERVE(TalkDirector, TalkDirectorNrvSlct))) || gxbRemoteInMenu() || MR::isActiveMoviePlayer() || gxb_save_busy() ||
           GameSequenceFunction::isActiveSaveDataHandleSequence();
}

bool waits_for_a(const DemoDirector& demo) {
    TalkDirector* const talk = talks();
    if (talk && talk->isSystemTalking()) return talk->isNerve(GET_NERVE(TalkDirector, TalkDirectorNrvTalk));
    if (demo.mExecutor && demo.mExecutor->mTimeKeeper && demo.mExecutor->mTimeKeeper->mIsPaused) return true;
    if (MR::isExistSceneObj(SceneObj_GameSceneLayoutHolder) && !MR::isDeadInformationMessage()) return true;
    return is(demo._30, kPictureBook);
}

void begin(const DemoDirector& demo) {
    run = {true, demo._30, demo._2C, 0, gxb_time_ns()};
    gxb_skip_run(gxb_scenes_slow ? GXB_SKIP_SLOW : GXB_SKIP_FAST);
    if (!gxb_skip_fast()) return;
    gxb_frame_fast(1);
    loud = 0.0f;
    gxbDspQuiet(loud);
    // What is being said would go on beside the next scene
    if (AudSystem* const sound = AudWrap::getSystem()) sound->mSeMgr.stop(5);
    for (int player = 0; player < 2; ++player) {
        const int port = gxb::remote_port(player);
        if (port >= 0) gxb_pad_rumble(port, 0);
    }
}

void end(const char* why) {
    gxb_log("[skip] %s, after %d steps in %u ms", why, run.steps, static_cast<unsigned>((gxb_time_ns() - run.since) / 1000000));
    run.on = false;
    gxb_skip_run(GXB_SKIP_NOT);
    gxb_frame_fast(0);
}

#if GXB_DEVELOPER
// For scripts: the places demo1, demo-end1 and so on, and what they are in the log, in hexadecimal digits since the names aren't ASCII
void watch(const DemoDirector* demo) {
    static const char* name;
    static const NameObj* starter;
    const bool active = demo && demo->mIsActive;
    if (name && (!active || demo->_30 != name || demo->_2C != starter)) {
        name = nullptr;
        gxb_autopad_again("demo-end");
    }
    if (!active || name) return;
    name = demo->_30;
    starter = demo->_2C;
    char hex[2 * 48 + 1] = {};
    for (int i = 0; name[i] && i < 48; ++i) {
        for (int j = 0; j < 2; ++j) hex[2 * i + j] = "0123456789abcdef"[static_cast<unsigned char>(name[i]) >> (j ? 0 : 4) & 15];
    }
    gxb_log("[demo] %s: %s%s", hex, can_be_skipped(*demo) ? "fast" : "not skipped", demo->mExecutor ? ", with a table" : "");
    gxb_autopad_again("demo");
}
#endif

}  // namespace

bool gxb_scenes_slow;

extern "C" void gxb_scenes_step() {
    const DemoDirector* const demo = plays() ? MR::getSceneObj<DemoDirector>(SceneObj_DemoDirector) : nullptr;
#if GXB_DEVELOPER
    watch(demo);
#endif
    if (!run.on && loud < 1.0f) {
        loud = loud + kLouder < 1.0f ? loud + kLouder : 1.0f;
        gxbDspQuiet(loud);
    }
    const bool can = demo && can_be_skipped(*demo);
    if (run.on) {
        ++run.steps;
        // The next one with the same name, by the same actor, is the same scene going on: one part of it after the other
        if (!can || demo->_30 != run.name || demo->_2C != run.starter) return end("the scene is over");
        if (taken()) return end("the scene waits for the player");
        if (run.steps >= kMostSteps || (!gxb_scenes_slow && gxb_time_ns() - run.since >= kMostTime)) return end("the scene doesn't end");
        return gxb_skip_press_a(waits_for_a(*demo));
    }
    if (!can || taken()) return;
    // Where A turns pages, it alone doesn't bring the hint
    if (waits_for_a(*demo) ? gxb_skip_talk() : gxb_skip()) begin(*demo);
}
#endif

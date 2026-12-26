// SPDX-License-Identifier: GPL-3.0-only
//
// The state hash (H04): eight numbers for each step of the game, of what decides how it goes on. Two programs that are told the same
// and give the same numbers play the same game; what is only drawn isn't in them. tools/statehash.py compares, docs/testing.md has the
// format. Developer builds only, and only while a script plays: other input can't be repeated. Built with the game's headers.
//
// No address goes into a number, since another build has others. A nerve is known by when it was first seen. Only values that the
// game keeps in memory are read, nothing is called that computes, so the hash can't change what it looks at. One thing here does:
// each scene gets its own random seed, because a console loads for a number of steps that nobody can repeat.
//
// Memory: 7 KB of statics (`xbe`), in developer builds only.
#include "gxb/autopad.h"

#if GXB_DEVELOPER
#include <cstdio>
#include <cstring>

#define private public
#define protected public
#include "Game/Camera/CameraContext.hpp"
#include "Game/LiveActor/AllLiveActorGroup.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/LiveActor/Spine.hpp"
#include "Game/Player/Mario.hpp"
#include "Game/Player/MarioActor.hpp"
#include "Game/Player/MarioHolder.hpp"
#undef protected
#undef private
#include "Game/Scene/Scene.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Screen/LensFlare.hpp"
#include "Game/System/GameDataTemporaryInGalaxy.hpp"
#include "Game/System/GameSequenceDirector.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemObjHolder.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"

namespace {

GxbStateRecord record;
bool running, counts;  // counts: in a stage. The logo lasts as long as its files take, so no two of them are alike

struct Hash {
    u32 h = 0x811C9DC5;

    void add(u32 v) {
        // The rotation brings a float's sign down to where the product spreads it. Without it two changed signs cancel out
        h ^= v;
        h = (h << 13 | h >> 19) * 0x9E3779B1;
    }
    // Whole words of an object, from one member up to another
    void add(const void* from, const void* to) {
        const u32* p = static_cast<const u32*>(from);
        for (const u32* const end = static_cast<const u32*>(to); p < end; ++p) add(*p);
    }
};

// 1, 2, 3 in the order in which nerves are first met. 0: none
u32 number_of(const Nerve* nerve) {
    constexpr u32 kRoom = 1024;
    static const Nerve* known[kRoom];
    static u16 numbers[kRoom], count;
    if (!nerve) return 0;
    for (u32 i = (reinterpret_cast<u32>(nerve) >> 2) * 0x9E3779B1 >> 22, tries = 0; tries < kRoom; i = (i + 1) % kRoom, ++tries) {
        if (known[i] == nerve) return numbers[i];
        if (!known[i]) {
            known[i] = nerve;
            return numbers[i] = ++count;
        }
    }
    return 0xFFFF;  // more nerves than any game of an hour meets
}

void add(Hash& h, const Spine* spine) {
    if (!spine) return h.add(0);
    h.add(number_of(spine->mCurrNerve) << 16 | number_of(spine->mNextNerve));
    h.add(static_cast<u32>(spine->mStep));
}

void flags(const LiveActor* a, u32 out[3]) {
    memcpy(out, &a->mFlag, 8);
    out[2] = static_cast<u32>(a->mFlag.mIsInvalidClipping) << 16 | a->NameObj::mFlag;
}

// The flare's three models stand where the last answer from the picture says (src/fx/query.cpp), so they differ when other steps are
// drawn. Nothing in the game looks at them.
bool is_flare(const LiveActor* a) {
    if (!MR::isExistSceneObj(SceneObj_LensFlareDirector)) return false;
    const LensFlareDirector* const d = MR::getSceneObj<LensFlareDirector>(SceneObj_LensFlareDirector);
    return a == d->mRing || a == d->mGlow || a == d->mLine;
}

AllLiveActorGroup* actors() {
    return MR::isExistSceneObj(SceneObj_AllLiveActorGroup) ? MR::getAllLiveActorGroup() : nullptr;
}

u32 hash_player() {
    Hash h;
    const MarioActor* const actor = MR::isExistSceneObj(SceneObj_MarioHolder) ? MR::getMarioHolder()->getMarioActor() : nullptr;
    if (!actor) return 0;
    h.add(actor->mHealth), h.add(actor->mWaterLife), h.add(actor->mPlayerMode);
    if (const Mario* const m = actor->mMario) {
        // What lies between these has no pointers: its movement, its speeds, its timers. Left out is what a new Mario has from whatever
        // was in memory before: the states of the step before (0x2C to 0x37), and the padding after three small members
        h.add(&m->mMovementStates, &m->_2C);
        h.add(&m->_38, &m->_274), h.add(m->_274);
        h.add(&m->mWalkSpeed, &m->_3D4), h.add(m->_3D4);
        h.add(&m->_3D8, &m->_42C), h.add(m->_42C);
        h.add(&m->_430, &m->_454 + 1);
        h.add(&m->mVerticalSpeed, &m->_4BC + 1);
    }
    return h.h;
}

void hash_step() {
    GameSystem* const system = SingletonHolder<GameSystem>::get();
    const GameSystemSceneController* const controller = system->mSceneController;
    const GxbScriptPad* const pad = gxb_autopad_last();
    Hash h;
    h.add(pad->buttons), h.add(pad->stick, pad->stick + 4);
    record.part[GXB_STATE_PAD] = h.h;
    record.part[GXB_STATE_RANDOM] = system->mObjHolder->mRandom.mSeed;

    Hash game;
    add(game, controller->mScene->mSpine);
    game.add(static_cast<u32>(controller->mCurrSceneControlInfo.mScenarioNo));
    if (const GameSequenceDirector* const sequence = system->mSequenceDirector) {
        if (const GameDataTemporaryInGalaxy* const data = sequence->mGameDataTemporaryInGalaxy) {
            game.add(data->mStageClearStatus), game.add(static_cast<u32>(data->mStarPieceNum)), game.add(static_cast<u32>(data->mCoinNum));
        }
    }

    record.part[GXB_STATE_PLAYER] = hash_player();
    Hash places, speeds, states;
    const AllLiveActorGroup* const all = actors();
    const s32 count = all ? all->mObjNum : 0;
    game.add(static_cast<u32>(count));
    for (s32 i = 0; i < count; ++i) {
        const LiveActor* const a = static_cast<const LiveActor*>(all->mObjArray[i]);
        if (is_flare(a)) continue;
        u32 f[3];
        flags(a, f);
        states.add(f[0]), states.add(f[1]), states.add(f[2]);
        if (a->mFlag.mIsDead) continue;  // it gets a new place and state when it appears
        places.add(static_cast<u32>(i));
        places.add(&a->mPosition, &a->mVelocity);
        speeds.add(&a->mVelocity, &a->mModelManager);
        add(states, a->mSpine);
    }
    record.part[GXB_STATE_GAME] = game.h;
    record.part[GXB_STATE_PLACES] = places.h, record.part[GXB_STATE_SPEEDS] = speeds.h, record.part[GXB_STATE_STATES] = states.h;

    Hash camera;
    if (MR::isExistSceneObj(SceneObj_CameraContext)) {
        const auto& view = MR::getSceneObj<CameraContext>(SceneObj_CameraContext)->mView;
        camera.add(&view, &view + 1);
    }
    record.part[GXB_STATE_CAMERA] = camera.h;
    record.actors = static_cast<u32>(count);
}

void seed() {
    SingletonHolder<GameSystem>::get()->mObjHolder->mRandom.mSeed = 0x47584230 + record.scene;
}

}  // namespace

extern "C" {

void gxb_statehash_step() {
    const bool now = gxb_autopad_runs();
    if (now != running) {
        running = now;
        if (now) {
            ++record.scene, record.step = 0;
            const SceneControlInfo& scene = SingletonHolder<GameSystem>::get()->mSceneController->mCurrSceneControlInfo;
            gxb_autopad_scene(record.scene, scene.mScene, scene.mStage);
            counts = scene.mStage[0];
        }
        seed();
    } else if (now) {
        ++record.step;
    }
    if (!now || !counts) return;
    hash_step();
    gxb_autopad_record(&record);
}

// For a script's "state" line: all living actors, one in a line. Numbers as bits, names as bytes: tools/statehash.py reads them.
void gxb_statehash_details() {
    const AllLiveActorGroup* const all = running ? actors() : nullptr;
    char line[400];
    for (s32 i = 0; all && i < all->mObjNum; ++i) {
        const LiveActor* const a = static_cast<const LiveActor*>(all->mObjArray[i]);
        if (a->mFlag.mIsDead) continue;
        u32 f[3];
        flags(a, f);
        const Spine* const s = a->mSpine;
        int n = snprintf(line, sizeof line, "%u %u %d ", static_cast<unsigned>(record.scene), static_cast<unsigned>(record.step), static_cast<int>(i));
        const char* name = a->mName ? a->mName : "";
        for (int k = 0; k < 40 && *name; ++k) n += snprintf(line + n, sizeof line - n, "%02x", static_cast<unsigned char>(*name++));
        n += snprintf(line + n, sizeof line - n, "- %08x%08x%08x %u %u %d", static_cast<unsigned>(f[0]), static_cast<unsigned>(f[1]),
                      static_cast<unsigned>(f[2]), s ? static_cast<unsigned>(number_of(s->mCurrNerve)) : 0,
                      s ? static_cast<unsigned>(number_of(s->mNextNerve)) : 0, s ? static_cast<int>(s->mStep) : 0);
        for (const u32* p = reinterpret_cast<const u32*>(&a->mPosition); p < reinterpret_cast<const u32*>(&a->mModelManager); ++p) {
            n += snprintf(line + n, sizeof line - n, " %08x", static_cast<unsigned>(*p));
        }
        line[n++] = '\n';
        gxb_autopad_details(line, static_cast<unsigned>(n));
    }
}

}  // extern "C"
#endif

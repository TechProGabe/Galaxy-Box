// SPDX-License-Identifier: GPL-3.0-only
//
// Scripted input (H03): what it has to know of the game, and the stage select. Built with the game's headers.
//
// A stage starts as the game's own stage select did it: requestChangeStageInGameWithSyncGameData() gives the player the stars that
// open the stage, in the user file in memory, and asks for the scene change. That needs a scene to change from, so it is done in the
// file select or in another stage, never in the logo.
#include "gxb/autopad.h"
#include "gxb/log.h"
#include "port/stage_list.h"

#include <cstdio>

#if GXB_DEVELOPER
#define private public  // the game has no way to ask how far its title is
#include "Game/Map/FileSelector.hpp"
#include "Game/NameObj/NameObjHolder.hpp"
#include "Game/Screen/TitleSequenceProduct.hpp"
#undef private
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Screen/SimpleLayout.hpp"
#include "Game/System/GalaxyStatusAccessor.hpp"
#include "Game/System/GameSequenceFunction.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/System/ScenarioDataParser.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/SequenceUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/Util/StringUtil.hpp"

// Nerves have no names, and are declared where they are defined.
#define NERVE(name)                          \
    class name : public Nerve {              \
    public:                                  \
        virtual void execute(Spine*) const;  \
        static name sInstance;               \
    }
namespace NrvFileSelector {
NERVE(FileSelectorNrvTitleEnd);
NERVE(FileSelectorNrvFileSelect);
}  // namespace NrvFileSelector
namespace NrvGameSystemSceneController {
NERVE(GameSystemSceneControllerNormal);
}
extern "C" const char _ZTV12FileSelector[];  // an object's name comes from the disc, so it is known by its class

namespace {

char wanted[32];       // the stage that was asked for and isn't there yet
FileSelector* select;  // while its scene runs
bool running;          // since the last step
struct {
    char stage[32];
    int scenario;
} here, before;        // the scenes in the order of play, for gxb_autopad_where
unsigned scenes, steps;

GameSystemSceneController* controller() {
    GameSystem* system = SingletonHolder<GameSystem>::get();
    return system ? system->mSceneController : nullptr;
}

// The scene runs: nothing is being loaded, and the wipe over the change is done with.
bool runs() {
    GameSystemSceneController* c = controller();
    return c && c->mScene && !c->mNextNerve && c->isCurrentNerve(GET_NERVE(GameSystemSceneController, GameSystemSceneControllerNormal));
}

FileSelector* find_select() {
    auto& all = controller()->mObjHolder->mObjArray;
    for (int i = 0; i < all.size(); ++i) {
        if (*reinterpret_cast<const char**>(all[i]) == _ZTV12FileSelector + 8) return reinterpret_cast<FileSelector*>(all[i]);
    }
    return nullptr;
}

}  // namespace

extern "C" {

int gxb_autopad_runs() { return runs(); }

unsigned gxb_autopad_where(char* text, unsigned size) {
    snprintf(text, size, "%s:%d, step %u, after %s:%d", here.stage, here.scenario, steps, before.stage[0] ? before.stage : "nothing", before.scenario);
    return scenes;
}

void gxb_late_file(const char* path) {
    if (!runs() || !MR::isEqualSceneName("Game")) return;  // the logo scene is there to load
    const SceneControlInfo& now = controller()->mCurrSceneControlInfo;
    gxb_log("[late] %s %s", now.mStage, path);
}

void gxb_autopad_step() {
    if (!runs()) {
        select = nullptr;
        running = false;
        return gxb_stage_list_step(0);
    }
    if (MR::isEqualSceneName("Logo")) return gxb_autopad_place("logo");
    if (!MR::isEqualSceneName("Game")) return;
    if (wanted[0] && MR::isEqualStageName(wanted)) {
        gxb_autopad_place("stage");
        gxb_autopad_place(wanted);
        wanted[0] = 0;
    }
    ++steps;
    if (!running) {
        before = here;
        MR::copyString(here.stage, controller()->mCurrSceneControlInfo.mStage, sizeof here.stage);
        here.scenario = controller()->mCurrSceneControlInfo.mScenarioNo;
        ++scenes;
        steps = 0;
    }
    if (!running) gxb_stage_list_scene(controller()->mCurrSceneControlInfo.mStage, controller()->mCurrSceneControlInfo.mScenarioNo);
    running = true;
    if (!MR::isStageFileSelect()) return gxb_stage_list_step(0);
    if (!select) select = find_select();
    if (!select) return;
    // "Press A and B" itself is never put away: the game goes on to the files before the title's last step
    const bool title = select->mTitle && select->mTitle->isActive() && !MR::isDead(select->mTitle->mPressStartLayout);
    if (title) gxb_autopad_place("title");
    gxb_stage_list_step(title ? 1 : 2);
    if (select->isNerve(GET_NERVE(FileSelector, FileSelectorNrvTitleEnd))) gxb_autopad_place("title-end");
    if (select->isNerve(GET_NERVE(FileSelector, FileSelectorNrvFileSelect))) gxb_autopad_place("file-select");
}

void gxb_autopad_miss() {
    if (runs()) MR::forceKillPlayerByAbyss();
}

int gxb_autopad_stage(const char* name, int scenario) {
    if (!runs() || !MR::isEqualSceneName("Game") || wanted[0]) return 0;
    if (GameSequenceFunction::isActiveSaveDataHandleSequence()) return 0;
    for (ScenarioDataIter iter = MR::makeBeginScenarioDataIter(); !iter.isEnd(); iter.goNext()) {
        const GalaxyStatusAccessor galaxy = iter.makeAccessor();
        if (!MR::isEqualString(galaxy.getName(), name)) continue;
        // The observatory has scenarios without a star, and some stages have none at all and are there all the same.
        if (scenario > 1 && scenario > galaxy.getScenarioNum()) return -1;
        MR::copyString(wanted, name, sizeof wanted);
        MR::requestChangeStageInGameWithSyncGameData(name, scenario);
        return 1;
    }
    return -1;
}

}  // extern "C"
#endif

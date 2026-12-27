// SPDX-License-Identifier: GPL-3.0-only
//
// The list of stages: what it has to know of the game, and to ask of it. Built with the game's headers. Only in developer builds.
#include "port/stage_list.h"

#if GXB_DEVELOPER
#include "Game/System/GalaxyStatusAccessor.hpp"
#include "Game/System/GameDataFunction.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/GameSequenceFunction.hpp"
#include "Game/System/ScenarioDataParser.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/SequenceUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include <cstring>

extern "C" bool gxb_save_busy(void);  // src/sdk/nand/nand.cpp

namespace {

// The part of a text that the port's own letters can show, on one line. The game's tags (colors, pictures) end it.
void plain(char* to, unsigned size, const wchar_t* from) {
    unsigned n = 0;
    for (; from && *from && *from != 0x1A && n + 1 < size; ++from) {
        const unsigned letter = static_cast<unsigned>(*from) & 0xFFFFu;
        to[n++] = letter == '\n' ? ' ' : letter >= ' ' && letter <= '~' ? static_cast<char>(letter) : '?';
    }
    to[n] = 0;
}

}  // namespace

extern "C" {

int gxb_stage_list_rows(gxb::StageRow* rows, int most) {
    int count = 0;
    for (ScenarioDataIter iter = MR::makeBeginScenarioDataIter(); !iter.isEnd() && count < most; iter.goNext()) {
        const GalaxyStatusAccessor galaxy = iter.makeAccessor();
        const char* const name = galaxy.getName();
        if (MR::isEqualString(name, "FileSelect")) continue;  // the title itself
        const int scenarios = static_cast<int>(galaxy.getScenarioNum());
        // By name: the disc has them in no order that helps to find one
        int at = count++;
        for (; at && strcmp(rows[at - 1].name, name) > 0; --at) rows[at] = rows[at - 1];
        rows[at] = {name, scenarios > 0 ? scenarios : 1};
    }
    return count;
}

void gxb_stage_list_names(const char* stage, int scenario, char* galaxy, char* name, unsigned size) {
    plain(galaxy, size, MR::getGalaxyNameOnCurrentLanguage(stage));
    plain(name, size, MR::getScenarioNameOnCurrentLanguage(stage, scenario));
}

int gxb_stage_list_can_leave() {
    return gxb_autopad_runs() && !gxb_save_busy() && !GameSequenceFunction::isActiveSaveDataHandleSequence();
}

int gxb_stage_list_start(const char* stage, int scenario) {
    // A star of the visit before would be celebrated in the observatory
    GameSequenceFunction::resetStageResultSequenceParam();
    return gxb_autopad_stage(stage, scenario);
}

// The save's name says whose it is
void gxb_stage_list_player(int luigi) {
    char* const name = strstr(GameDataFunction::getCurrentGameDataHolder()->mName, luigi ? "mario" : "luigi");
    if (name) memcpy(name, luigi ? "luigi" : "mario", 5);
}

void gxb_stage_list_title() {
    GameSequenceFunction::resetStageResultSequenceParam();
    MR::requestChangeSceneTitle();
}

}  // extern "C"
#endif

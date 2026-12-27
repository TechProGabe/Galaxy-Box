// SPDX-License-Identifier: GPL-3.0-or-later
// Compiled twice, after the game's files of one side.
#include "touch.h"

namespace SIDE {

void sensors(SensorGroup* a, SensorGroup* b) {
    SensorHitChecker* const checker = static_cast<SensorHitChecker*>(__builtin_calloc(1, sizeof(SensorHitChecker)));
    if (b) checker->doObjColGroup(a, b);
    else checker->doObjColInSameGroup(a);
    __builtin_free(checker);
}

int parts(CollisionZone** zones, int count, const Ask& ask, HitInfo* hits) {
    CollisionCategorizedKeeper* const keeper = static_cast<CollisionCategorizedKeeper*>(__builtin_calloc(1, sizeof(CollisionCategorizedKeeper)));
    keeper->mHitInfoArray = hits;
    for (int i = 0; i < count; ++i) keeper->mZones.push_back(zones[i]);
    int found = 0;
    switch (ask.what) {
    case 0: found = keeper->checkStrikeBall(ask.at, ask.radius, true, ask.filter, nullptr); break;
    case 1: found = keeper->checkStrikeBallWithThickness(ask.at, ask.radius, 1, ask.filter, nullptr); break;
    case 2: found = keeper->checkStrikeLine(ask.at, ask.way, ask.most, ask.filter, nullptr); break;
    }
    found = found * 100 + keeper->_10;
    __builtin_free(keeper);
    return found;
}

}  // namespace SIDE

// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef GXB_TESTS_TOUCH_H
#define GXB_TESTS_TOUCH_H
#include "Game/LiveActor/HitSensor.hpp"
#include "Game/LiveActor/SensorHitChecker.hpp"
#include "Game/Map/CollisionCategorizedKeeper.hpp"
#include "Game/Map/CollisionParts.hpp"
#include "Game/Util/CollisionPartsFilter.hpp"

struct Ask {
    int what, most;
    TVec3f at, way;
    float radius;
    const CollisionPartsFilterBase* filter;
};

namespace side_old {
void sensors(SensorGroup* a, SensorGroup* b);  // b == nullptr: a against itself
int parts(CollisionZone** zones, int count, const Ask& ask, HitInfo* hits);
}
namespace side_new {
void sensors(SensorGroup* a, SensorGroup* b);
int parts(CollisionZone** zones, int count, const Ask& ask, HitInfo* hits);
}
#endif

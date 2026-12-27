// SPDX-License-Identifier: GPL-3.0-or-later
// Made-up sensors and collision parts, given to Petari's own loops and to ours. Every sensor must hear of the same others in the same order, and
// the same parts must be asked for hits, also when a list is full, when two only just touch, and when a number is no number.
#include "touch.h"
#include "Game/Map/CollisionDirector.hpp"
#include "Game/Util/ActorSensorUtil.hpp"

extern "C" int printf(const char*, ...);
extern "C" [[noreturn]] void _Exit(int);

namespace {

unsigned state = 1;
unsigned some(unsigned below) {
    state = state * 1664525u + 1013904223u;
    return (state >> 8) % below;
}
float number(int size) { return static_cast<float>(static_cast<int>(some(size * 8)) - size * 4) * 0.25f; }

constexpr int kMost = 1024;
alignas(16) char hosts[64][sizeof(void*)];  // LiveActors that nobody looks into but isClipped below: the first byte
int checks;
[[noreturn]] void fail(const char* what, int round) {
    printf("tests/touch: %s differs in round %d\n", what, round);
    _Exit(1);
}

struct Set {
    HitSensor* sensors[2];
    HitSensor** heard;
    SensorGroup* groups[2];
    int counts[2];
};

Set make(const int counts[2], int size) {
    Set set;
    set.heard = new HitSensor*[(counts[0] + counts[1]) * 16];
    for (int g = 0, all = 0; g < 2; ++g) {
        set.counts[g] = counts[g];
        set.sensors[g] = static_cast<HitSensor*>(__builtin_calloc(counts[g] + 1, sizeof(HitSensor)));
        set.groups[g] = static_cast<SensorGroup*>(__builtin_calloc(1, sizeof(SensorGroup)));
        set.groups[g]->mSensors = new HitSensor*[counts[g] + 1];
        set.groups[g]->mSensorCount = counts[g];
        for (int i = 0; i < counts[g]; ++i, ++all) {
            HitSensor& s = set.sensors[g][i];
            s.mType = some(9) ? 1 + some(100) : ATYPE_EYE;
            s.mPosition.x = number(size), s.mPosition.y = number(size), s.mPosition.z = some(3) ? 0 : number(size);
            s.mRadius = static_cast<float>(some(12));
            if (!some(60)) s.mPosition.y = __builtin_nanf("");
            if (!some(60)) s.mPosition.x = __builtin_inff();
            if (!some(60)) s.mRadius = -s.mRadius;
            s.mGroupSize = some(17);
            s.mSensors = set.heard + all * 16;
            s.mValidByHost = some(12), s.mValidBySystem = some(12);
            s.mHost = reinterpret_cast<LiveActor*>(hosts[some(64)]);
            set.groups[g]->mSensors[i] = &s;
        }
    }
    return set;
}

void sensors(int round) {
    static const int kCounts[] = {0, 1, 2, 3, 4, 5, 63, 64, 65, 100, 128, 129, 200, 333};
    const int counts[2] = {kCounts[some(14)], kCounts[some(14)]};
    const int size = 4 << some(7);
    for (auto& host : hosts) host[0] = !some(8);
    const unsigned from = state;
    const Set a = make(counts, size);
    state = from;
    const Set b = make(counts, size);
    const bool inside = some(2);
    side_old::sensors(a.groups[0], inside ? nullptr : a.groups[1]);
    side_new::sensors(b.groups[0], inside ? nullptr : b.groups[1]);
    for (int g = 0; g < 2; ++g) {
        for (int i = 0; i < counts[g]; ++i) {
            const HitSensor &s = a.sensors[g][i], &t = b.sensors[g][i];
            if (s.mSensorCount != t.mSensorCount) fail("how many a sensor hears of", round);
            for (int n = 0; n < s.mSensorCount; ++n, ++checks) {
                const int k = s.mSensors[n] >= a.sensors[1] && s.mSensors[n] < a.sensors[1] + counts[1];
                if (s.mSensors[n] - a.sensors[k] != t.mSensors[n] - b.sensors[k]) fail("whom a sensor hears of", round);
            }
        }
    }
    const Set* const both[2] = {&a, &b};
    for (const Set* set : both) {
        for (int g = 0; g < 2; ++g) delete[] set->groups[g]->mSensors, __builtin_free(set->groups[g]), __builtin_free(set->sensors[g]);
        delete[] set->heard;
    }
}

// What the parts were asked: which one, where the hits go and how many there may be
struct Asked {
    const CollisionParts* part;
    const HitInfo* to;
    unsigned room;
} asked[2][4096];
int asked_count, side;

struct Some : CollisionPartsFilterBase {
    bool isInvalidParts(const CollisionParts* p) const override { return p->_CD; }
};

constexpr int kZones = 4, kParts = 300;
CollisionZone* zones[kZones];
CollisionParts* parts;
HitInfo* hits;

void collision(int round) {
    static Some filter;
    if (!parts) {
        parts = static_cast<CollisionParts*>(__builtin_calloc(kParts, sizeof(CollisionParts)));
        hits = static_cast<HitInfo*>(__builtin_calloc(33, sizeof(HitInfo)));
        for (auto& zone : zones) zone = static_cast<CollisionZone*>(__builtin_calloc(1, sizeof(CollisionZone)));
    }
    const int size = 16 << some(5);
    for (auto& zone : zones) {
        zone->mParts.mCount = 0;
        zone->mCenter.x = number(size), zone->mCenter.y = number(size), zone->mCenter.z = number(size);
        zone->mRadius = static_cast<float>(some(size));
        for (int n = 0; n < 3; ++n) {
            (&zone->mMin.x)[n] = number(size) - static_cast<float>(size);
            (&zone->mMax.x)[n] = number(size) + static_cast<float>(size);
        }
    }
    for (int i = 0; i < kParts; ++i) {
        CollisionParts& p = parts[i];
        for (int n = 0; n < 3; ++n) p.mBaseMatrix.mMtx[n][3] = number(size);
        if (!some(60)) p.mBaseMatrix.mMtx[some(3)][3] = __builtin_nanf("");
        p._CC = some(12), p._CD = !some(4), p._D8 = static_cast<float>(some(size));
        zones[some(kZones)]->mParts.push_back(&p);
    }
    Ask ask;
    ask.what = some(3), ask.most = some(3) ? 0 : 1 + some(32), ask.radius = static_cast<float>(some(20)), ask.filter = some(3) ? &filter : nullptr;
    ask.at.x = number(size), ask.at.y = number(size), ask.at.z = number(size);
    ask.way.x = number(size), ask.way.y = number(size), ask.way.z = some(4) ? number(size) : 0;
    int found[2], counts[2];
    for (side = 0; side < 2; ++side) {
        asked_count = 0;
        found[side] = side ? side_new::parts(zones, kZones, ask, hits) : side_old::parts(zones, kZones, ask, hits);
        counts[side] = asked_count;
    }
    if (found[0] != found[1] || counts[0] != counts[1]) fail("how many hits there are", round);
    for (int i = 0; i < counts[0]; ++i, ++checks) {
        if (asked[0][i].part != asked[1][i].part || asked[0][i].to != asked[1][i].to || asked[0][i].room != asked[1][i].room) fail("which parts are asked", round);
    }
}

unsigned hit(const CollisionParts* part, const HitInfo* to, unsigned room) {
    asked[side][asked_count++] = {part, to, room};
    const unsigned n = (part - parts) % 3 ? 0 : 1 + (part - parts) % 2;
    return n < room ? n : room;
}

}  // namespace

u32 CollisionParts::checkStrikeBall(HitInfo* to, u32 room, const TVec3f&, f32, bool, const TriangleFilterBase*) { return hit(this, to, room); }
u32 CollisionParts::checkStrikeBallWithThickness(HitInfo* to, u32 room, const TVec3f&, f32, f32, const TriangleFilterBase*) { return hit(this, to, room); }
u32 CollisionParts::checkStrikeLine(HitInfo* to, u32 room, const TVec3f&, const TVec3f&, const TriangleFilterBase*) { return hit(this, to, room); }
TVec3f CollisionParts::getTrans() { return TVec3f(mBaseMatrix.mMtx[0][3], mBaseMatrix.mMtx[1][3], mBaseMatrix.mMtx[2][3]); }

namespace MR {
bool isClipped(const LiveActor* actor) { return *reinterpret_cast<const char*>(actor); }
CollisionDirector* getCollisionDirector() { return nullptr; }
}  // namespace MR

int main() {
    for (int i = 0; i < 6000; ++i) sensors(i), collision(i);
    if (checks < 100000) fail("the count, which is too low,", checks);
    printf("tests/touch: %d touches and questions, the same in both\n", checks);
}

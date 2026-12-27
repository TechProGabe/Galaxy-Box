// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which sensors touch which: SensorHitChecker's loops, that ask it of every pair in every step. Hundreds of sensors are tens of thousands of
// pairs, and nearly all are far apart. Here one side is laid out in fours, 64 sensors at a time, so a pair costs neither a jump nor a look at the
// sensor's and the actor's own memory. The sums and their order are the game's, and so is the order in which a sensor hears of the others, which
// decides who still fits in its list. Nothing that this reads changes meanwhile: a hit is only written down.
#ifndef GXB_HOST
#include <Game/LiveActor/HitSensor.hpp>
#include <Game/LiveActor/SensorHitChecker.hpp>
#include <Game/Util/ActorSensorUtil.hpp>
#include <Game/Util/LiveActorUtil.hpp>

#include "gxb/sensor_hits.h"

namespace {

typedef float Four __attribute__((vector_size(16)));
constexpr int kMost = 64;

struct Side {
    Four x[kMost / 4], y[kMost / 4], z[kMost / 4], radius[kMost / 4];
    HitSensor* sensors[kMost];
    int places[kMost], count;
};

bool asks(const HitSensor* s) { return s->mValidByHost && s->mValidBySystem && !MR::isClipped(s->mHost); }

inline Four four(float f) { return Four{f, f, f, f}; }

// A bit for each of the four that is not a >= b, as the game asks. In words of the processor's own, because without SSE2 the compiler takes a
// comparison of fours apart into four, also when it is asked for by _mm_cmpnge_ps
inline unsigned below(Four a, Four b) {
#ifdef __SSE__
    unsigned all;
    __asm__("cmpnleps %2, %1\n\tmovmskps %1, %0" : "=r"(all), "+x"(b) : "x"(a));  // not b <= a
    return all;
#else
    return !(a[0] >= b[0]) | !(a[1] >= b[1]) << 1 | !(a[2] >= b[2]) << 2 | !(a[3] >= b[3]) << 3;
#endif
}

void fill(Side& side, HitSensor* const* sensors, int from, int to) {
    int n = 0;
    for (int i = from; i < to; ++i) {
        HitSensor* const s = sensors[i];
        if (!asks(s)) continue;
        if (!(n & 3)) side.x[n >> 2] = side.y[n >> 2] = side.z[n >> 2] = side.radius[n >> 2] = four(0);  // the last may stay without a sensor
        reinterpret_cast<float*>(side.x)[n] = s->mPosition.x;
        reinterpret_cast<float*>(side.y)[n] = s->mPosition.y;
        reinterpret_cast<float*>(side.z)[n] = s->mPosition.z;
        reinterpret_cast<float*>(side.radius)[n] = s->getRadius();
        side.sensors[n] = s, side.places[n++] = i;
    }
    side.count = n;
}

// The sensor against those from number `first` on
void check(HitSensor* a, const Side& side, int first) {
    const Four x = four(a->mPosition.x), y = four(a->mPosition.y), z = four(a->mPosition.z), radius = four(a->getRadius());
    unsigned wanted = 15u << (first & 3) & 15;
    for (int i = first >> 2; i * 4 < side.count; ++i, wanted = 15) {
        const Four dx = x - side.x[i], dy = y - side.y[i], dz = z - side.z[i], both = radius + side.radius[i];
        unsigned hits = below(dx * dx + dy * dy + dz * dz, both * both) & wanted;
        while (hits) {
            const int n = i * 4 + __builtin_ctz(hits);
            hits &= hits - 1;
            if (n >= side.count) break;
            HitSensor* const b = side.sensors[n];
            if (a->mHost == b->mHost) continue;
            if (!b->isType(ATYPE_EYE)) a->addHitSensor(b);
            if (!a->isType(ATYPE_EYE)) b->addHitSensor(a);
        }
    }
}

}  // namespace

void gxb_sensor_hits(const SensorGroup* a, const SensorGroup* b) {
    Side side;
    for (int from = 0; from < b->mSensorCount; from += kMost) {
        fill(side, b->mSensors, from, __builtin_elementwise_min(from + kMost, static_cast<int>(b->mSensorCount)));
        if (!side.count) continue;
        for (int i = 0; i < a->mSensorCount; ++i) {
            if (asks(a->mSensors[i])) check(a->mSensors[i], side, 0);
        }
    }
}

void gxb_sensor_hits_inside(const SensorGroup* group) {
    Side side;
    for (int from = 0; from < group->mSensorCount; from += kMost) {
        const int to = __builtin_elementwise_min(from + kMost, static_cast<int>(group->mSensorCount));
        fill(side, group->mSensors, from, to);
        // Each pair once, the lower number first. So whoever is in the middle hears of the lower ones before the higher ones
        for (int i = 0, first = 0; i < to && first < side.count; ++i) {
            while (first < side.count && side.places[first] <= i) ++first;
            if (first < side.count && asks(group->mSensors[i])) check(group->mSensors[i], side, first);
        }
    }
}
#endif

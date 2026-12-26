// SPDX-License-Identifier: GPL-3.0-or-later
// Compiled twice, after the game's files of one side.
#include <new>
#include <cstring>

#include "Game/NameObj/NameObj.hpp"
#include "Game/System/WPad.hpp"
#include "ask.h"

extern KPADStatus given[16];  // both sides read the same pad: side_new.cpp
extern int given_count;

namespace SIDE {
namespace {

Answer effect(const char* name) {
    using MR::StageEffect;
    return {StageEffect::getStartSe(name), StageEffect::getMovingSe(name), StageEffect::getStopSe(name), static_cast<int>(StageEffect::getStopSeSteps(name)),
            StageEffect::isRiddleSeTypeStop(name), StageEffect::isExistStageEffectSeData(name), StageEffect::isExistStageEffectData(name)};
}

// The container and its managers without their constructors, which need the rest of the game
constexpr int kManagers = ARRAY_SIZE(::cCreateTable);
AreaObjContainer* container;
AreaObjMgr* managers;

int manager(const char* name, int count) {
    if (!container) {
        container = static_cast<AreaObjContainer*>(__builtin_calloc(1, sizeof(AreaObjContainer)));
        managers = static_cast<AreaObjMgr*>(__builtin_calloc(kManagers + 1, sizeof(AreaObjMgr)));
        for (int i = 0; i < kManagers; ++i) managers[i].mName = ::cCreateTable[i].mName;
        for (int i = 0; i <= kManagers; ++i) container->mManagerArray[i] = managers + i;
    }
    container->mNumManagers = count;
    return static_cast<int>(container->getManager(name) - managers);
}
const char* manager_name(int number) {
    return number < kManagers ? ::cCreateTable[number].mName : nullptr;
}

template <typename Entry, u32 kCount>
const char* name_in(const Entry (&table)[kCount], int number) {
    return number < static_cast<int>(kCount) ? table[number].mObjectName : nullptr;
}
const char* effect_name(int table, int number) {
    return table == 0 ? name_in(::sStageEffectCameraDataTable, number) : table == 1 ? name_in(::sStageEffectPadDataTable, number)
                                                                                  : name_in(::sStageEffectSeDataTable, number);
}

WPad* pad;
WPadAcceleration* device[2];
int which;

void forget() {
    if (!pad) pad = static_cast<WPad*>(__builtin_calloc(1, sizeof(WPad)));
    for (int i = 0; i < 2; ++i) {
        __builtin_free(device[i]);
        device[i] = new (__builtin_calloc(1, sizeof(WPadAcceleration))) WPadAcceleration(pad, i);
    }
}
void feed(const float (*samples)[3], int count, bool nunchuk) {
    __builtin_memset(static_cast<void*>(given), 0, sizeof given);
    given_count = count, which = nunchuk;
    for (int i = 0; i < count; ++i) {
        Vec& to = nunchuk ? given[i].ex_status.fs.acc : given[i].acc;
        to.x = samples[i][0], to.y = samples[i][1], to.z = samples[i][2];
    }
    device[nunchuk]->update();
}
void read(float* out, int past) {
    TVec3f now, before;
    out[6] = device[which]->getAcceleration(&now), out[7] = device[which]->getPastAcceleration(&before, past), out[8] = device[which]->isStationary();
    out[0] = now.x, out[1] = now.y, out[2] = now.z, out[3] = before.x, out[4] = before.y, out[5] = before.z;
}
bool balanced() {
    return device[which]->isBalanced();
}

AudSoundNameConverter* converter;

void sounds(const char* const* names, const unsigned* hashes, int count, const unsigned* kinds) {
    converter = static_cast<AudSoundNameConverter*>(__builtin_calloc(1, sizeof(AudSoundNameConverter)));
    converter->mNumItems = converter->mNumNameDatas = count;
    converter->mSoundNameData = static_cast<AudSoundNameData*>(__builtin_calloc(count + 1, sizeof(AudSoundNameData)));
    converter->mGroupItemOffsets = static_cast<u32*>(__builtin_calloc(17, sizeof(u32)));
    for (int i = 0; i < 17; ++i) converter->mGroupItemOffsets[i] = kinds[i];
    for (int i = 0; i < count; ++i) {
        AudSoundNameData& data = converter->mSoundNameData[i];
        data.mName = names[i], data.mHash = hashes[i], data.mID = JAISoundID(i + 1);
    }
#ifdef SIDE_NEW
    converter->makeChains();
#endif
}
unsigned sound(const char* name, unsigned hash) {
    return converter->getSoundID(name, hash);
}

}  // namespace
}  // namespace SIDE

const Side SIDE_NAME = {SIDE::effect, SIDE::manager, SIDE::manager_name, SIDE::effect_name, SIDE::feed, SIDE::forget, SIDE::read, SIDE::balanced, SIDE::sounds, SIDE::sound};

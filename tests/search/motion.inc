// SPDX-License-Identifier: GPL-3.0-or-later
// Compiled twice, after the game's files of one side.
#include <new>

#include "Game/Player/MarioAnimatorData.hpp"
#include "Game/System/ResourceHolder.hpp"
#include "motion.h"

namespace SIDE {
namespace {

template <typename T>
T* blank() {
    return static_cast<T*>(__builtin_calloc(1, sizeof(T)));  // without constructors, which need the rest of the game
}

// "Aa" and "BB" have one hash, "Same" is there twice, and one animation has the name of a file
XanimeGroupInfo made_up_groups[8];
XanimeBckTable1 made_up_files[] = {{{"Aa"}, "FileA", 0, 0}, {{"BB"}, "FileB", 0, 0}, {{"Same"}, "FileA", 0, 0}, {{"FileB"}, "FileC", 0, 0}, {{"Gone"}, "NoFile", 0, 0}, {{""}, "", 0, 0}};
const char* const made_up_names[] = {"Aa", "BB", "Same", "Other", "Same", "FileB", "Gone", ""};

struct Side {
    XanimeResourceTable* table;
    ResTable* files;
};
Side sides[Motion::TABLES];
MarioModule* module;
XanimePlayer *player, *upper;

void make() {
    if (module) return;
    for (int i = 0; i < 8; ++i) made_up_groups[i].mParent.mAnimationName = made_up_names[i];
    for (int t = 0; t < Motion::TABLES; ++t) {
        ResourceHolder* const holder = blank<ResourceHolder>();
        ResTable* const files = holder->mMotionResTable = new ResTable;
        files->newFileInfoTable(1000);
        const auto file = [files](const char* name) {
            if (!*name || !__builtin_strcmp(name, "NoFile") || files->isExistRes(name)) return;
            s16* const data = static_cast<s16*>(__builtin_calloc(8, sizeof(s16)));
            data[3] = static_cast<s16>(files->mCount + 1);
            files->add(name, data, false);
        };
        if (t == Motion::MARIO || t == Motion::LUIGI) {
            for (const XanimeBckTable1* f = singleAnimeTable; f->mParent.mAnimationName[0]; ++f) file(f->mFileName);
            for (const XanimeSwapTable* f = luigiAnimeSwapTable; f->mOriginal[0]; ++f) file(f->mSwapped);
        } else {
            for (const XanimeBckTable1& f : made_up_files) file(f.mFileName);
        }
        sides[t].files = files;
        if (t == Motion::NO_TABLE) {
            sides[t].table = new XanimeResourceTable(holder);
        } else if (t == Motion::MADE_UP) {
            sides[t].table = new XanimeResourceTable(holder, made_up_groups, nullptr, nullptr, &made_up_files->mParent, nullptr, nullptr, nullptr, nullptr);
        } else {  // both of them have the same groups, and the second to be made fills them again
            sides[t].table = new XanimeResourceTable(holder, marioAnimeTable, marioAnimeAuxTable, marioAnimeOfsTable, &singleAnimeTable->mParent, doubleAnimeTable, tripleAnimeTable,
                                                     quadAnimeTable, t == Motion::LUIGI ? luigiAnimeSwapTable : nullptr);
        }
    }
    player = blank<XanimePlayer>(), upper = blank<XanimePlayer>();
    MarioAnimator* const animator = blank<MarioAnimator>();
    animator->mXanimePlayer = player, animator->mXanimePlayerUpper = upper;
    MarioActor* const actor = blank<MarioActor>();
    actor->mMarioAnim = animator;
    module = blank<MarioModule>();
    module->mActor = actor;
}

int groups(int table) {
    make();
    return static_cast<int>(sides[table].table->mAmountOfGroupInfos);
}
const char* name(int table, int number) {
    const int count = groups(table);
    if (number < count) return sides[table].table->mGroupInfos[number].mParent.mAnimationName;
    const ResTable* const files = sides[table].files;
    return number - count < static_cast<int>(files->mCount) ? files->getResName(static_cast<u32>(number - count)) : nullptr;
}
void set(XanimePlayer* p, int table, int current, int file) {
    p->mResourceTable = sides[table].table;
    p->mSimpleGroup = nullptr;
    if (current == -3) p->duplicateSimpleGroup();
    XanimeGroupInfo* const simple = p->getSimpleGroup();
    simple->_20[0] = file < 0 ? nullptr : sides[table].files->getRes(static_cast<u32>(file));
    p->mCurrentAnimation = current == -1 ? nullptr : current < 0 ? simple : sides[table].table->mGroupInfos + current;
}
void set(int table, int current, int file, bool has_upper, int its) {
    make();
    set(upper, table, its, -1);
    set(player, table, current, file);
    module->mActor->mMarioAnim->_6C = has_upper;
}
bool mario(const char* name) {
    return module->isAnimationRun(name);
}
bool is_run(const char* name) {
    return player->isRun(name);
}

struct Literal {
    const char* name;
    bool (*runs)();
    unsigned hash;
};
#ifdef SIDE_NEW
#define LITERAL(text) {text, [] { return module->isAnimationRun(text); }, gxb::names::game_hash(text)},
#else
#define LITERAL(text) {text, [] { return module->isAnimationRun(text); }, 0},
#endif
const Literal literals[] = {
#include "literals.inc"
};
const char* literal(int number, bool* runs, unsigned* hash) {
    if (number >= static_cast<int>(sizeof literals / sizeof *literals)) return nullptr;
    *runs = literals[number].runs(), *hash = literals[number].hash ? literals[number].hash : MR::getHashCode(literals[number].name);
    return literals[number].name;
}
unsigned hash(const char* name) {
    return MR::getHashCode(name);
}

}  // namespace
}  // namespace SIDE

const Motion MOTION_NAME = {SIDE::name, SIDE::groups, SIDE::set, SIDE::mario, SIDE::is_run, SIDE::hash, SIDE::literal};

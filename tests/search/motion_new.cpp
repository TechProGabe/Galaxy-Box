// SPDX-License-Identifier: GPL-3.0-or-later
#include "new_HashUtil.cpp"
#include "new_ResourceInfo.cpp"
#include "new_XanimeResource.cpp"
#include "new_XanimePlayer.cpp"
#include "new_MarioModule.cpp"
#define SIDE motion_new
#define MOTION_NAME new_motion
#include "motion.inc"

namespace MR {
void extractString(char*, const char*, u32, u32) { __builtin_trap(); }  // for tables in folders, which nothing in the game makes
int strcasecmp(const char* a, const char* b) { return __builtin_strcasecmp(a, b); }
// The smallest first. Which of two equal hashes comes first is up to it, and both sides get the same
void sortSmall(s32 count, u32* keys, s32* from) {
    for (s32 i = 0; i < count; ++i) from[i] = i;
    for (s32 i = 0; i < count; ++i) {
        s32 least = i;
        for (s32 j = i + 1; j < count; ++j) {
            if (keys[j] < keys[least]) least = j;
        }
        const u32 key = keys[i];
        const s32 place = from[i];
        keys[i] = keys[least], from[i] = from[least], keys[least] = key, from[least] = place;
    }
}
}  // namespace MR

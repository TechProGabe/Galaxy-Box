// SPDX-License-Identifier: GPL-3.0-or-later
//
// A particle file as the PC tool packs it (docs/prep-tool.md, "Effects"). It stays in memory for good, so its effects lie in it as
// Yaz0 files of about 8 KB, "groups" of whole effects. pool.cpp unpacks those that have an emitter. Textures aren't packed.
//
//   Header | u16 number of each effect, 0 up to 4 bytes | Group for each, and one more for the end | the groups, each on 4 bytes |
//   TEX1 blocks | texture records
#pragma once
#include <revolution/os.h>

namespace gxb::effects {

struct Header {
    char magic[4];
    u32 version;
    u16 resources, textures;
    u32 texture_offset, groups;
};
struct Group {
    u32 offset;
    u16 first, zero;  // its first effect
};
static_assert(sizeof(Header) == 20 && sizeof(Group) == 8);
// The Wii's files are '2-10'. Another one, so that nobody takes one for the other.
constexpr u32 kVersion = '2-1G';

inline u32 groups_at(u32 resources) { return sizeof(Header) + ((resources * 2 + 3) & ~3u); }

// One group, unpacked. The PC tool makes none that is bigger.
constexpr u32 kRoom = 12 * 1024;
struct Room {
    OSMutex mutex;  // a scene is made on another thread while the one before still plays
    const void* group;
    u32 size;
    alignas(8) u8 bytes[kRoom];
    // The group from `from` to `end`, or false if it is damaged. Costs nothing if it was the last one too.
    bool take(const u8* from, const u8* end);
};
extern Room room;

}  // namespace gxb::effects

struct GxbEffects;
void gxb_effects_count(const GxbEffects* effects, unsigned* counts);

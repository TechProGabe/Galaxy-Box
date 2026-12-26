// SPDX-License-Identifier: GPL-3.0-or-later
//
// Finds a name in a table of the game that never changes, without comparing it with every entry (O14). The answers are those of the
// game's loops: the first entry that fits, and `count` if there is none. A null name stops the program here as it does there.
//
// The compiler works the index out, so it is constant, lives in .rdata beside its table, and no thread can see it half made: for `count`
// names one byte each and 64 or 256 more. The table has to be `constexpr` for that. Tests: tests/search/.
#pragma once

#include <stdint.h>

namespace gxb {

namespace names {
// A name's bytes, whatever the sign of char
constexpr uint32_t byte(const char* name, uint32_t at) {
    return static_cast<unsigned char>(name[at]);
}

constexpr uint32_t hash(const char* name) {
    uint32_t h = 0;
    for (; *name; ++name) h = h * 33 + byte(name, 0);
    return h ^ h >> 15;
}

// The first four bytes, and nothing after the end of a name that is shorter
constexpr uint32_t start(const char* name) {
    uint32_t h = 0;
    for (uint32_t at = 0; at < 4; ++at) {
        if (!name[at]) return 0;
        h = h << 8 | byte(name, at);
    }
    return (h * 0x9E3779B1u) >> 26;
}

// The game's own hash, MR::getHashCode(), of a name that is written where it is asked for: `f("walk")` has the number in it and hashes
// nothing. One level for each letter and no loop, because the compiler doesn't always work out a loop (O15).
template <uint32_t kAt = 0, uint32_t kSize>
[[gnu::always_inline]] constexpr uint32_t game_hash(const char (&name)[kSize], uint32_t h = 0) {
    if constexpr (kAt + 1 >= kSize) return h;
    else return name[kAt] ? game_hash<kAt + 1>(name, static_cast<uint32_t>(name[kAt]) + h * 31) : h;
}
// Any other name. A parameter of this type leaves a name that is written there to an overload for arrays
struct Pointer {
    const char* name;
    constexpr Pointer(const char* n) : name(n) {}
};
}  // namespace names

// The same name, to the last byte: strcmp() == 0
template <uint32_t kCount>
struct NameIndex {
    static_assert(kCount < 256, "a number has one byte");
    static constexpr uint32_t kBuckets = 256;
    uint8_t first[kBuckets] = {}, next[kCount] = {};  // number + 1

    template <typename Entry>
    constexpr explicit NameIndex(const Entry (&table)[kCount]) {
        for (uint32_t i = kCount; i-- > 0;) {  // from the end, so that the first of two equal names is met first
            uint8_t& bucket = first[names::hash(table[i].mObjectName) % kBuckets];
            next[i] = bucket, bucket = static_cast<uint8_t>(i + 1);
        }
    }

    template <typename Entry>
    uint32_t find(const Entry (&table)[kCount], const char* name) const {
        for (uint32_t i = first[names::hash(name) % kBuckets]; i; i = next[i - 1]) {
            const char* a = table[i - 1].mObjectName;
            const char* b = name;
            while (*a && *a == *b) ++a, ++b;
            if (*a == *b) return i - 1;
        }
        return kCount;
    }
};

// The first entry whose name `name` begins with: "WaterArea" finds "Water". Every name in the table has at least four bytes
template <uint32_t kCount>
struct PrefixIndex {
    static_assert(kCount < 256, "a number has one byte");
    uint8_t first[64] = {}, next[kCount] = {};
    bool long_enough = true;

    template <typename Entry>
    constexpr explicit PrefixIndex(const Entry (&table)[kCount]) {
        for (uint32_t i = kCount; i-- > 0;) {
            const char* name = table[i].mName;
            long_enough = long_enough && name[0] && name[1] && name[2] && name[3];
            uint8_t& bucket = first[names::start(name)];
            next[i] = bucket, bucket = static_cast<uint8_t>(i + 1);
        }
    }

    // Only among the first `count` entries. `count` if none fits
    template <typename Entry>
    uint32_t find(const Entry (&table)[kCount], uint32_t count, const char* name) const {
        for (uint32_t i = first[names::start(name)]; i && i <= count; i = next[i - 1]) {
            const char* a = table[i - 1].mName;
            const char* b = name;
            while (*a && *a == *b) ++a, ++b;
            if (!*a) return i - 1;
        }
        return count;
    }
};

}  // namespace gxb

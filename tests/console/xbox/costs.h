// SPDX-License-Identifier: GPL-3.0-only
//
// What the program does with the processor: for each place in it the instructions, and what a model of the caches missed. A Pentium III as in
// the console: 16 KB each for instructions and data, 128 KB for both behind them, lines of 32 bytes, the longest unused line goes first.
// Not here: prefetching, how instructions pair, the write buffers, branches, and the graphics chip on the same memory. So the counts are
// exact for this model, and a time made from them is an estimate. tools/play.py --costs prints them (docs/performance.md, "What a step costs").
#pragma once

#include <stdint.h>
#include <string.h>

#include <map>
#include <vector>

struct Costs {
    template <uint32_t SETS, uint32_t WAYS> struct Level {
        uint32_t lines[SETS][WAYS] = {};  // the newest first
        bool miss(uint32_t line) {
            uint32_t* const w = lines[line % SETS];
            if (w[0] == line) return false;
            uint32_t i = 1;
            while (i < WAYS && w[i] != line) ++i;
            const bool missed = i == WAYS;
            memmove(w + 1, w, (missed ? WAYS - 1 : i) * sizeof *w);
            w[0] = line;
            return missed;
        }
    };
    struct At {
        uint32_t instructions, slow, near, far;  // slow: divisions and roots. near: found behind the first cache, far: in memory
    };
    static constexpr uint32_t kEvery = 251;  // instructions between two looks at who called whom
    Level<128, 4> code, data;
    Level<512, 8> second;
    std::vector<At> places;  // by address
    std::map<uint32_t, uint64_t> under;  // of each function, by its first address: looks at which it or something it called ran
    uint64_t looks = 0, all = 0;
    uint32_t now = 0;
    bool on = false;

    explicit Costs(uint32_t end) : places(end) {}

    void touched(uint32_t at, uint32_t bytes, bool is_code) {
        for (uint32_t line = at >> 5; line <= (at + bytes - 1) >> 5; ++line) {
            if (is_code ? !code.miss(line) : !data.miss(line)) continue;
            const bool far = second.miss(line);
            if (on && now < places.size()) ++(far ? places[now].far : places[now].near);
        }
    }
    // Returns whether it's time for a look
    bool begins(uint32_t ip, const uint8_t* bytes) {
        now = ip;
        touched(ip, 1, true);
        if (!on || ip >= places.size()) return false;
        At& at = places[ip];
        ++at.instructions;
        const int more = bytes[0] == 0xF3 || bytes[0] == 0xF2 || bytes[0] == 0x66;
        if (bytes[more] == 0x0F && (bytes[more + 1] == 0x5E || bytes[more + 1] == 0x51)) ++at.slow;            // div*, sqrt*
        else if ((bytes[0] == 0xF7 || bytes[0] == 0xF6) && (bytes[1] >> 4 & 3) == 3) ++at.slow;                // div, idiv
        else if ((bytes[0] == 0xD8 || bytes[0] == 0xDC) && (bytes[1] >> 4 & 3) == 3) ++at.slow;                // fdiv
        else if (bytes[0] == 0xD9 && bytes[1] == 0xFA) ++at.slow;                                             // fsqrt
        return ++all % kEvery == 0;
    }
};

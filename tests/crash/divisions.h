// SPDX-License-Identifier: GPL-3.0-or-later
//
// Made-up `div` and `idiv` instructions that the CPU refuses, every form there is, with what PowerPC would make of them (S09). For
// crash_test.cpp, which decodes them on this computer, and tests/console/test_divide.cpp, which lets the made-up console run them.
#pragma once

#include <stdint.h>

#include <random>
#include <vector>

namespace divisions {

struct Case {
    std::vector<uint8_t> code;
    uint32_t r[8];         // before: eax, ecx, edx, ebx, esp, ebp, esi, edi
    uint32_t after[8];
    uint32_t bytes;        // 1, 2, 4
    bool is_signed, memory;
    uint32_t at, value;    // where the divisor is, and what
};

// divw, or divwu, and what a compiler calculates for %: all in 32 bits, cut to the size at the end.
inline void on_the_wii(int64_t a, int64_t b, bool is_signed, uint32_t* quotient, uint32_t* rest) {
    int64_t q;
    if (!b) q = is_signed && a < 0 ? -1 : 0;
    else if (a == INT32_MIN && b == -1) q = -1;
    else q = a / b;
    *quotient = static_cast<uint32_t>(q);
    *rest = static_cast<uint32_t>(a) - static_cast<uint32_t>(q) * static_cast<uint32_t>(b);
}

// All forms: sizes, signs, segment prefixes, and each way to name a register or a place. A divisor in memory lies in the 128 bytes from
// esp on, `stack`. The other registers hold anything. Some places are named by eax or edx, which hold the number divided too: with
// `anywhere` these are where they are, without it they are left out.
inline std::vector<Case> all(uint32_t stack, uint32_t seed, bool anywhere) {
    std::mt19937 random(seed);
    std::vector<Case> out;
    const auto pick = [&](uint32_t n) { return static_cast<uint32_t>(random() % n); };
    const auto form = [&](uint32_t bytes, bool is_signed, uint32_t mode, uint32_t rm, int sib, uint32_t disp_kind) {
        const uint32_t bits = bytes * 8;
        const uint32_t mask = bytes == 4 ? ~0u : (1u << bits) - 1;
        for (int kind = 0; kind < 4; ++kind) {              // by 0: 0, above and below 0; the smallest by -1
            if (kind >= 2 && !is_signed) continue;
            for (int tries = 0; tries < 400; ++tries) {
                Case c = {};
                c.bytes = bytes, c.is_signed = is_signed, c.memory = mode != 3;
                for (uint32_t& r : c.r) r = random();
                c.r[4] = stack;
                uint32_t a = kind == 0 ? 0 : random() & mask;
                if (kind == 1 && is_signed) a &= mask >> 1;
                if (kind == 2) a |= 1u << (bits - 1);
                if (kind == 3) a = 1u << (bits - 1);
                const uint32_t by = kind == 3 ? mask : 0;
                const bool below = is_signed && a >> (bits - 1);
                if (kind == 1 && mode != 3 && mode != 2 && bytes == 4) {   // a place that eax has to name
                    if (tries % 2) a = stack + pick(100);
                    if (is_signed && a >> 31) continue;
                }
                if (bytes == 1) c.r[0] = (c.r[0] & 0xFFFF0000) | (below ? 0xFF00 : 0) | a;
                else c.r[0] = (c.r[0] & ~mask) | a, c.r[2] = (c.r[2] & ~mask) | (below ? mask : 0);

                static const uint8_t segments[] = {0x26, 0x2E, 0x36, 0x3E};
                const uint32_t prefix = pick(4);
                if (prefix == 0) c.code.push_back(segments[pick(4)]);
                if (bytes == 2) c.code.push_back(0x66);
                if (prefix == 1) c.code.push_back(segments[pick(4)]);
                c.code.push_back(bytes == 1 ? 0xF6 : 0xF7);
                c.code.push_back(static_cast<uint8_t>(mode << 6 | (is_signed ? 7 : 6) << 3 | rm));
                if (mode == 3) {
                    uint32_t& r = c.r[bytes == 1 ? rm & 3 : rm];
                    const uint32_t shift = bytes == 1 && rm & 4 ? 8 : 0;
                    const bool taken = bytes == 1 ? (rm & 3) == 0 : rm == 0 || rm == 2;     // part of the number divided
                    if (rm == 4 && bytes != 1) {
                        if (by) break;                                                       // esp is never -1 or 0 in a program
                        r = bytes == 2 ? r & 0xFFFF0000 : 0;
                    } else if (!taken) {
                        r = (r & ~(mask << shift)) | by << shift;
                    }
                    if ((r >> shift & mask) != by) continue;
                } else {
                    c.at = stack + pick(100), c.value = by;
                    uint32_t extra = 0;
                    const uint32_t scale = sib < 0 ? 0 : static_cast<uint32_t>(sib) >> 6;
                    const uint32_t index = sib < 0 ? 4 : static_cast<uint32_t>(sib) >> 3 & 7;
                    const uint32_t base = sib < 0 ? rm : static_cast<uint32_t>(sib) & 7;
                    const bool no_base = mode == 0 && base == 5;
                    const auto held = [](uint32_t r) { return r == 0 || r == 2 || r == 4; };
                    if (disp_kind == 1) extra = static_cast<uint32_t>(static_cast<int32_t>(pick(256)) - 128);
                    if (index != 4 && !held(index) && !(tries % 3 == 0)) c.r[index] = pick(16);
                    const auto sum = [&] { return (no_base ? 0 : c.r[base]) + (index == 4 ? 0 : c.r[index] << scale); };
                    if (disp_kind == 4) {
                        extra = c.at - sum();
                    } else if (!no_base && !held(base) && base != index) {
                        c.r[base] += c.at - extra - sum();
                    } else if (index != 4 && !held(index) && base != index) {
                        c.r[index] = (c.at - extra - (no_base ? 0 : c.r[base])) >> scale;
                    } else if (index != 4 && !held(index)) {
                        c.r[index] = (c.at - extra) / ((1u << scale) + 1);
                    }
                    if (!anywhere && sum() + extra - stack > 120) continue;
                    c.at = sum() + extra;
                    if (sib >= 0) c.code.push_back(static_cast<uint8_t>(sib));
                    for (uint32_t i = 0; i < disp_kind; ++i) c.code.push_back(static_cast<uint8_t>(extra >> i * 8));
                }
                for (int i = 0; i < 8; ++i) c.after[i] = c.r[i];
                uint32_t q, rest;
                const auto wide = [&](uint32_t v) { return is_signed && v >> (bits - 1) ? static_cast<int64_t>(v) - (int64_t{1} << bits) : static_cast<int64_t>(v); };
                on_the_wii(wide(a), wide(by), is_signed, &q, &rest);
                if (bytes == 1) c.after[0] = (c.r[0] & 0xFFFF0000) | (rest & 0xFF) << 8 | (q & 0xFF);
                else c.after[0] = (c.r[0] & ~mask) | (q & mask), c.after[2] = (c.r[2] & ~mask) | (rest & mask);
                out.push_back(c);
                break;
            }
        }
    };
    for (const uint32_t bytes : {1u, 2u, 4u}) {
        for (const bool is_signed : {false, true}) {
            for (uint32_t mode = 0; mode < 4; ++mode) {
                for (uint32_t rm = 0; rm < 8; ++rm) {
                    const uint32_t extra = mode == 1 ? 1 : mode == 2 || (mode == 0 && rm == 5) ? 4 : 0;
                    if (mode == 3 || rm != 4) {
                        form(bytes, is_signed, mode, rm, -1, mode == 3 ? 0 : extra);
                        continue;
                    }
                    for (int sib = 0; sib < 256; ++sib) form(bytes, is_signed, mode, rm, sib, mode == 0 && (sib & 7) == 5 ? 4 : extra);
                }
            }
        }
    }
    return out;
}

}  // namespace divisions

// SPDX-License-Identifier: GPL-3.0-or-later
//
// Test sounds made by code, as Xbox ADPCM: for the sound test on the console (audio_test.cpp) and for tests/audio/. Not in a
// normal build. docs/audio-format.md has the format. A block starts afresh, so any block can follow any other.
#pragma once

#include <stdint.h>

namespace gxb::tone {

inline constexpr uint16_t kSteps[89] = {
    7,    8,    9,    10,   11,   12,   13,   14,   16,   17,   19,   21,   23,    25,    28,    31,    34,    37,
    41,   45,   50,   55,   60,   66,   73,   80,   88,   97,   107,  118,  130,   143,   157,   173,   190,   209,
    230,  253,  279,  307,  337,  371,  408,  449,  494,  544,  598,  658,  724,   796,   876,   963,   1060,  1166,
    1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026,  4428,  4871,  5358,  5894,  6484,
    7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
inline constexpr int8_t kIndexMove[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

inline int clamp(int x, int low, int high) { return x < low ? low : x > high ? high : x; }

struct Decoder {
    int value, index;
    int next(int code) {
        const int step = kSteps[index];
        int delta = step >> 3;
        if (code & 1) delta += step >> 2;
        if (code & 2) delta += step >> 1;
        if (code & 4) delta += step;
        value = clamp(code & 8 ? value - delta : value + delta, -32768, 32767);
        index = clamp(index + kIndexMove[code & 7], 0, 88);
        return value;
    }
};

inline void decode_block(const uint8_t* in, int16_t* out) {
    Decoder d = {static_cast<int16_t>(in[0] | in[1] << 8), clamp(in[2], 0, 88)};
    out[0] = static_cast<int16_t>(d.value);
    for (int i = 1; i < 64; ++i) out[i] = static_cast<int16_t>(d.next(in[4 + (i - 1) / 2] >> ((i - 1) % 2 * 4) & 15));
}

// 64 samples to 36 bytes. Tries every step index to begin with and keeps the best, so it is slow and good: about 6,000 blocks
// a second on the console.
inline void encode_block(const int16_t* in, uint8_t* out) {
    uint64_t best = ~0ull;
    for (int first = 0; first < 89; ++first) {
        Decoder d = {in[0], first};
        uint8_t codes[32] = {};
        uint64_t error = 0;
        for (int i = 1; i < 64 && error < best; ++i) {
            const int step = kSteps[d.index];
            int off = in[i] - d.value, code = 0;
            if (off < 0) off = -off, code = 8;
            const int part = off * 4 / step;
            code |= part > 7 ? 7 : part;
            const int miss = in[i] - d.next(code);
            error += static_cast<int64_t>(miss) * miss;
            codes[(i - 1) / 2] |= static_cast<uint8_t>(code << ((i - 1) % 2 * 4));
        }
        if (error >= best) continue;
        best = error;
        out[0] = static_cast<uint8_t>(in[0]);
        out[1] = static_cast<uint8_t>(in[0] >> 8);
        out[2] = static_cast<uint8_t>(first);
        out[3] = 0;
        for (int i = 0; i < 32; ++i) out[4 + i] = codes[i];
    }
}

// `make(i)` gives sample i. blocks * 36 bytes, written once and in order, so `out` may be write-combined.
template <class Make>
void encode(uint8_t* out, uint32_t blocks, Make make) {
    for (uint32_t b = 0; b < blocks; ++b) {
        int16_t samples[64];
        uint8_t block[36];
        for (uint32_t i = 0; i < 64; ++i) samples[i] = static_cast<int16_t>(make(b * 64 + i));
        encode_block(samples, block);
        for (int i = 0; i < 36; ++i) out[b * 36 + static_cast<uint32_t>(i)] = block[i];
    }
}

}  // namespace gxb::tone

// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdk/ax/adpcm.h"

#include "hw/audio_tone.h"

namespace gxb {
namespace {

// For a step index and the three bits of a sample that aren't its sign: how far the value moves (from bit 8 on) and the next index.
struct Moves {
    unsigned at[89 * 8];
    constexpr Moves() : at() {
        for (int index = 0; index < 89; ++index) {
            for (int code = 0; code < 8; ++code) {
                int delta = tone::kSteps[index] >> 3;
                if (code & 1) delta += tone::kSteps[index] >> 2;
                if (code & 2) delta += tone::kSteps[index] >> 1;
                if (code & 4) delta += tone::kSteps[index];
                int next = index + tone::kIndexMove[code];
                next = next < 0 ? 0 : next > 88 ? 88 : next;
                at[index * 8 + code] = static_cast<unsigned>(delta) << 8 | static_cast<unsigned>(next);
            }
        }
    }
};
constexpr Moves kMoves;

inline int move(int value, int& index, unsigned code) {
    const unsigned entry = kMoves.at[static_cast<unsigned>(index) * 8 + (code & 7)];
    const int delta = static_cast<int>(entry >> 8);
    index = static_cast<int>(entry & 0xFF);
    value = code & 8 ? value - delta : value + delta;
    return tone::clamp(value, -32768, 32767);
}

}  // namespace

void adpcm_decode(const unsigned char* block, short* samples) {
    int value = static_cast<short>(block[0] | block[1] << 8), index = block[2] > 88 ? 88 : block[2];
    *samples++ = static_cast<short>(value);
    for (int i = 4; i < 35; ++i) {
        const unsigned two = block[i];
        *samples++ = static_cast<short>(value = move(value, index, two & 15));
        *samples++ = static_cast<short>(value = move(value, index, two >> 4));
    }
    *samples = static_cast<short>(move(value, index, block[35] & 15u));  // the last 4 bits belong to no sample
}

void adpcm_encode(const short* samples, unsigned char* block, int& index) {
    int value = samples[0];
    block[0] = static_cast<unsigned char>(value);
    block[1] = static_cast<unsigned char>(value >> 8);
    block[2] = static_cast<unsigned char>(index);
    block[3] = 0;
    for (int i = 1; i < 64; ++i) {
        const int step = tone::kSteps[index];
        int off = samples[i] - value;
        unsigned code = 0;
        if (off < 0) off = -off, code = 8;
        if (off >= step) off -= step, code |= 4;
        if (off >= step >> 1) off -= step >> 1, code |= 2;
        if (off >= step >> 2) code |= 1;
        value = move(value, index, code);
        unsigned char& two = block[4 + (i - 1) / 2];
        two = static_cast<unsigned char>(i & 1 ? code : two | code << 4);
    }
}

}  // namespace gxb

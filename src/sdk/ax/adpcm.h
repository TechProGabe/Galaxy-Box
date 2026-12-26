// SPDX-License-Identifier: GPL-3.0-or-later
//
// Xbox ADPCM both ways, for sound that the CPU makes while the game runs. The same format as in hw/audio_tone.h, which is made to be
// good and not to be fast. A block is 36 bytes and 64 samples.
#pragma once

namespace gxb {

void adpcm_decode(const unsigned char* block, short* samples);

// In one pass: the step index goes on from the block before, as the chip's own decoder would have it. 1 dB worse than the search
// through all 89 of them.
void adpcm_encode(const short* samples, unsigned char* block, int& index);

}  // namespace gxb

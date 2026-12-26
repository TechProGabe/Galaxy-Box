// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdk/ax/ring.h"

#include "gxb/clock.h"
#include "sdk/ax/adpcm.h"
#include "sdk/ax/aram.h"

namespace gxb {

unsigned Ring::at(int side, unsigned block) const {
    return address_ + (static_cast<unsigned>(side * blocks_) + block % static_cast<unsigned>(blocks_)) * GXB_ADPCM_BLOCK_BYTES;
}

bool Ring::start(const GxbSound* sounds) {
    const unsigned bytes = static_cast<unsigned>(blocks_) * GXB_ADPCM_BLOCK_BYTES;
    gxbAramClear(address_, bytes * static_cast<unsigned>(sides_));
    for (int i = 0; i < sides_; ++i) {
        const GxbWave wave = {at(i, 0), bytes, 0, 0, bytes};
        voices_[i] = gxb_audio_start_together(&wave, &sounds[i]);
        if (voices_[i] < 0) return stop(), false;
        index_[i] = 0;
    }
    played_ = cleared_ = 0;
    written_ = static_cast<unsigned>(lead_);
    looked_ = gxb_time_ns();
    return true;
}

void Ring::stop() {
    for (int& voice : voices_) {
        if (voice >= 0) gxb_audio_stop(voice);
        voice = -1;
    }
}

void Ring::set(const GxbSound* sounds) {
    for (int i = 0; i < sides_; ++i) gxb_audio_set(voices_[i], &sounds[i]);
}

void Ring::put(const short* const* sides) {
    for (int i = 0; i < sides_; ++i) {
        unsigned char block[GXB_ADPCM_BLOCK_BYTES];
        adpcm_encode(sides[i], block, index_[i]);
        gxbAramWrite(at(i, written_), block, sizeof block);
    }
    ++written_;
}

// The chip is somewhere, and nothing of what is in the ring belongs there.
void Ring::again() {
    ++restarts_;
    gxbAramClear(address_, static_cast<unsigned>(blocks_ * sides_) * GXB_ADPCM_BLOCK_BYTES);
    cleared_ = played_;
    written_ = played_ + static_cast<unsigned>(lead_);
}

bool Ring::look(bool lost) {
    if (!on()) return false;
    const int bytes = gxb_audio_place(voices_[0]);
    if (bytes < 0) return false;
    const unsigned size = static_cast<unsigned>(blocks_), now = static_cast<unsigned>(bytes) / GXB_ADPCM_BLOCK_BYTES;
    played_ += (now + size - played_ % size) % size;
    // Not looked at for half a round, it may have gone round without being seen.
    const unsigned long long time = gxb_time_ns();
    lost |= time - looked_ > half_ns_;
    looked_ = time;
    // One block is being played, and the chip reads a little ahead.
    if (lost || ahead() < 2 || ahead() > blocks_ - 4) return again(), true;
    // The block before is let be: the chip says a place that is a little old.
    for (; static_cast<int>(played_ - cleared_) > 1; ++cleared_) {
        for (int i = 0; i < sides_; ++i) gxbAramClear(at(i, cleared_), GXB_ADPCM_BLOCK_BYTES);
    }
    return true;
}

}  // namespace gxb

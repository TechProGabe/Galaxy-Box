// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game mixes what the Remotes' speakers play by itself, 40 samples for each of them 150 times a second, at 6,000 Hz. On the Wii an
// alarm sent them off by radio. Here the audio thread asks for them whenever the chip is about to need them, adds the four Remotes
// together and plays that with one voice in the middle. So nothing has to keep time but the chip.
#include "gxb/audio.h"
#include "gxb/game_audio.h"
#include "sdk/ax/aram.h"
#include "sdk/ax/remote.h"
#include "sdk/ax/ring.h"
#include "sdk/wpad/remote.h"

#include "Game/Speaker/SpkMixingBuffer.hpp"
#include "Game/Speaker/SpkSound.hpp"
#include "Game/Speaker/SpkSpeakerCtrl.hpp"

extern SpeakerInfo sSpeakerInfo[4];
extern SpkMixingBuffer* sMixingBuffer;

namespace {

constexpr int kRemotes = 4, kPiece = 40;  // what the game mixes in one go
constexpr int kHertz = 6000;
constexpr int kBlocks = 32;               // of 64 samples, 341 ms
constexpr int kAhead = 4;                 // 43 ms: as late as a sound is
constexpr unsigned short kPitch = static_cast<unsigned short>(kHertz * 4096ull * GXB_AUDIO_RATE_DEN / GXB_AUDIO_RATE_NUM);
static_assert(kRemotePlace + kBlocks * GXB_ADPCM_BLOCK_BYTES == kMoviePlace);

// As loud as an effect of the game at about half its volume. Nothing says what is right: it was another loudspeaker, in the hand.
constexpr float kVolume = 6400.0f;

gxb::Ring ring(kRemotePlace, kBlocks, 1, kAhead, kHertz);
s16 waiting[GXB_ADPCM_BLOCK_SAMPLES + kPiece];
int count;   // samples in it
int quiet;   // blocks since there was a sound

GxbSound sound() {
    const unsigned short volume = static_cast<unsigned short>(kVolume * gxbVolumes.remote);
    return {kPitch, volume, volume, 0};
}

bool playing(int remote) { return sSpeakerInfo[remote].mIsPlaying && !sSpeakerInfo[remote].mIsMuted; }

// The next 40 samples. False: no Remote has a sound.
bool mix(s16* to) {
    s32 sums[kPiece] = {};
    bool any = false;
    for (int i = 0; i < kRemotes; ++i) {
        if (!playing(i) || !sMixingBuffer->update(i)) continue;
        const s16* samples = sMixingBuffer->getSamples(i);
        for (int j = 0; j < kPiece; ++j) sums[j] += samples[j];
        any = true;
    }
    for (int j = 0; j < kPiece; ++j) to[j] = static_cast<s16>(sums[j] < -32768 ? -32768 : sums[j] > 32767 ? 32767 : sums[j]);
    return any;
}

// From the setting: at 0 the game takes the speaker for turned off.
int speaker() { return static_cast<int>(127 * gxbVolumes.remote + 0.999f); }

}  // namespace

void gxbRemoteWork() {
    if (!sMixingBuffer || !gxb_audio_is_open()) return;
    gxb::remote_hooks.speaker = speaker;
    if (!ring.on()) {
        // Asking is how a sound begins, so what comes back mustn't get lost.
        if (!count) count = mix(waiting) ? kPiece : 0;
        const GxbSound first = sound();
        if (!count || !ring.start(&first)) return;  // without a free voice it waits for the next round
        quiet = 0;
    } else {
        ring.look(false);
        const GxbSound now = sound();
        ring.set(&now);
    }
    while (ring.ahead() < kAhead + 1) {
        while (count < static_cast<int>(GXB_ADPCM_BLOCK_SAMPLES)) {
            quiet = mix(waiting + count) ? 0 : quiet + 1;
            count += kPiece;
        }
        const s16* const side = waiting;
        ring.put(&side);
        count -= static_cast<int>(GXB_ADPCM_BLOCK_SAMPLES);
        for (int i = 0; i < count; ++i) waiting[i] = waiting[i + GXB_ADPCM_BLOCK_SAMPLES];
    }
    if (quiet > 2 * kAhead + 4) ring.stop(), count = 0;  // the last sound has been heard
}

// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdk/thp/sound.h"

#include "gxb/audio.h"
#include "gxb/clock.h"
#include "gxb/game_audio.h"
#include "gxb/log.h"
#include "sdk/ax/aram.h"
#include "sdk/ax/ring.h"

extern "C" {
int OSDisableInterrupts(void);
int OSRestoreInterrupts(int on);
}

namespace gxb::thp {
namespace {

constexpr int kBlocks = 64;  // of 64 samples for each side: 128 ms at 32 kHz
constexpr int kAhead = 16;   // 32 ms: as long as the audio thread may be late
static_assert(kMoviePlace + 2 * kBlocks * GXB_ADPCM_BLOCK_BYTES == kPlacesEnd);

constexpr unsigned long long kStill = 200000000;  // ns without a step of the game, after which the sound is held
constexpr unsigned long long kStuck = 500000000;  // ns in which the chip hasn't asked for anything

Ring ring(kMoviePlace, kBlocks, 2, kAhead, 32000);
Movie* playing;
unsigned serial;                 // sound.serial of that one
unsigned places[kBlocks];        // of the first sample of each block that is in the ring
unsigned first;                  // block since the last start: before it nothing is known
unsigned restarts;
unsigned long long fed;          // when the last block was put in
bool gave_up, leaving;
struct { volatile unsigned where; volatile unsigned long long at; volatile bool good; } heard;

GxbSound side(int which, float volume) {
    const unsigned pitch = static_cast<unsigned>(playing->info().hertz * 4096ull * GXB_AUDIO_RATE_DEN / GXB_AUDIO_RATE_NUM);
    const float loud = 65536.0f / gxbMasterLevel * volume;  // the master volume is for the game's voices; the Wii added a movie after it
    const unsigned short v = static_cast<unsigned short>(loud < 65535.0f ? loud : 65535.0f);
    return {static_cast<unsigned short>(pitch), static_cast<unsigned short>(which ? 0 : v), static_cast<unsigned short>(which ? v : 0), 0};
}

void set(float volume) {
    const GxbSound sounds[2] = {side(0, volume), side(1, volume)};
    ring.set(sounds);
}

void put_block(bool still) {
    short left[GXB_ADPCM_BLOCK_SAMPLES] = {}, right[GXB_ADPCM_BLOCK_SAMPLES] = {};
    places[ring.written() % kBlocks] = playing->sound_at();
    if (!still) {
        const int on = OSDisableInterrupts();
        playing->take(left, right, GXB_ADPCM_BLOCK_SAMPLES);
        OSRestoreInterrupts(on);
        if (sound.mono) {
            for (unsigned i = 0; i < GXB_ADPCM_BLOCK_SAMPLES; ++i) left[i] = right[i] = static_cast<short>((left[i] + right[i]) * 181 / 512);  // 0.707 of the middle
        }
    }
    const short* const sides[2] = {left, right};
    ring.put(sides);
}

}  // namespace

Sound sound;

unsigned sound_restarts() { return restarts; }

void sound_round() {
    Movie* const movie = sound.movie;
    const bool other = movie != playing || (movie && serial != sound.serial);
    if (other || gave_up) {
        heard.good = false;
        if (ring.on()) {  // turned down in one round and stopped in the next, or it clicks
            if (leaving) ring.stop();
            else if (playing) set(0);
            leaving = !leaving;
            return;
        }
        if (other) gave_up = false;
        playing = movie, serial = sound.serial;
    }
    if (!movie || gave_up || !movie->has_sound() || !gxb_audio_is_open()) return;
    const unsigned long long now = gxb_time_ns();
    if (!ring.on()) {
        if (movie->waiting()) return;
        ring.speed(movie->info().hertz);
        const GxbSound sounds[2] = {side(0, sound.volume), side(1, sound.volume)};
        if (!ring.start(sounds)) return movie->sound_plays(false);  // no voice is free: it asks again in the next round
        movie->sound_plays(true);
        first = ring.written();
        restarts = ring.restarts();
        fed = now;
    }
    const bool there = ring.look(false);
    if (ring.restarts() != restarts) restarts = ring.restarts(), first = ring.written(), heard.good = false;
    const bool still = now - sound.step > kStill;
    set(still ? 0 : sound.volume);
    while (ring.ahead() < kAhead + 1) put_block(still), fed = now;
    if (now - fed > kStuck) {
        gxb_log("[movie] the sound chip doesn't move: on without sound");
        movie->sound_plays(false);
        gave_up = true;
        return;
    }
    if (!there || static_cast<int>(ring.played() - first) < 0 || movie->sound_over()) {
        heard.good = false;
        return;
    }
    const unsigned where = places[ring.played() % kBlocks];
    if (heard.good && where == heard.where) return;  // `at` stays: since when it has been there
    heard.good = false;  // main may stop in the middle of reading them, but never this thread
    heard.where = where, heard.at = now;
    heard.good = true;
}

bool sound_heard(unsigned long long now, unsigned* where) {
    const int on = OSDisableInterrupts();
    const bool good = heard.good && playing && playing == sound.movie && serial == sound.serial;
    unsigned at = heard.where;
    const unsigned long long since = now - heard.at;
    OSRestoreInterrupts(on);
    if (!good) return false;
    // It goes on between two rounds, but not when it stands still.
    const Info& info = playing->info();
    const float pace = 256 * info.rate, block = static_cast<float>(GXB_ADPCM_BLOCK_SAMPLES) / static_cast<float>(info.hertz);
    const float seconds = since < 100000000 ? static_cast<float>(static_cast<int>(since)) * 1e-9f : 1;
    *where = at + static_cast<unsigned>((seconds < block ? seconds : block) * pace);
    return true;
}

}  // namespace gxb::thp

// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Wii's mixer had four effect lines. The game sets all four alike: what comes in is heard again after 160 ms, half as loud and a
// little dull, and goes in once more, so it dies away over a second. Lines 0 and 2 are heard on the left and 1 and 3 on the right,
// which makes two lines here. The sums are the mixer's own, sample for sample.
//
// The chip can't give back what a voice plays, so the voices with a share in the lines are decoded a second time, by the CPU. There is
// time for that: nothing of it is heard until 160 ms later. So the lines' sound is written 120 ms ahead of the chip (ring.h).
//
// What it costs was counted and not measured, so it watches itself: over its budget it lets fewer voices in, and in the end none.
#include "sdk/ax/reverb.h"

#include "gxb/clock.h"
#include "gxb/game_audio.h"
#include "gxb/log.h"
#include "hw/audio_tone.h"
#include "sdk/ax/adpcm.h"
#include "sdk/ax/aram.h"
#include "sdk/ax/filter.h"
#include "sdk/ax/ring.h"
#include "sdk/ax/steps.h"

#include <cstring>

namespace {

typedef short s16;
typedef int s32;
typedef float Four __attribute__((vector_size(16)));

constexpr int kStep = gxb::steps::kSamples, kChannels = 64, kSides = 2;

// AudEffector::mFxLine: 64 blocks of 80 samples, and eight taps of which two aren't 0.
constexpr int kDelay = 64;
constexpr int kNear = kDelay * kStep + 2, kFar = kDelay * kStep + 7;  // how far back the two taps are
constexpr s32 kNearShare = 0x3FFF, kFarShare = 0x1000;                // of 0x8000
constexpr unsigned kLoudness = 0x7000 * 2;                            // of 0x10000
// The chip can only turn down, and the game's master is 3.6. So the samples are four times as large, and the voice a quarter as loud.
// A line louder than a quarter of full scale is cut off there: 0.8 of full scale after the master.
constexpr int kLarger = 4;

// The part that isn't written yet has to be complete before it is: less than kDelay steps ahead.
constexpr int kAhead = 48;
constexpr int kSteps = kDelay + 2;  // in memory: from the far tap to the newest
constexpr int kLine = kSteps * kStep;

constexpr int kRing = 128;  // blocks of 64
static_assert(kReverbPlace + kSides * kRing * GXB_ADPCM_BLOCK_BYTES == kRemotePlace);

struct Line {
    s16 samples[kLine];  // what went in, with what came back
};
struct Voice {
    unsigned address;  // of the block that `pcm` is
    s16 pcm[GXB_ADPCM_BLOCK_SAMPLES];
    float low;         // of the filter
    float volume[kSides];  // at the end of the last step
    float last;          // its last sample, for a sound that is cut off
    bool sent, chosen;
    GxbSend send;
};

// Written each step or read each step: together, and out of the way of everything else.
struct Reverb {
    Line lines[kSides];
    Voice voices[kChannels];
    s16 waiting[kSides][GXB_ADPCM_BLOCK_SAMPLES + kStep];  // for a whole block
} reverb;

constexpr GxbSound kSound[kSides] = {{0x1000, kLoudness / kLarger, 0, 0}, {0x1000, 0, kLoudness / kLarger, 0}};
gxb::Ring ring(kReverbPlace, kRing, kSides, kAhead * kStep / 64, 32028);
int waiting;           // samples of each side in reverb.waiting
int step;              // which of kSteps the voices play into
int quiet = kSteps;    // steps since anything but 0 was in the lines
int unseen;            // steps since the last look at the chip
int pitch = 0x1000;

// --- its budget ---
constexpr unsigned kMostVoices = 16, kLeastVoices = 4;
constexpr unsigned kBudgetNs = 250000;  // for a step of 2,498 us
constexpr unsigned kWatched = 400;      // steps: a second
unsigned most_voices = kMostVoices;
struct { unsigned steps; unsigned long long ns; } watched;
struct { unsigned steps, voices, left_out; unsigned long long ns; } minute;

// --- a voice, once more -----------------------------------------------------------------------------------------------------------------

const s16* block_of(Voice& voice, unsigned address) {
    if (voice.address != address) {
        unsigned char bytes[GXB_ADPCM_BLOCK_BYTES];
        gxbAramRead(address, bytes, sizeof bytes);
        gxb::adpcm_decode(bytes, voice.pcm);
        voice.address = address;
    }
    return voice.pcm;
}

// `count` samples from where the step begins. After the end of a wave there is silence.
void read(Voice& voice, s16* to, int count) {
    const GxbSend& send = voice.send;
    constexpr unsigned block = GXB_ADPCM_BLOCK_SAMPLES;
    for (unsigned place = send.place; count > 0;) {
        if (place >= send.end) {
            if (!send.loops) return void(__builtin_memset(to, 0, static_cast<unsigned>(count) * sizeof *to));
            place = send.loop_start + (place - send.end) % (send.end - send.loop_start);
        }
        const int in = static_cast<int>(place % block), left = static_cast<int>(block) - in, part = left < count ? left : count;
        memcpy(to, block_of(voice, send.address + gxbAdpcmBytes(place)) + in, static_cast<unsigned>(part) * sizeof *to);
        place += static_cast<unsigned>(part), to += part, count -= part;
    }
}

struct Sums { Four side[kSides][kStep / 4]; };

// Into the sums, with the volume going from the last step's to this one's, as the mixer's did.
void add(const Four* sound, Sums& sums, float* from, unsigned left, unsigned right) {
    const float to[kSides] = {static_cast<float>(left) / 65536, static_cast<float>(right) / 65536};
    for (int side = 0; side < kSides; ++side) {
        const float slope = (to[side] - from[side]) / kStep, start = from[side];
        from[side] = to[side];
        if (start == 0 && slope == 0) continue;
        Four volume = {start, start + slope, start + 2 * slope, start + 3 * slope};
        const Four more = {4 * slope, 4 * slope, 4 * slope, 4 * slope};
        Four* out = sums.side[side];
        for (int i = 0; i < kStep / 4; ++i, volume += more) out[i] += volume * sound[i];
    }
}

void add_voice(Voice& voice, Sums& sums) {
    const GxbSend& send = voice.send;
    constexpr int kMost = (0xFFFF * kStep >> 12) + 3;
    s16 raw[kMost];
    Four sound[kStep / 4];
    float* const out = reinterpret_cast<float*>(sound);
    unsigned at = send.part;
    read(voice, raw, static_cast<int>((at + send.pitch * (kStep - 1)) >> 12) + 2);
    for (int i = 0; i < kStep; ++i, at += send.pitch) {
        const s16* two = raw + (at >> 12);
        out[i] = static_cast<float>((two[0] << 12) + (two[1] - two[0]) * static_cast<s32>(at & 0xFFF)) * (1.0f / 4096);
    }
    if (send.cutoff) {  // one pole: this sound comes back duller anyway
        const float turn = 2 * gxb::filter::kPi * static_cast<float>(send.cutoff) / gxb::filter::kRate, share = turn / (1 + turn);
        float low = voice.low;
        for (int i = 0; i < kStep; ++i) out[i] = low += share * (out[i] - low);
        voice.low = low;
    }
    voice.last = out[kStep - 1];
    add(sound, sums, voice.volume, send.left, send.right);
}

// A sound that was cut off goes down to 0 within the step, from where it was.
void let_go(Voice& voice, Sums& sums) {
    Four sound[kStep / 4];
    for (Four& four : sound) four = {voice.last, voice.last, voice.last, voice.last};
    add(sound, sums, voice.volume, 0, 0);
}

unsigned loudness(const Voice& voice) { return voice.send.left + voice.send.right; }

// The loudest few. Returns how many there are.
unsigned choose() {
    unsigned count = 0;
    for (Voice& voice : reverb.voices) voice.chosen = voice.sent, count += voice.sent;
    minute.left_out += count > most_voices ? count - most_voices : 0;
    for (; count > most_voices; --count) {
        Voice* least = nullptr;
        for (Voice& voice : reverb.voices) {
            if (voice.chosen && (!least || loudness(voice) < loudness(*least))) least = &voice;
        }
        least->chosen = false;
    }
    if (count > minute.voices) minute.voices = count;
    return count;
}

// --- the lines ----------------------------------------------------------------------------------------------------------------------------

s16 cut(s32 x) { return static_cast<s16>(gxb::tone::clamp(x, -32768, 32767)); }

// What the line gives `kAhead` steps after `step`, and it goes into the line again. True: there is something.
bool come_back(Line& line, s16* out) {
    const int to = (step + kAhead) % kSteps * kStep;
    int near = to - kNear + kLine, far = to - kFar + kLine;
    near %= kLine, far %= kLine;
    s32 any = 0;
    for (int i = 0; i < kStep; ++i) {
        // Towards 0, not down as the mixer did, or a line would never be empty again.
        const s32 y = (line.samples[near] * kNearShare + line.samples[far] * kFarShare) / 0x8000;
        if (++near == kLine) near = 0;
        if (++far == kLine) far = 0;
        any |= y;
        line.samples[to + i] = static_cast<s16>(y);
        out[i] = cut(y * kLarger);
    }
    return any != 0;
}

void write_ring() {
    if (waiting >= static_cast<int>(GXB_ADPCM_BLOCK_SAMPLES)) {
        const s16* const sides[kSides] = {reverb.waiting[0], reverb.waiting[1]};
        ring.put(sides);
        waiting -= static_cast<int>(GXB_ADPCM_BLOCK_SAMPLES);
        for (s16* side : reverb.waiting) memmove(side, side + GXB_ADPCM_BLOCK_SAMPLES, static_cast<unsigned>(waiting) * sizeof *side);
    }
}

void render() {
    Sums sums = {};
    choose();
    bool any = false;
    for (Voice& voice : reverb.voices) {
        if (voice.chosen) add_voice(voice, sums), any = true;
        else if (voice.volume[0] + voice.volume[1] > 0) let_go(voice, sums), any = true;
        voice.sent = false;
    }
    for (int side = 0; side < kSides; ++side) {
        Line& line = reverb.lines[side];
        if (any) {
            s16* in = line.samples + step * kStep;
            const float* more = reinterpret_cast<const float*>(sums.side[side]);
            for (int i = 0; i < kStep; ++i) in[i] = cut(in[i] + static_cast<s32>(more[i]));
        }
        any |= come_back(line, reverb.waiting[side] + waiting);
    }
    waiting += kStep;
    write_ring();
    if (waiting >= static_cast<int>(GXB_ADPCM_BLOCK_SAMPLES)) write_ring();
    step = (step + 1) % kSteps;
    quiet = any ? 0 : quiet + 1;
}

void watch(unsigned long long ns) {
    ++minute.steps, minute.ns += ns;
    watched.ns += ns;
    if (++watched.steps < kWatched) return;
    if (most_voices && watched.ns > static_cast<unsigned long long>(kBudgetNs) * kWatched) {
        most_voices = most_voices > kLeastVoices ? most_voices / 2 : 0;
        gxb_log("audio: the reverb took %u us in each step. From now on %u voices have one", static_cast<unsigned>(watched.ns / 1000 / kWatched), most_voices);
    }
    watched = {};
}

}  // namespace

void gxbReverbForget(int channel) {
    Voice& voice = reverb.voices[channel];
    voice.address = ~0u;
    voice.low = 0;
}

void gxbReverbSend(int channel, const GxbSend& send) {
    if (!most_voices) return;
    Voice& voice = reverb.voices[channel];
    voice.send = send;
    voice.sent = send.left + send.right > 0;
}

void gxbReverbStep() {
    if (!ring.on()) {
        bool wanted = false;
        for (const Voice& voice : reverb.voices) wanted |= voice.sent;
        if (!wanted) return;
        if (!ring.start(kSound)) {  // no voice is free: what goes in now is lost
            for (Voice& voice : reverb.voices) voice.sent = false;
            return;
        }
        waiting = 0;
        pitch = 0x1000;
    }
    const unsigned long long from = gxb_time_ns();
    render();
    ++unseen;
    watch(gxb_time_ns() - from);
    if (quiet > kSteps + kAhead + kAhead) ring.stop();  // and all that was written has been heard
}

void gxbReverbLook(bool lost) {
    if (!ring.on()) return;
    if ((!lost && unseen < 4) || !ring.look(lost)) return;
    unseen = 0;
    // The chip's crystal isn't the clock's. A little faster or slower, a 4,096th at a time, keeps the distance; it isn't heard.
    const int off = ring.ahead() * 64 + waiting - kAhead * kStep;
    const int wanted = 0x1000 + gxb::tone::clamp(off / 192, -4, 4);
    if (wanted == pitch) return;
    pitch = wanted;
    GxbSound sounds[kSides] = {kSound[0], kSound[1]};
    for (GxbSound& sound : sounds) sound.pitch = static_cast<unsigned short>(pitch);
    ring.set(sounds);
}

GxbReverbStats gxbReverbStats() { return {most_voices, ring.restarts(), ring.on() ? ring.ahead() * 64 + waiting : 0}; }

void gxbReverbReport() {
    if (minute.steps) {
        gxb_log("[audio] reverb: steps=%u step_us=%u voices_most=%u left_out=%u restarts=%u", minute.steps,
                static_cast<unsigned>(minute.ns / 1000 / minute.steps), minute.voices, minute.left_out, ring.restarts());
    }
    minute = {};
}

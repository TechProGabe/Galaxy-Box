// SPDX-License-Identifier: GPL-3.0-or-later
#include "chip.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "gxb/audio_core.h"
#include "hw/audio_tone.h"

ChipModel chip;
bool chip_broken;

namespace {

gxb::core::Voices<ChipModel> pool(chip);
bool is_open;

[[noreturn]] void wrong(const char* what, int voice) {
    printf("the chip: %s, voice %d\n", what, voice);
    abort();
}

}  // namespace

void ChipModel::reset(const void* memory, uint32_t size) {
    for (Voice& voice : voices) voice = {};
    samples = static_cast<const uint8_t*>(memory);
    bytes = size;
    frames = 0;
    waits = 0;
    left.clear();
    right.clear();
    starts.clear();
}

void ChipModel::wave(int v, const GxbWave& w) {
    if (voices[v].on || voices[v].going_off) wrong("a new wave for a voice that is on", v);
    if (w.start % 4 || w.start + w.length > bytes) wrong("a wave outside the memory", v);
    if (restless) run(1);
    voices[v].wave = w;
    voices[v].mapped = true;
}

void ChipModel::pitch(int v, int units) {
    if (units < -32767 || units > 8191) wrong("a pitch out of range", v);
    voices[v].step = exp2(units / 4096.0);
}

void ChipModel::volume(int v, int l, int r) {
    const int both[2] = {l, r};
    for (int i = 0; i < 2; ++i) {
        if (both[i] < -6400 || both[i] > 0) wrong("a volume out of range", v);
        const int steps = -both[i] * 64 / 100;  // 1/64 dB, 12 bits; the last one is silence
        voices[v].gain[i] = steps >= 4095 ? 0.0 : pow(10.0, -steps / 64.0 / 20.0);
    }
}

void ChipModel::filter(int v, int units) { voices[v].filter = units == gxb::core::kNoFilter ? 0.0 : exp2(units / 4096.0); }

void ChipModel::play(int v, bool loop, bool together) {
    Voice& voice = voices[v];
    if (voice.on || voice.going_off) ++waits, wrong("play waits for a voice that is still on", v);
    if (!voice.mapped) wrong("play without a wave", v);
    voice.place = voice.wave.skip / 36 * 64;
    voice.low[0] = voice.low[1] = 0.0;
    voice.on = true;
    voice.loop = loop;
    voice.held = false;
    voice.waiting = together;
    starts.push_back(v);
}

void ChipModel::hold(const int* list, int count) {
    for (int i = 0; i < count; ++i) voices[list[i]].held = true;
}

void ChipModel::go(const int* list, int count) {
    for (Voice& voice : voices) voice.waiting = false;
    for (int i = 0; i < count; ++i) voices[list[i]].held = false;
}

void ChipModel::stop(int v) {
    if (voices[v].held || voices[v].waiting) wrong("stop while it stands still", v);
    if (voices[v].on) voices[v].on = false, voices[v].going_off = true;
}

bool ChipModel::playing(int v) { return voices[v].on || voices[v].going_off; }

int ChipModel::place(int v) { return always_at ? always_at : voices[v].on && voices[v].place >= 64.0 ? static_cast<int>(voices[v].place / 64.0) * 36 : -1; }

int ChipModel::sample(const Voice& v, int64_t index) const {
    const int64_t count = v.wave.length / 36 * 64;
    if (index >= count) {
        if (!v.loop) return 0;
        const int64_t loop = v.wave.loop_length / 36 * 64;
        index = count - loop + (index - count) % loop;
    }
    static thread_local const uint8_t* last;
    static thread_local int16_t decoded[64];
    const uint8_t* block = samples + v.wave.start + index / 64 * 36;
    if (block != last) gxb::tone::decode_block(last = block, decoded);
    return decoded[index % 64];
}

void ChipModel::run(int count) {
    for (; count > 0; --count, ++frames) {
        float mix[kFrame][2] = {};
        for (Voice& v : voices) {
            if (v.going_off) {
                if (v.jammed) --v.jammed;
                else v.going_off = false;
            }
            if (!v.on || v.held || v.waiting) continue;
            const double total = v.wave.length / 36.0 * 64.0, loop = v.wave.loop_length / 36.0 * 64.0;
            if (!keep) {
                v.place += v.step * kFrame;
            } else {
                for (float* out : mix) {
                    const int64_t whole = static_cast<int64_t>(v.place);
                    const double part = v.place - static_cast<double>(whole);
                    const double now = sample(v, whole) * (1.0 - part) + sample(v, whole + 1) * part;
                    if (v.filter > 0.0) {  // two poles, Q of 1
                        v.low[1] += v.filter * v.low[0];
                        v.low[0] += v.filter * (now - v.low[1] - v.low[0]);
                    }
                    const double heard = v.filter > 0.0 ? v.low[1] : now;
                    out[0] += static_cast<float>(heard * v.gain[0] / 32768.0);
                    out[1] += static_cast<float>(heard * v.gain[1] / 32768.0);
                    v.place += v.step;
                }
            }
            if (v.place >= total) {
                if (v.loop) v.place -= loop * floor((v.place - (total - loop)) / loop);
                else v.on = false, v.going_off = true;
            }
        }
        if (!keep) continue;
        for (const float* out : mix) left.push_back(out[0]), right.push_back(out[1]);
    }
}

double frequency(const std::vector<float>& x, size_t from) {
    double first = -1.0, last = -1.0;
    int count = 0;
    for (size_t i = from + 1; i < x.size(); ++i) {
        if (!(x[i - 1] < 0.0f && x[i] >= 0.0f)) continue;
        last = static_cast<double>(i - 1) + x[i - 1] / static_cast<double>(x[i - 1] - x[i]);
        if (first < 0.0) first = last;
        else ++count;
    }
    return count * 48000.0 / (last - first);
}

extern "C" {

int gxb_audio_open(void* samples, unsigned int bytes) {
    if (is_open && chip.samples == samples) return 1;
    is_open = !chip_broken;
    if (!is_open) return 0;
    chip.reset(samples, bytes);
    pool.open(bytes);
    return 1;
}
int gxb_audio_is_open(void) { return is_open; }
void gxb_audio_close(void) {
    if (is_open) pool.stop_all();
    is_open = false;
}
int gxb_audio_start(const GxbWave* wave, const GxbSound* sound) { return is_open ? pool.start(*wave, *sound) : -1; }
int gxb_audio_start_together(const GxbWave* wave, const GxbSound* sound) { return is_open ? pool.start(*wave, *sound, true) : -1; }
void gxb_audio_hold(int voice) {
    if (is_open) pool.hold(voice);
}
void gxb_audio_go(int voice) {
    if (is_open) pool.go(voice);
}
void gxb_audio_set(int voice, const GxbSound* sound) {
    if (is_open) pool.set(voice, *sound);
}
int gxb_audio_playing(int voice) { return is_open && pool.playing(voice); }
int gxb_audio_place(int voice) { return is_open ? pool.place(voice) : -1; }
int gxb_audio_resting(int voice) { return is_open && pool.resting(voice); }
void gxb_audio_stop(int voice) {
    if (is_open) pool.stop(voice);
}
void gxb_audio_finish(int voice) {
    if (is_open) pool.finish(voice);
}
void gxb_audio_master(unsigned short volume) { pool.master(volume); }
void gxb_audio_work(void) {
    if (is_open) pool.work();
}
void gxb_audio_stats(GxbAudioStats* out) { *out = pool.stats(); }

}  // extern "C"

// SPDX-License-Identifier: GPL-3.0-or-later
//
// A model of the sound chip and of DirectSound's rules, for gxb/audio_core.h, and gxb/audio.h on top of it (chip.cpp).
// Written from what RXDK's DirectSound tells the chip, and exact where the tests look: the place in the wave, loops, pitch,
// volume in 1/64 dB. The interpolation is linear, the real one is better. A call that would wait on the console is an error.
#pragma once

#include <stdint.h>

#include <vector>

#include "gxb/audio.h"

struct ChipModel {
    static constexpr int kFrame = 32;  // samples at 48,000 Hz: the chip's step
    struct Voice {
        GxbWave wave;
        double place, step, gain[2], filter, low[2];
        bool on, loop, going_off, mapped, held, waiting;
        int jammed;  // frames for which it ignores stop
    };
    Voice voices[GXB_AUDIO_VOICES];
    const uint8_t* samples;
    uint32_t bytes;
    uint64_t frames;
    int always_at = 0;             // what place() says, if not 0
    bool restless = false;         // time goes by between the calls for one voice and for the next
    bool keep = true;              // the picture of the sound; off in long runs
    std::vector<float> left, right;
    unsigned waits;                // calls that would have waited
    std::vector<int> starts;       // voices in the order they were started

    void reset(const void* samples, uint32_t bytes);
    void run(int frames);          // the chip goes on by itself
    double seconds() const { return static_cast<double>(frames) * kFrame / 48000.0; }

    void wave(int voice, const GxbWave&);
    void pitch(int voice, int units);
    void volume(int voice, int left, int right);
    void filter(int voice, int units);
    void play(int voice, bool loop, bool together);
    void hold(const int* voices, int count);
    void go(const int* voices, int count);
    void stop(int voice);
    bool playing(int voice);
    int place(int voice);
    uint32_t now_ms() { return static_cast<uint32_t>(frames * kFrame / 48); }

private:
    int sample(const Voice&, int64_t index) const;
};

extern ChipModel chip;  // behind gxb_audio_*
extern bool chip_broken;  // gxb_audio_open() fails

// In Hz, from the first and the last time the wave goes up through 0.
double frequency(const std::vector<float>& sound, size_t from);

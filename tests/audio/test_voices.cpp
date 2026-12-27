// SPDX-License-Identifier: GPL-3.0-or-later
//
// gxb/audio_core.h on the model of the chip: units over the whole range, loops, which voice is used, voices that stay stuck,
// and waves that don't fit.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <vector>

#include "chip.h"
#include "gxb/audio_core.h"
#include "hw/audio_tone.h"

static int failures, log_lines;
extern "C" void gxb_log(const char*, ...) { ++log_lines; }

#define CHECK(ok, ...)                                         \
    do {                                                       \
        if (!(ok)) {                                           \
            ++failures;                                        \
            printf("%s:%d: %s: ", __FILE__, __LINE__, #ok);    \
            printf(__VA_ARGS__);                               \
            printf("\n");                                      \
        }                                                      \
    } while (0)

namespace {

constexpr double kRate = 32028.47;
std::vector<uint8_t> memory(4096 + 512 * 36);
GxbWave tone, intro;

int sine(uint32_t i, int cycles) { return static_cast<int>(lround(sin(i * 6.283185307179586 * cycles / 4096.0) * 14000.0)); }

void open() {
    gxb_audio_close();
    std::fill(memory.begin(), memory.end(), 0);
    memory.resize(4096 + 512 * 36);
    tone = {4096, 64 * 36, 0, 0, 64 * 36};
    gxb::tone::encode(&memory[tone.start], 64, [](uint32_t i) { return sine(i, 56); });
    intro = {tone.start + tone.length, 192 * 36, 0, 128 * 36, 64 * 36};
    gxb::tone::encode(&memory[intro.start], 192, [](uint32_t i) { return sine(i, 56) + (i < 8192 ? sine(i, 400) * static_cast<int>(8192 - i) / 8192 : 0); });
    chip.samples = nullptr;
    CHECK(gxb_audio_open(memory.data(), static_cast<unsigned>(memory.size())), "open");
}

void units() {
    using namespace gxb::core;
    double worst = 0.0, worst_db = 0.0;
    for (unsigned p = 25; p <= 0x5FE8; ++p) {  // from the chip's lowest to its highest
        const double hz = p / 4096.0 * kRate, played = 48000.0 * exp2(pitch_units(p) / 4096.0);
        const double cents = fabs(1200.0 * log2(played / hz));
        if (cents > worst) worst = cents;
    }
    CHECK(worst < 0.2, "the worst pitch is %.3f cents off", worst);
    CHECK(pitch_units(0) == kPitchMin && pitch_units(0x7FFF) == kPitchMax && pitch_units(1) == kPitchMin, "the ends");
    for (unsigned master : {0x1000u, 0x3999u}) {
        for (unsigned v = 60; v < 0x10000; v += 7) {
            const double amplitude = v / 65536.0 * master / 4096.0;
            if (amplitude > 1.0) break;
            const double off = fabs((volume_units(v, master) + kRoom) / 100.0 - 20.0 * log10(amplitude));
            if (off > worst_db && volume_units(v, master) > kSilence) worst_db = off;
        }
    }
    CHECK(worst_db < 0.03, "the worst volume is %.3f dB off", worst_db);
    CHECK(volume_units(0, 0x3999) == kSilence && abs(volume_units(12000, 0x3999) + 362 + kRoom) <= 1 && volume_units(0x7FFF, 0x3999) == -kRoom, "%d", volume_units(12000, 0x3999));
    // The filter's -3 dB point, from the chip's own formula: f = 2 sin(pi F / 48000) as the chip's coefficient, Q of 1.
    CHECK(filter_units(0) == kNoFilter && filter_units(kFilterTop) == kNoFilter && filter_units(kFilterTop - 1) <= 0, "the filter's top");
    for (unsigned hz : {200u, 1000u, 4000u, 9000u}) {
        const double own = exp2(filter_units(hz) / 4096.0) * 48000.0 / 6.283185307;
        CHECK(fabs(own * 1.27202 / hz - 1.0) < 0.002, "a filter at %u Hz is at %f", hz, own * 1.27202);
    }
    printf("units: pitch within %.3f cents, volume within %.3f dB\n", worst, worst_db);
}

void heard() {
    double worst = 0.0;
    for (unsigned pitch : {300u, 0x800u, 0x1000u, 4116u, 0x2345u, 0x5000u}) {
        open();
        const GxbSound sound = {static_cast<unsigned short>(pitch), 9102, 4551, 0};
        const int voice = gxb_audio_start(&tone, &sound);
        chip.run(6000);  // 4 seconds, so 30 times round and more
        CHECK(gxb_audio_playing(voice), "a loop goes on");
        const double hz = frequency(chip.left, 0), wanted = kRate * 56.0 / 4096.0 * pitch / 4096.0;
        const double cents = fabs(1200.0 * log2(hz / wanted));
        if (cents > worst) worst = cents;
        // No click: nothing in the sound that a sine of this frequency and size doesn't have. The second difference shows it.
        const double top = 14000.0 / 32768.0 * 9102 / 65536.0, turn = 6.283185307 * wanted / 48000.0;
        float most = 0.0f, loud = 0.0f, loud_right = 0.0f;
        for (size_t i = 2; i < chip.left.size(); ++i) {
            most = fmaxf(most, fabsf(chip.left[i] - 2 * chip.left[i - 1] + chip.left[i - 2]));
            loud = fmaxf(loud, chip.left[i]);
            loud_right = fmaxf(loud_right, chip.right[i]);
        }
        CHECK(most < top * turn * turn * 1.1 + top * 0.03, "pitch %x: a jump of %f in a tone of %f", pitch, static_cast<double>(most), top);
        CHECK(fabs(loud / top / pow(10.0, -gxb::core::kRoom / 2000.0) - 1.0) < 0.02 && fabsf(loud_right / loud - 0.5f) < 0.01f, "%f %f %f", static_cast<double>(loud), static_cast<double>(loud_right), top);
    }
    CHECK(worst < 0.3, "%.3f cents", worst);
    printf("a tone heard at six pitches: within %.3f cents, no click at its loop\n", worst);
}

void with_intro() {
    open();
    const GxbSound sound = {0x1000, 9102, 9102, 0};
    CHECK(gxb_audio_start(&intro, &sound) >= 0, "start");
    chip.run(4500);
    const double top = 14000.0 / 32768.0 * 9102 / 65536.0, turn = 6.283185307 * kRate * 56 / 4096.0 / 48000.0;
    // After the intro, 8,192 samples, there is only the tone, across the join and every loop. As in heard().
    double most = 0.0;
    for (size_t i = 12300; i < chip.left.size(); ++i) most = fmax(most, fabs(chip.left[i] - 2.0 * chip.left[i - 1] + chip.left[i - 2]));
    CHECK(most < top * turn * turn * 1.1 + top * 0.03, "a jump of %f in a tone of %f", most, top);
    // From inside the loop, and from its start.
    for (unsigned skip : {128u, 150u, 3u}) {
        GxbWave part = intro;
        part.skip = skip * 36;
        CHECK(gxb_audio_start(&part, &sound) >= 0, "skip %u", skip);
        chip.run(100);
    }
    printf("an intro and its loop: joined without a step\n");
}

void ending() {
    open();
    GxbWave once = {tone.start, tone.length, 0, 0, 0};
    const GxbSound sound = {0x1000, 5000, 5000, 0};
    const int voice = gxb_audio_start(&once, &sound);
    int frames = 0;
    while (gxb_audio_playing(voice) && frames < 1000) chip.run(1), ++frames;
    const int wanted = static_cast<int>(ceil(4096 / kRate * 48000.0 / 32.0));
    CHECK(frames >= wanted && frames <= wanted + 2, "%d frames, not %d", frames, wanted);
    gxb_audio_finish(voice);
    gxb_audio_work();
    CHECK(!gxb_audio_playing(voice), "its number is over");
}

void pool() {
    open();
    const GxbSound sound = {0x1000, 1000, 1000, 0};
    int voices[GXB_AUDIO_VOICES];
    for (int i = 0; i < GXB_AUDIO_VOICES; ++i) voices[i] = gxb_audio_start(&tone, &sound);
    CHECK(gxb_audio_start(&tone, &sound) == -1, "81 voices");
    gxb_audio_stop(voices[5]);
    CHECK(gxb_audio_start(&tone, &sound) == -1, "a voice that is turning off isn't used: DirectSound would wait");
    chip.run(1);
    gxb_audio_work();
    CHECK(gxb_audio_start(&tone, &sound) == voices[5], "then it is");
    // 64 at a time, and 24 are replaced in every step of the game, 1,000 times.
    open();
    int held[64];
    for (int& v : held) v = gxb_audio_start(&tone, &sound);
    unsigned next = 0;
    for (int step = 0; step < 1000; ++step) {
        for (int i = 0; i < 16; ++i, ++next) {
            gxb_audio_stop(held[next % 64]);
            held[next % 64] = gxb_audio_start(&tone, &sound);
            CHECK(held[next % 64] >= 0, "step %d: none left", step);
        }
        chip.run(4);
        gxb_audio_work();
    }
    GxbAudioStats stats;
    gxb_audio_stats(&stats);
    CHECK(stats.started == 64 + 16000 && !stats.refused && stats.busy == 64 && stats.most_busy == 80 && !stats.stuck && !chip.waits,
          "%u %u %u %u", stats.started, stats.refused, stats.busy, stats.most_busy);
    // One that never turns off isn't used again, and is logged once.
    chip.voices[held[0]].jammed = 1 << 30;
    gxb_audio_stop(held[0]);
    const int lines = log_lines;
    for (int i = 0; i < 1000; ++i) chip.run(1), gxb_audio_work();
    gxb_audio_stats(&stats);
    CHECK(stats.stuck == 1 && log_lines == lines + 1 && stats.busy == 63, "%u stuck, %u busy", stats.stuck, stats.busy);
    for (int i = 0; i < 300; ++i) {
        const int voice = gxb_audio_start(&tone, &sound);
        CHECK(voice != held[0], "a stuck voice is used");
        gxb_audio_stop(voice);
        chip.run(2);
        gxb_audio_work();
    }
    // Nothing changed: nothing is written.
    open();
    const int voice = gxb_audio_start(&tone, &sound);
    gxb_audio_stats(&stats);
    const unsigned writes = stats.writes;
    for (int i = 0; i < 10; ++i) gxb_audio_set(voice, &sound);
    gxb_audio_stats(&stats);
    CHECK(stats.writes == writes, "%u writes for nothing", stats.writes - writes);
    // One number changed: one write. The master volume is in it as soon as the voice is set again, with the same sound too.
    const GxbSound steps[] = {{0x1200, 1000, 1000, 0}, {0x1200, 5000, 1000, 0}, {0x1200, 5000, 3000, 0}, {0x1200, 5000, 3000, 900}, {0x1200, 5000, 3000, 900}};
    gxb_audio_set(voice, &steps[0]);
    gxb_audio_set(voice, &steps[0]);
    for (int i = 1; i < 5; ++i) {
        if (i == 4) gxb_audio_master(0x800);
        gxb_audio_stats(&stats);
        const unsigned before = stats.writes;
        gxb_audio_set(voice, &steps[i]);
        gxb_audio_set(voice, &steps[i]);
        gxb_audio_stats(&stats);
        CHECK(stats.writes == before + 1, "step %d: %u writes", i, stats.writes - before);
    }
    const ChipModel::Voice &heard = chip.voices[voice], &fresh = chip.voices[gxb_audio_start(&tone, &steps[4])];
    CHECK(heard.step == fresh.step && heard.gain[0] == fresh.gain[0] && heard.gain[1] == fresh.gain[1] && heard.filter == fresh.filter,
          "a voice that got there step by step sounds different");
    gxb_audio_master(0x1000);
    printf("64 voices, 16 replaced in every step: none missing, no wait\n");
}

void refused() {
    open();
    const GxbSound sound = {0x1000, 1000, 1000, 0};
    const unsigned all = static_cast<unsigned>(memory.size());
    const GxbWave bad[] = {{4095, 36, 0, 0, 0}, {4096, 0, 0, 0, 0}, {4096, 35, 0, 0, 0}, {all, 36, 0, 0, 0}, {4096, all, 0, 0, 0},
                           {0xFFFFFFFC, 72, 0, 0, 0}, {4096, 0xFFFFFFFC, 0, 0, 0}, {4096, 72, 72, 0, 0}, {4096, 72, 1, 0, 0},
                           {4096, 72, 0, 72, 36}, {4096, 72, 0, 0, 36}, {4096, 72, 0, 0xFFFFFFDC, 36}, {4096, 72, 0, 1, 71}};
    for (const GxbWave& wave : bad) CHECK(gxb_audio_start(&wave, &sound) == -1, "%u + %u", wave.start, wave.length);
    CHECK(chip.starts.empty(), "one was played");
    for (int voice : {-1, 80, 1000, 7}) {
        gxb_audio_set(voice, &sound);
        gxb_audio_stop(voice);
        gxb_audio_finish(voice);
        CHECK(!gxb_audio_playing(voice), "voice %d", voice);
    }
    chip_broken = true;
    gxb_audio_close();
    CHECK(!gxb_audio_open(memory.data(), all) && gxb_audio_start(&tone, &sound) == -1, "no chip, no voice");
    gxb_audio_work();
    chip_broken = false;
}

}  // namespace

int main() {
    units();
    heard();
    with_intro();
    ending();
    pool();
    refused();
    if (failures) printf("%d checks failed\n", failures);
    return failures != 0;
}

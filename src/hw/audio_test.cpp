// SPDX-License-Identifier: GPL-3.0-or-later
//
// The sound test: what a person has to hear, one page each, and what voices cost the CPU, measured. All sounds are made here.
// Memory: 128 KB on the ledger's audio.aram line, which nothing else uses in this build.
#include "hw/audio_test.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <xtl.h>

#include "gxb/audio.h"
#include "gxb/clock.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "hw/audio_memory.h"
#include "hw/audio_tone.h"

namespace gxb::audio {
namespace {

constexpr uint32_t kBlock = GXB_ADPCM_BLOCK_BYTES;
constexpr uint64_t kStep = 2497777;  // ns: 80 samples of the game's output, how often it updates every voice
constexpr uint32_t kToneBlocks = 64, kToneCycles = 56, kIntroBlocks = 128;
constexpr uint16_t kLoud = 12000, kTuned = 4116;  // kTuned plays the tone at 440 Hz

const TestScreen* screen;
uint8_t* memory;            // written through the write-combined view, except on the cache page
GxbWave tone, with_intro, cached;
int page, moved;
uint64_t page_start;

float seconds() { return static_cast<float>(gxb_time_ns() - page_start) * 1e-9f; }

bool draw(const char* text, float progress) {
    moved = screen->next();
    screen->show(text, static_cast<int>(progress * 1000.0f));
    return moved != 0;
}

int wave_sample(uint32_t i, uint32_t cycles) {
    const float turn = 6.2831853f * static_cast<float>(cycles) / static_cast<float>(kToneBlocks * 64);
    return static_cast<int>(sinf(static_cast<float>(i % (kToneBlocks * 64)) * turn) * 14000.0f);
}

void make_waves() {
    const uint32_t physical = gxb_gpu_address(memory);
    uint8_t* write = static_cast<uint8_t*>(gxb_gpu_combined(physical));
    memset(write, 0, 128 * 1024);
    uint32_t at = 4096;
    tone = {at, kToneBlocks * kBlock, 0, 0, kToneBlocks * kBlock};
    tone::encode(write + at, kToneBlocks, [](uint32_t i) { return wave_sample(i, kToneCycles); });
    at += tone.length;
    // A bright knock that falls into the tone, then the tone itself. The loop begins at sample 8,192.
    with_intro = {at, (kIntroBlocks + kToneBlocks) * kBlock, 0, kIntroBlocks * kBlock, kToneBlocks * kBlock};
    tone::encode(write + at, kIntroBlocks + kToneBlocks, [](uint32_t i) {
        const float left = i < kIntroBlocks * 64 ? 1.0f - static_cast<float>(i) / (kIntroBlocks * 64) : 0.0f;
        return wave_sample(i, kToneCycles) + static_cast<int>(left * left * static_cast<float>(wave_sample(i, 7 * kToneCycles)));
    });
    at += with_intro.length;
    cached = {at, kToneBlocks * kBlock, 0, 0, kToneBlocks * kBlock};
}

// One voice that `change` moves, until a button is pressed.
template <class Change>
void listen(const char* text, const GxbWave& wave, Change change) {
    GxbSound sound = {kTuned, 0, 0, 0};
    const int voice = gxb_audio_start(&wave, &sound);
    do {
        change(seconds(), sound);
        gxb_audio_set(voice, &sound);
        gxb_audio_work();
    } while (!draw(text, fmodf(seconds(), 4.0f) / 4.0f));
    sound.left = sound.right = 0;
    gxb_audio_set(voice, &sound);
    Sleep(5);
    gxb_audio_stop(voice);
}

// 24 notes a second on up to 64 voices: the oldest is stopped for each new one, as when the game runs out.
void many_notes() {
    static const uint8_t kScale[] = {0, 4, 7, 12, 16, 19, 24};
    struct Note {
        int voice = -1, age = 0;
        GxbSound sound = {};
    } notes[64];
    uint32_t count = 0, missing = 0;
    char text[160];
    do {
        while (static_cast<float>(count) < seconds() * 24.0f) {
            Note& note = notes[count % 64];
            if (note.voice >= 0) gxb_audio_stop(note.voice);
            const float pitch = 2048.0f * powf(2.0f, static_cast<float>(kScale[count % 7]) / 12.0f);
            const bool on_left = count % 2;
            note.sound = {static_cast<uint16_t>(pitch), static_cast<uint16_t>(on_left ? 1500 : 300),
                          static_cast<uint16_t>(on_left ? 300 : 1500), 0};
            note.voice = gxb_audio_start(&with_intro, &note.sound);
            note.age = 0;
            if (note.voice < 0) ++missing;
            ++count;
        }
        for (Note& note : notes) {  // each fades over 60 pictures
            if (note.voice < 0 || note.age >= 60) continue;
            ++note.age;
            GxbSound now = note.sound;
            now.left = static_cast<uint16_t>(now.left * (60 - note.age) / 60);
            now.right = static_cast<uint16_t>(now.right * (60 - note.age) / 60);
            gxb_audio_set(note.voice, &now);
        }
        gxb_audio_work();
        GxbAudioStats stats;
        gxb_audio_stats(&stats);
        snprintf(text, sizeof text, "5 A RUNNING CHORD, NO GAPS\nNOTES %u MISSING %u STUCK %u",
                 static_cast<unsigned>(count), static_cast<unsigned>(missing), stats.stuck);
    } while (!draw(text, fmodf(seconds(), 4.0f) / 4.0f));
    for (const Note& note : notes) gxb_audio_stop(note.voice);
    gxb_log("[sound] notes=%u missing=%u", static_cast<unsigned>(count), static_cast<unsigned>(missing));
}

// Low tone in memory, high tone only in the CPU's cache: which one does the chip play? Nothing else runs meanwhile, so the
// cache keeps it.
void cache_page() {
    static uint8_t high[kToneBlocks * kBlock];
    tone::encode(high, kToneBlocks, [](uint32_t i) { return wave_sample(i, 2 * kToneCycles); });
    do {
        const uint32_t physical = gxb_gpu_address(memory) + cached.start;
        uint8_t* direct = static_cast<uint8_t*>(gxb_gpu_combined(physical));
        gxb_mem_cpu_wrote(memory + cached.start, cached.length);
        gxb_mem_gpu_sync();  // empties the cache
        tone::encode(direct, kToneBlocks, [](uint32_t i) { return wave_sample(i, kToneCycles); });
        gxb_mem_gpu_sync();
        memcpy(memory + cached.start, high, sizeof high);
        const GxbSound sound = {kTuned, kLoud, kLoud, 0};
        const int voice = gxb_audio_start(&cached, &sound);
        const uint64_t start = gxb_time_ns();
        while (gxb_time_ns() - start < 700000000u) {}
        gxb_audio_stop(voice);
        const uint64_t pause = gxb_time_ns();
        while (gxb_time_ns() - pause < 600000000u) {
            gxb_audio_work();
            if (draw("6 A BEEP EVERY SECOND\nWRITE DOWN: IS IT HIGH OR LOW?", 0.5f)) return;
        }
    } while (true);
}

// How often a small loop comes round in 100 ms: what interrupts and the chip's memory traffic take from everybody else.
uint32_t spins() {
    static volatile uint32_t numbers[4096];
    uint32_t rounds = 0;
    const uint64_t start = gxb_time_ns();
    while (gxb_time_ns() - start < 100000000u) {
        for (uint32_t i = 0; i < 4096; i += 8) numbers[i] = numbers[i] + 1;
        ++rounds;
    }
    return rounds;
}

struct Timer {
    uint64_t total = 0, most = 0, start = 0;
    uint32_t count = 0;
    void begin() { start = gxb_time_ns(); }
    void end() {
        const uint64_t took = gxb_time_ns() - start;
        total += took;
        if (took > most) most = took;
        ++count;
    }
    float mean_us() const { return count ? static_cast<float>(total) / static_cast<float>(count) * 1e-3f : 0.0f; }
    float most_us() const { return static_cast<float>(most) * 1e-3f; }
};

void cost_page() {
    static const uint8_t kCounts[] = {0, 16, 32, 64};
    char text[4][80];
    int done = 0;
    float quiet = 0.0f;
    Timer clock;
    for (int i = 0; i < 1000; ++i) clock.begin(), clock.end();
    gxb_log("[sound] one timing itself costs %.2f us, taken off below", clock.mean_us());
    for (int count : kCounts) {
        char now[80];
        snprintf(now, sizeof now, "7 CPU COST: MEASURING %d VOICES\nWAIT, ABOUT 4 SECONDS EACH", count);
        draw(now, static_cast<float>(done) / 4.0f);
        gxb_log("[sound] measuring %d voices", count);
        int voice[64];
        Timer start, change, same, work, stop;
        GxbSound sound = {kTuned, 200, 200, 0};
        for (int i = 0; i < count; ++i) {
            sound.pitch = static_cast<uint16_t>(1024 + i * 90);
            start.begin();
            voice[i] = gxb_audio_start(&tone, &sound);
            start.end();
        }
        uint32_t rounds = 0;
        for (int i = 0; i < 10; ++i) rounds += spins();
        if (!count) quiet = static_cast<float>(rounds);
        uint64_t due = gxb_time_ns();
        for (int step = 0; step < 800; ++step) {
            while (gxb_time_ns() < due) {}
            due += kStep;
            const bool moves = step % 2 == 0;  // (step / 2) % 2 below changes at every even step
            Timer& timer = moves ? change : same;
            timer.begin();
            for (int i = 0; i < count; ++i) {
                sound.pitch = static_cast<uint16_t>(1024 + i * 90 + (step / 2) % 2 * 16);
                sound.left = static_cast<uint16_t>(200 + (step / 2) % 2 * 40);
                sound.right = static_cast<uint16_t>(240 - (step / 2) % 2 * 40);
                gxb_audio_set(voice[i], &sound);
            }
            timer.end();
            work.begin();
            gxb_audio_work();
            work.end();
        }
        for (int i = 0; i < count; ++i) {
            stop.begin();
            gxb_audio_stop(voice[i]);
            stop.end();
        }
        for (int i = 0; i < 20; ++i) Sleep(5), gxb_audio_work();
        const float own = clock.mean_us(), slower = 100.0f * (1.0f - static_cast<float>(rounds) / quiet);
        gxb_log("[sound] voices=%d set_all_us=%.1f set_all_most_us=%.1f set_same_us=%.1f work_us=%.2f work_most_us=%.1f "
                "start_us=%.1f stop_us=%.1f others_slower=%.2f%%",
                count, change.mean_us() - own, change.most_us(), same.mean_us() - own, work.mean_us() - own, work.most_us(),
                count ? start.mean_us() - own : 0.0f, count ? stop.mean_us() - own : 0.0f, slower);
        snprintf(text[done++], sizeof text[0], "7 EVERY 2.5 MS, %d VOICES COST\n%d US. OTHERS %d.%d PERCENT SLOWER", count,
                 static_cast<int>(change.mean_us() - own + work.mean_us() - own), static_cast<int>(slower),
                 static_cast<int>(fabsf(slower) * 10.0f) % 10);
    }
    GxbAudioStats stats;
    gxb_audio_stats(&stats);
    gxb_log("[sound] started=%u refused=%u most_busy=%u stuck=%u", stats.started, stats.refused, stats.most_busy, stats.stuck);
    gxb_log("[sound] done");
    while (!draw(text[static_cast<int>(seconds() / 3.0f) % 4], 1.0f)) gxb_audio_work();  // each for 3 seconds
}

void run_page() {
    switch (page) {
        case 0:
            return listen("1 STEADY TONE IN THE MIDDLE\nNO CLICKS. A: NEXT PAGE", tone,
                          [](float, GxbSound& s) { s.left = s.right = kLoud; });
        case 1:
            return listen("2 PITCH RISES SMOOTHLY, 6 OCTAVES\nIN 4 SECONDS. THE END IS VERY HIGH", tone, [](float t, GxbSound& s) {
                s.left = s.right = kLoud / 2;
                s.pitch = static_cast<uint16_t>(383.0f * powf(2.0f, fmodf(t, 4.0f) * 1.5f));
            });
        case 2:
            return listen("3 FROM LEFT TO RIGHT IN 4 SECONDS\nEQUALLY LOUD ON THE WAY", tone, [](float t, GxbSound& s) {
                const float place = fmodf(t, 4.0f) / 4.0f * 1.5707963f;
                s.left = static_cast<uint16_t>(cosf(place) * kLoud);
                s.right = static_cast<uint16_t>(sinf(place) * kLoud);
            });
        case 3: {
            float last = -1.0f;
            int voice = -1;
            GxbSound sound = {kTuned, kLoud, kLoud, 0};
            do {
                if (seconds() - last > 2.0f) {  // the old one fades in 10 steps while the new one starts
                    last = seconds();
                    const int old = voice;
                    voice = gxb_audio_start(&with_intro, &sound);
                    GxbSound fade = sound;
                    for (int i = 0; i < 10 && old >= 0; ++i) {
                        fade.left = fade.right = static_cast<uint16_t>(fade.left / 2);
                        gxb_audio_set(old, &fade);
                        const uint64_t start = gxb_time_ns();
                        while (gxb_time_ns() - start < kStep) {}
                    }
                    gxb_audio_stop(old);
                }
                gxb_audio_work();
            } while (!draw("4 A KNOCK, THEN A STEADY TONE\nEVERY 2 SECONDS, NO CLICKS", fmodf(seconds(), 2.0f) / 2.0f));
            gxb_audio_stop(voice);
            return;
        }
        case 4: return many_notes();
        case 5: return cache_page();
        default: return cost_page();
    }
}

}  // namespace

void test_run(const TestScreen& how) {
    screen = &how;
    constexpr uint32_t bytes = GXB_POOL("audio.aram", 128 * 1024);
    memory = static_cast<uint8_t*>(gxb_mem_take("audio.aram", "sound test", bytes, 0, GXB_MEM_CACHED));
    make_waves();
    trace_start();
    draw("STARTING THE SOUND CHIP", 0.0f);
    if (!gxb_audio_open(memory, bytes)) {
        while (!draw(gxb_audio_stuck() ? "NO SOUND: THE CHIP DOESN'T ANSWER\nSWITCH THE CONSOLE OFF AND ON."
                                       : "NO SOUND: IT DIDN'T START.\nPLEASE SEND BOOT.LOG.", 0.0f)) {}
        return;
    }
    gxb_mem_report();
    for (;;) {
        page_start = gxb_time_ns();
        gxb_log("[sound] page %d", page + 1);
        trace_steps(page == 6 ? 0 : static_cast<uint8_t>(page + 1));  // the last page measures time
        run_page();
        page = (page + moved + 7) % 7;
        say_units("after a page");
        Sleep(20);
    }
}

}  // namespace gxb::audio

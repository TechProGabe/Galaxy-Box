// SPDX-License-Identifier: GPL-3.0-or-later
//
// The model of the sound chip for the made-up console of tests/dvd: it stands in for src/hw/audio.cpp, and hears the samples that
// the game has put into the console's memory.
#pragma once

#include "../console/console.h"
#include "chip.h"

inline void plug_in_sound(Console& console) {
    const auto wave = [&console](u32 at) {
        return GxbWave{console.load<u32>(at), console.load<u32>(at + 4), console.load<u32>(at + 8), console.load<u32>(at + 12), console.load<u32>(at + 16)};
    };
    const auto sound = [&console](u32 at) {
        return GxbSound{console.load<u16>(at), console.load<u16>(at + 2), console.load<u16>(at + 4), console.load<u16>(at + 6)};
    };
    // The chip goes on by itself; here, up to now whenever somebody looks.
    const auto now = [&console] {
        const u64 frames = console.now * 48 / 1000000 / ChipModel::kFrame;
        if (gxb_audio_is_open() && frames > chip.frames) chip.run(static_cast<int>(frames - chip.frames));
    };
    // Of the others, the game's code calls none.
    const auto put = [&console](const char* name, std::function<u32(Thread&)> what) { console.replace_simple(name, what); };
    put("gxb_audio_open", [&console](Thread& t) {
        const int good = gxb_audio_open(console.memory + console.arg(t, 0), console.arg(t, 1));
        chip.frames = console.now * 48 / 1000000 / ChipModel::kFrame;
        return static_cast<u32>(good);
    });
    put("gxb_audio_is_open", [](Thread&) { return static_cast<u32>(gxb_audio_is_open()); });
    put("gxb_audio_start", [&console, wave, sound, now](Thread& t) {
        now();
        const GxbWave w = wave(console.arg(t, 0));
        const GxbSound s = sound(console.arg(t, 1));
        return static_cast<u32>(gxb_audio_start(&w, &s));
    });
    put("gxb_audio_start_together", [&console, wave, sound, now](Thread& t) {
        now();
        const GxbWave w = wave(console.arg(t, 0));
        const GxbSound s = sound(console.arg(t, 1));
        return static_cast<u32>(gxb_audio_start_together(&w, &s));
    });
    put("gxb_audio_hold", [&console, now](Thread& t) { return now(), gxb_audio_hold(static_cast<int>(console.arg(t, 0))), 0u; });
    put("gxb_audio_go", [&console, now](Thread& t) { return now(), gxb_audio_go(static_cast<int>(console.arg(t, 0))), 0u; });
    put("gxb_audio_place", [&console, now](Thread& t) { return now(), static_cast<u32>(gxb_audio_place(static_cast<int>(console.arg(t, 0)))); });
    put("gxb_audio_set", [&console, sound, now](Thread& t) {
        now();
        const GxbSound s = sound(console.arg(t, 1));
        return gxb_audio_set(static_cast<int>(console.arg(t, 0)), &s), 0u;
    });
    put("gxb_audio_stop", [&console, now](Thread& t) { return now(), gxb_audio_stop(static_cast<int>(console.arg(t, 0))), 0u; });
    put("gxb_audio_finish", [&console, now](Thread& t) { return now(), gxb_audio_finish(static_cast<int>(console.arg(t, 0))), 0u; });
    put("gxb_audio_master", [&console](Thread& t) { return gxb_audio_master(static_cast<unsigned short>(console.arg(t, 0))), 0u; });
    put("gxb_audio_work", [now](Thread&) { return now(), gxb_audio_work(), 0u; });
    put("gxb_audio_stats", [&console](Thread& t) {
        GxbAudioStats stats;
        gxb_audio_stats(&stats);
        memcpy(console.memory + console.arg(t, 0), &stats, sizeof stats);
        return 0u;
    });
}

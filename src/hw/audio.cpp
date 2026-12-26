// SPDX-License-Identifier: GPL-3.0-or-later
//
// The sound chip through DirectSound (A01). The interface is gxb/audio.h; which voice plays what, and all units, are in
// gxb/audio_core.h, which the tests run on a model of the chip.
//
// Read in RXDK's libdsound (RXDK-Libs 1c4b97e1), because every wait here would stop the game's most important thread:
// - Every buffer is mapped once on ALL the sample memory. Buffers with the same address and size share the chip's page table
//   entries, so 80 of them take 800 of 2,047. A note then only sets its play and loop region, which is a few writes.
//   SetBufferData, the usual way, waits until the voice has gone off.
// - Play waits when the voice is still turning off. gxb/audio_core.h starts only voices that are off.
// - Play waits up to 0.7 ms when it has to begin in the middle. So the play region begins there instead, except in the
//   middle of a loop.
// - Two voices played one after the other can begin a step of the chip apart (0.67 ms). DSBPLAY_SYNCHPLAYBACK starts them together.
// - Pitch, volume and filter are 2 to 8 writes to the chip each, with thread switching off.
//
// Memory: DirectSound's own, on the ledger's audio.hw line. Our table is 2 KB (`xbe`).
#include <stdint.h>
#include <string.h>

#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>
#include <dsound.h>

#include "gxb/audio.h"
#include "gxb/audio_core.h"
#include "gxb/clock.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "hw/audio_memory.h"

namespace {

constexpr uint32_t kPage = 4096;

IDirectSound* sound;

struct DirectSoundChip {
    IDirectSoundBuffer* buffers[GXB_AUDIO_VOICES];
    uint32_t begin[GXB_AUDIO_VOICES];  // where inside the play region to begin, in bytes
    uint32_t front[GXB_AUDIO_VOICES];  // how much of the wave lies before the play region

    void wave(int voice, const GxbWave& w) {
        IDirectSoundBuffer* buffer = buffers[voice];
        GXB_AUDIO_STEP("region", voice);
        const bool inside = w.loop_length && w.skip > w.loop_start;
        const uint32_t cut = inside ? 0 : w.skip;
        begin[voice] = inside ? w.skip : 0;
        front[voice] = cut;
        IDirectSoundBuffer_SetPlayRegion(buffer, w.start + cut, w.length - cut);
        IDirectSoundBuffer_SetLoopRegion(buffer, w.loop_length ? w.loop_start - cut : 0, w.loop_length);
    }
    void pitch(int voice, int units) {
        GXB_AUDIO_STEP("pitch", voice);
        IDirectSoundBuffer_SetPitch(buffers[voice], units);
    }
    void volume(int voice, int left, int right) {
        const DSMIXBINVOLUMEPAIR pairs[2] = {{DSMIXBIN_FRONT_LEFT, left}, {DSMIXBIN_FRONT_RIGHT, right}};
        const DSMIXBINS bins = {2, pairs};
        GXB_AUDIO_STEP("volume", voice);
        IDirectSoundBuffer_SetMixBinVolumes(buffers[voice], &bins);
    }
    void filter(int voice, int units) {
        DSFILTERDESC filter = {};
        filter.dwMode = units == gxb::core::kNoFilter ? DSFILTER_MODE_BYPASS : DSFILTER_MODE_DLS2;
        filter.adwCoefficients[0] = static_cast<uint16_t>(units == gxb::core::kNoFilter ? 0 : units);
        filter.adwCoefficients[1] = 0x8000;  // no resonance
        GXB_AUDIO_STEP("filter", voice);
        IDirectSoundBuffer_SetFilter(buffers[voice], &filter);
    }
    void play(int voice, bool loop, bool together) {
        const DWORD flags = loop ? DSBPLAY_LOOPING : 0;
        GXB_AUDIO_STEP("play", voice);
        if (begin[voice]) {
            // DirectSound lets the first 32 samples go by before it can jump here, and would wait for ever for a voice that waits itself.
            IDirectSoundBuffer_SetCurrentPosition(buffers[voice], begin[voice]);
            IDirectSoundBuffer_Play(buffers[voice], 0, 0, flags);
        } else {
            IDirectSoundBuffer_Play(buffers[voice], 0, 0, flags | DSBPLAY_FROMSTART | (together ? DSBPLAY_SYNCHPLAYBACK : 0));
        }
    }
    // With interrupts held off, so that nothing gets in between: one write to the chip for each voice. (DSBPAUSE_SYNCHPLAYBACK is for
    // this, but RXDK's loses the mark that IDirectSound_SynchPlayback looks for.)
    void hold(const int* list, int count) {
        const KIRQL before = KeRaiseIrqlToDpcLevel();
        for (int i = 0; i < count; ++i) IDirectSoundBuffer_Pause(buffers[list[i]], DSBPAUSE_PAUSE);
        KfLowerIrql(before);
    }
    void go(const int* list, int count) {
        const KIRQL before = KeRaiseIrqlToDpcLevel();
        IDirectSound_SynchPlayback(sound);
        for (int i = 0; i < count; ++i) IDirectSoundBuffer_Pause(buffers[list[i]], DSBPAUSE_RESUME);
        KfLowerIrql(before);
    }
    void stop(int voice) {
        GXB_AUDIO_STEP("stop", voice);
        IDirectSoundBuffer_Stop(buffers[voice]);
    }
    bool playing(int voice) {
        DWORD status = 0;
        IDirectSoundBuffer_GetStatus(buffers[voice], &status);
        return status & DSBSTATUS_PLAYING;
    }
    // DirectSound says 0 as long as the chip hasn't begun, so 0 isn't believed.
    int place(int voice) {
        DWORD cursor = 0;
        IDirectSoundBuffer_GetCurrentPosition(buffers[voice], &cursor, nullptr);
        return cursor ? static_cast<int>(front[voice] + cursor) : -1;
    }
    uint32_t now_ms() { return static_cast<uint32_t>(gxb_time_ns() / 1000000u); }
};

DirectSoundChip chip;
gxb::core::Voices<DirectSoundChip> voices(chip);
bool is_open, stuck;

uint32_t free_kb() {
    MM_STATISTICS stats = {};
    stats.Length = sizeof stats;
    MmQueryStatistics(&stats);
    return stats.AvailablePages * 4;
}

bool make_buffers(void* samples, uint32_t bytes) {
    XBOXADPCMWAVEFORMAT format = {};
    format.wfx.wFormatTag = WAVE_FORMAT_XBOX_ADPCM;
    format.wfx.nChannels = 1;
    format.wfx.nSamplesPerSec = 48000;  // so that SetPitch(0) is 48,000 Hz
    format.wfx.nBlockAlign = GXB_ADPCM_BLOCK_BYTES;
    format.wfx.nAvgBytesPerSec = 48000 / GXB_ADPCM_BLOCK_SAMPLES * GXB_ADPCM_BLOCK_BYTES;
    format.wfx.wBitsPerSample = 4;
    format.wfx.cbSize = sizeof format - sizeof format.wfx;
    format.wSamplesPerBlock = GXB_ADPCM_BLOCK_SAMPLES;
    const DSMIXBINVOLUMEPAIR pairs[2] = {{DSMIXBIN_FRONT_LEFT, DSBVOLUME_HW_MIN}, {DSMIXBIN_FRONT_RIGHT, DSBVOLUME_HW_MIN}};
    const DSMIXBINS bins = {2, pairs};
    DSBUFFERDESC desc = {};
    desc.dwSize = sizeof desc;
    desc.lpwfxFormat = &format.wfx;
    desc.lpMixBins = &bins;
    const uint32_t mapped = bytes / GXB_ADPCM_BLOCK_BYTES * GXB_ADPCM_BLOCK_BYTES;  // DirectSound counts whole blocks
    for (int i = 0; i < GXB_AUDIO_VOICES; ++i) {
        HRESULT hr = IDirectSound_CreateSoundBuffer(sound, &desc, &chip.buffers[i], nullptr);
        if (SUCCEEDED(hr)) hr = IDirectSoundBuffer_SetHeadroom(chip.buffers[i], 0);
        if (SUCCEEDED(hr)) hr = IDirectSoundBuffer_SetBufferData(chip.buffers[i], samples, mapped);
        if (FAILED(hr)) {
            gxb_log("audio: voice %d can't be made: %08lx", i, hr);
            return false;
        }
    }
    return true;
}

// After a crash the chip can stay stuck until the console is switched off: then everything succeeds and nothing plays.
// Plays silence and looks if it moves.
bool chip_moves() {
    const GxbWave silence = {0, 36 * 100, 0, 0, 36 * 100};
    const GxbSound quiet = {0x1000, 0, 0, 0};
    const int voice = voices.start(silence, quiet);
    if (voice < 0) return false;
    DWORD first = 0, now = 0;
    IDirectSoundBuffer_GetCurrentPosition(chip.buffers[voice], &first, nullptr);
    const uint64_t start = gxb_time_ns();
    do {
        Sleep(5);
        IDirectSoundBuffer_GetCurrentPosition(chip.buffers[voice], &now, nullptr);
    } while (now == first && gxb_time_ns() - start < 250000000u);
    voices.stop(voice);
    return now != first;
}

void release_all() {
    for (IDirectSoundBuffer*& buffer : chip.buffers) {
        if (buffer) IDirectSoundBuffer_Release(buffer);
        buffer = nullptr;
    }
    if (sound) IDirectSound_Release(sound);
    sound = nullptr;
}

}  // namespace

// By its own name in the map, so that tests/dvd can put a model of the chip in its place (tests/audio/on_console.h).
#define GXB_WHOLE __attribute__((noinline))

extern "C" {

GXB_WHOLE int gxb_audio_open(void* samples, unsigned int bytes) {
    if (is_open) return 1;
    static bool failed;  // for good: asking a stuck chip again only takes time
    if (failed) return 0;
    failed = true;  // until the end of this function
    if (!gxb_gpu_can_see(samples) || gxb_gpu_address(samples) % kPage || bytes < 2 * kPage || bytes % kPage) {
        gxb_log("audio: the sample memory is unusable: %p, %u bytes. No sound", samples, bytes);
        return 0;
    }
    const uint32_t before = free_kb();
    const uint64_t start = gxb_time_ns();
    gxb::audio::say_units("as found");
    const HRESULT hr = DirectSoundCreate(nullptr, &sound, nullptr);
    if (FAILED(hr)) {
        sound = nullptr;
        stuck = !gxb::audio::taken.failed;  // everything else that DirectSound's start can say is about the codec
        gxb::audio::say_units("after the failure");
        gxb_log("audio: DirectSound didn't start: %08lx. No sound (after %lu ms, %lu requests for memory failed)", hr,
                static_cast<ULONG>((gxb_time_ns() - start) / 1000000u), static_cast<ULONG>(gxb::audio::taken.failed));
        return 0;
    }
    // None: voices add up to what they did on the Wii, and are cut off at the same height.
    IDirectSound_SetMixBinHeadroom(sound, DSMIXBIN_FRONT_LEFT, 0);
    IDirectSound_SetMixBinHeadroom(sound, DSMIXBIN_FRONT_RIGHT, 0);
    voices.open(bytes);
    if (gxb::audio::say_all) gxb_log("audio: DirectSound is there, now its voices");
    gxb::audio::say_all = false;  // the voices ask for the same four things 80 times
    bool good = make_buffers(samples, bytes);
    if (good && !chip_moves()) {
        gxb::audio::say_units("not moving");
        stuck = true;
        gxb_log("audio: the sound chip doesn't move. It can stay stuck after a crash: switch the console off and on");
        good = false;
    }
    if (!good) {
        release_all();
        gxb_log("audio: no sound");
        return 0;
    }
    DSCAPS caps = {};
    IDirectSound_GetCaps(sound, &caps);
    const uint32_t took = before - free_kb(), line = GXB_POOL("audio.hw", 384 * 1024);
    gxb_mem_note("audio.hw", "DirectSound", line);
    gxb_log("audio: open in %lu ms: %d voices on %u KB, %lu page entries and %lu voices left",
            static_cast<ULONG>((gxb_time_ns() - start) / 1000000u), GXB_AUDIO_VOICES, bytes / 1024, caps.dwFreeBufferSGEs,
            caps.dwFree2DBuffers);
    gxb_log("audio: free memory %u KB before, %u KB after: DirectSound took %u KB, says %lu KB, the ledger has %u KB%s", before,
            before - took, took, caps.dwMemoryAllocated / 1024, line / 1024, took * 1024 > line ? ". TOO SMALL" : "");
    const gxb::audio::Taken& taken = gxb::audio::taken;
    gxb_log("audio: %lu objects of %lu bytes, %lu contiguous pieces of %lu bytes", static_cast<ULONG>(taken.objects), static_cast<ULONG>(taken.object_bytes),
            static_cast<ULONG>(taken.contiguous), static_cast<ULONG>(taken.contiguous_bytes));
    if (!gxb_float_mode_ok()) gxb_float_mode_set();
    is_open = true;
    failed = false;
    return 1;
}

GXB_WHOLE int gxb_audio_is_open(void) { return is_open; }
int gxb_audio_stuck(void) { return stuck; }

void gxb_audio_close(void) {
    if (is_open) voices.stop_all();
    is_open = false;  // the memory stays: closing comes right before leaving the program
}

void gxb_audio_rest(void) {
    if (!sound) return;  // never started: somebody else's to look after
    is_open = false;
    gxb::audio::rest();
}

GXB_WHOLE int gxb_audio_start(const GxbWave* wave, const GxbSound* how) { return is_open ? voices.start(*wave, *how) : -1; }
GXB_WHOLE int gxb_audio_start_together(const GxbWave* wave, const GxbSound* how) { return is_open ? voices.start(*wave, *how, true) : -1; }
GXB_WHOLE void gxb_audio_hold(int voice) {
    if (is_open) voices.hold(voice);
}
GXB_WHOLE void gxb_audio_go(int voice) {
    if (is_open) voices.go(voice);
}
GXB_WHOLE void gxb_audio_set(int voice, const GxbSound* how) {
    if (is_open) voices.set(voice, *how);
}
int gxb_audio_playing(int voice) { return is_open && voices.playing(voice); }
GXB_WHOLE int gxb_audio_place(int voice) { return is_open ? voices.place(voice) : -1; }
GXB_WHOLE int gxb_audio_resting(int voice) { return is_open && voices.resting(voice); }
GXB_WHOLE void gxb_audio_stop(int voice) {
    if (is_open) voices.stop(voice);
}
GXB_WHOLE void gxb_audio_finish(int voice) {
    if (is_open) voices.finish(voice);
}
GXB_WHOLE void gxb_audio_master(unsigned short volume) { voices.master(volume); }

GXB_WHOLE void gxb_audio_work(void) {
    if (!is_open) return;
    GXB_AUDIO_STEP("work", 0);
    DirectSoundDoWork();
    voices.work();
}

GXB_WHOLE void gxb_audio_stats(GxbAudioStats* out) { *out = voices.stats(); }

}  // extern "C"

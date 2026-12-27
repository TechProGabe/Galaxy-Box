// SPDX-License-Identifier: GPL-3.0-or-later
//
// What src/hw/audio.cpp decides, without a console: units, which voice plays what, when a voice is free again. Shared with
// tests/audio/. Everyone else uses gxb/audio.h.
//
// `Chip` is the sound chip: src/hw/audio.cpp has the real one, the tests a model.
//   void wave(int voice, const GxbWave&)        voice is off. In bytes from the start of the sample memory
//   void pitch(int voice, int units)            1/4096 octave, 0 is 48,000 Hz
//   void volume(int voice, int left, int right) 1/100 dB, 0 or less
//   void filter(int voice, int units)           1/4096 octave under 48,000 Hz * 1/2pi; kNoFilter: off
//   void play(int voice, bool loop, bool together), void stop(int voice)
//   void hold(const int* voices, int count)     they stand still from the same moment on
//   void go(const int* voices, int count)       held ones go on, and the ones played `together` begin, all at once
//   bool playing(int voice)                     also true while it is turning off
//   int place(int voice)                        bytes from the wave's start, -1: not known
//   uint32_t now_ms()
#pragma once

#include <stdint.h>

#include "gxb/audio.h"
#include "gxb/log.h"

namespace gxb::core {

// --- units: integers only, so no thread's floating-point mode matters ---

// log2 of 1 + i/128 in 1/65536, by squaring. The compiler does this; the program holds 129 numbers.
constexpr uint32_t log2_step(int i) {
    double x = 1.0 + i / 128.0;
    if (i == 128) return 65536;
    uint32_t bits = 0;
    for (int bit = 0; bit < 20; ++bit) {
        x *= x;
        bits <<= 1;
        if (x >= 2.0) x /= 2.0, bits |= 1;
    }
    return (bits + 8) >> 4;
}
struct Log2Table {
    uint32_t at[129];
    constexpr Log2Table() : at() {
        for (int i = 0; i <= 128; ++i) at[i] = log2_step(i);
    }
};
inline constexpr Log2Table kLog2;

// In 1/65536 octave, right to about 1. x is not 0.
constexpr int32_t log2_q16(uint32_t x) {
    int whole = 31;
    while (!(x & 0x80000000u)) x <<= 1, --whole;
    const uint32_t index = (x >> 24) & 127, rest = (x >> 8) & 0xFFFF;
    const uint32_t low = kLog2.at[index], high = kLog2.at[index + 1];
    return whole * 65536 + static_cast<int32_t>(low + ((high - low) * rest + 0x8000) / 65536);
}

constexpr int kPitchMin = -32767, kPitchMax = 8191;  // DSBPITCH_MIN and _MAX: 188 Hz to 191,983 Hz
constexpr int kNoFilter = 0x7FFF;

// 4096 * log2(pitch / 0x1000 * 32028.47 / 48000). A step is 0.3 cents.
constexpr int pitch_units(uint32_t pitch) {
    if (!pitch) return kPitchMin;
    constexpr int32_t rate = log2_q16(GXB_AUDIO_RATE_NUM) - log2_q16(48000u * GXB_AUDIO_RATE_DEN) - 12 * 65536;
    const int units = (log2_q16(pitch) + rate + 8) >> 4;  // rounds, also below 0
    return units < kPitchMin ? kPitchMin : units > kPitchMax ? kPitchMax : units;
}

// The chip can only turn down. That is enough: the game's loudest voice is 12,000 at a master volume of 3.6, 0.66 of full scale.
constexpr int kSilence = -6400;  // DSBVOLUME_HW_MIN
// Everything is this much quieter than on the Wii, in 1/100 dB. Otherwise many voices together go over full scale, where the chip cuts them off:
// docs/audio.md, "Loudness".
constexpr int kRoom = 400;
constexpr int volume_units(uint32_t volume, uint32_t master) {
    if (!volume || !master) return kSilence;
    const int32_t octaves = log2_q16(volume) + log2_q16(master) - (16 + 12) * 65536;      // amplitude
    const int hundredths = static_cast<int>((static_cast<int64_t>(octaves) * 60206 + 3276800) >> 16) / 100;
    const int with_room = (hundredths > 0 ? 0 : hundredths) - kRoom;
    return with_room < kSilence ? kSilence : with_room;
}

// `hz` is where the sound is 3 dB down. The chip's filter has two poles and a Q of 1, so that is at 1.272 times its own
// frequency, the root of (1 + root of 5) / 2. The chip takes 2 * pi * f / 48000 as 1/4096 octave, at most 1.0: 7,639 Hz there,
// 9,717 here. What is filtered higher up than that isn't filtered.
constexpr uint32_t kFilterTop = 9717;
constexpr int filter_units(uint32_t hz) {
    if (!hz || hz >= kFilterTop) return kNoFilter;
    const int units = (log2_q16(hz) - log2_q16(kFilterTop)) >> 4;
    return units < -32768 ? -32768 : units;
}

// --- voices ---

template <class Chip>
class Voices {
public:
    explicit Voices(Chip& chip) : chip_(chip) {}

    void open(uint32_t sample_bytes) {
        bytes_ = sample_bytes;
        master_ = 0x1000;
        stats_ = {};
        next_ = 0;
        together_ = false;
        for (Voice& voice : voices_) voice = {};
    }

    int start(const GxbWave& wave, const GxbSound& sound, bool together = false) {
        if (!fits(wave)) {
            gxb_log("audio: refused a wave outside the sample memory: %u + %u, skip %u, loop %u + %u", wave.start, wave.length,
                    wave.skip, wave.loop_start, wave.loop_length);
            return -1;
        }
        // Round and round, so a voice that stopped a moment ago is the last to be asked again.
        for (int tried = 0; tried < GXB_AUDIO_VOICES; ++tried) {
            const int number = next_;
            next_ = next_ + 1 == GXB_AUDIO_VOICES ? 0 : next_ + 1;
            Voice& voice = voices_[number];
            if (voice.state != kFree) continue;
            voice.state = kBusy;
            voice.loops = wave.loop_length != 0;
            voice.held = voice.changes = false;
            chip_.wave(number, wave);
            voice.fresh = true;
            set(number, sound);
            chip_.play(number, voice.loops, together);
            together_ |= together;
            ++stats_.started;
            stats_.writes += 2;
            if (++stats_.busy > stats_.most_busy) stats_.most_busy = stats_.busy;
            return number;
        }
        ++stats_.refused;
        return -1;
    }

    void set(int number, const GxbSound& sound) {
        if (!valid(number)) return;
        Voice& voice = voices_[number];
        // The logarithms cost 0.7 us a voice on the console, and in most steps most voices stay as they are.
        const GxbSound& last = voice.asked;
        const bool all = voice.fresh || voice.master != master_;
        if (!all && sound.pitch == last.pitch && sound.left == last.left && sound.right == last.right && sound.cutoff == last.cutoff) return;
        // Compared as the chip sees them: most of the game's small steps are none there.
        const int pitch = !all && sound.pitch == last.pitch ? voice.pitch : pitch_units(sound.pitch);
        const int left = !all && sound.left == last.left ? voice.left : volume_units(sound.left, master_);
        const int right = !all && sound.right == last.right ? voice.right : volume_units(sound.right, master_);
        const int filter = !all && sound.cutoff == last.cutoff ? voice.filter : filter_units(sound.cutoff);
        voice.asked = sound;
        voice.master = master_;
        if (voice.fresh || pitch != voice.pitch) chip_.pitch(number, voice.pitch = pitch), ++stats_.writes;
        if (voice.fresh || left != voice.left || right != voice.right) {
            chip_.volume(number, voice.left = left, voice.right = right);
            ++stats_.writes;
        }
        if (voice.fresh || filter != voice.filter) chip_.filter(number, voice.filter = filter), ++stats_.writes;
        voice.fresh = false;
    }

    bool playing(int number) { return valid(number) && chip_.playing(number); }

    int place(int number) { return valid(number) ? chip_.place(number) : -1; }
    bool resting(int number) const {
        return number >= 0 && number < GXB_AUDIO_VOICES && (voices_[number].state == kLeaving || voices_[number].state == kStuck);
    }

    void hold(int number) {
        if (!valid(number) || voices_[number].held) return;
        together_ = voices_[number].held = true;
        voices_[number].changes = !voices_[number].changes;  // held again before it went on: nothing to do
    }
    void go(int number) {
        if (!valid(number) || !voices_[number].held) return;
        together_ = true;
        voices_[number].held = false;
        voices_[number].changes = !voices_[number].changes;
    }

    void stop(int number) {
        if (!valid(number)) return;
        // Whether the chip turns a voice off that stands still isn't known.
        if (voices_[number].held || together_) chip_.go(&number, 1);
        voices_[number].held = voices_[number].changes = false;
        chip_.stop(number);
        ++stats_.writes;
        let_go(number, kStopWait);
    }

    void finish(int number) {
        if (!valid(number)) return;
        if (voices_[number].loops) return stop(number);
        let_go(number, kEndWait);
    }

    void master(uint32_t volume) { master_ = volume; }

    void work() {
        if (together_) {
            int lists[2][GXB_AUDIO_VOICES], counts[2] = {};
            for (int i = 0; i < GXB_AUDIO_VOICES; ++i) {
                Voice& voice = voices_[i];
                if (voice.changes) lists[voice.held][counts[voice.held]++] = i;
                voice.changes = false;
            }
            if (counts[1]) chip_.hold(lists[1], counts[1]);
            chip_.go(lists[0], counts[0]);
            stats_.writes += static_cast<unsigned>(counts[0] + counts[1]);
            together_ = false;
        }
        if (!leaving_) return;
        const uint32_t now = chip_.now_ms();
        for (int i = 0; i < GXB_AUDIO_VOICES; ++i) {
            Voice& voice = voices_[i];
            if (voice.state != kLeaving) continue;
            if (!chip_.playing(i)) {
                voice.state = kFree;
            } else if (now - voice.since < voice.wait) {
                continue;
            } else if (voice.wait == kEndWait) {  // still playing after its end should have come
                chip_.stop(i);
                voice.wait = kStopWait;
                voice.since = now;
                continue;
            } else {
                // Starting it again would wait inside DirectSound, for up to half a second. So never again.
                voice.state = kStuck;
                gxb_log("audio: voice %d didn't stop, not used any more (%u so far)", i, ++stats_.stuck);
            }
            --leaving_;
            --stats_.busy;
        }
    }

    void stop_all() {
        for (int i = 0; i < GXB_AUDIO_VOICES; ++i) {
            if (voices_[i].state == kBusy) stop(i);
        }
    }

    const GxbAudioStats& stats() const { return stats_; }

private:
    enum State : uint8_t { kFree, kBusy, kLeaving, kStuck };
    static constexpr uint16_t kStopWait = 250, kEndWait = 400;  // ms
    struct Voice {
        State state;
        bool loops, fresh, held, changes;
        uint16_t wait;
        uint32_t since;
        int pitch, left, right, filter;  // what the chip has
        GxbSound asked;                  // and what that was made from
        uint32_t master;
    };

    bool valid(int number) const {
        return number >= 0 && number < GXB_AUDIO_VOICES && voices_[number].state == kBusy;
    }
    bool fits(const GxbWave& w) const {
        constexpr uint32_t block = GXB_ADPCM_BLOCK_BYTES;
        if (w.start % 4 || w.start >= bytes_ || !w.length || w.length > bytes_ - w.start) return false;
        if (w.length % block || w.skip % block || w.skip >= w.length) return false;
        if (w.loop_start % block || w.loop_length % block) return false;
        return !w.loop_length || (w.loop_start < w.length && w.loop_length == w.length - w.loop_start);
    }
    void let_go(int number, uint16_t wait) {
        voices_[number].state = kLeaving;
        voices_[number].wait = wait;
        voices_[number].since = chip_.now_ms();
        ++leaving_;
    }

    Chip& chip_;
    Voice voices_[GXB_AUDIO_VOICES] = {};
    GxbAudioStats stats_ = {};
    uint32_t bytes_ = 0, master_ = 0x1000;
    int next_ = 0, leaving_ = 0;
    bool together_ = false;
};

}  // namespace gxb::core

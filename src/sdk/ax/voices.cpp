// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the Wii's mixer did with the game's 64 channels, done with voices of the sound chip. JAudio2 fills in a TChannel each step
// and reads back where it is and whether it is over; both stay exactly as they were. The place is counted here, from the pitch:
// the same arithmetic as the mixer's, and exact against the sequencer. Only a stream lasts long enough for the chip's own clock to
// make a difference: gxbDspFollow() corrects it.
//
// What the mixer could do and the chip can't is listed in docs/audio.md, "What sounds different".
#include "gxb/audio.h"
#include "gxb/clock.h"
#include "gxb/game_audio.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "hw/audio_tone.h"
#include "sdk/ax/aram.h"
#include "sdk/ax/filter.h"
#include "sdk/ax/reverb.h"
#include "sdk/ax/steps.h"
#include "sdk/ax/waves.h"

#include "JSystem/JAudio2/JASDSPInterface.hpp"
#include "JSystem/JAudio2/JASWaveInfo.hpp"
#include <cstring>

namespace {

constexpr int kChannels = 64;
constexpr int kBuses = 6;
constexpr u32 kBlock = GXB_ADPCM_BLOCK_SAMPLES;

// TChannel::_100: bytes a block of the wave, or which oscillator. 9 is the game's 4-bit format, now Xbox ADPCM of the same size.
constexpr u16 kWaveSource = 9;

// Where a bus ends up (JASDsp::TChannel::setBusConnect). The last four are the ways into the effect lines.
enum Bus : u16 { kLeft = 0x0D00, kRight = 0x0D60, kBackRight = 0x0CA0, kBackLeft = 0x0F40, kLine0 = 0x0DC0, kLine1 = 0x0E20, kLine2 = 0x0E80, kLine3 = 0x0EE0 };
struct BusVolume { u16 bus, target, now, unknown; };
static_assert(sizeof(BusVolume) == 8);

struct Channel {
    int voice = -1;
    WaveKey key;
    int wave = kWaveUnknown;  // its slot in waves.cpp, held as long as the channel plays. Streams and oscillators have none
    u32 address = 0;          // where the wave is in the sample memory. 0: it isn't there yet
    u32 waited = 0;           // steps, for the wave
    bool playing = false;  // between its start and its end, whether a voice was free or not
    u32 place = 0;         // sample in the wave
    u32 part = 0;          // and 1/4096 of one
    s32 left = 0;          // samples until the end, or until the loop goes back
    // A stream's. Its voices begin, stand still and go on together, so that left and right never are a step of the chip apart.
    enum Hold : u8 { kGoes, kTurnedDown, kHeld };
    bool stream = false, marked = false;  // marked: said for the step to come
    Hold hold = kGoes;
    bool fresh = false;  // the chip hasn't told yet where it began
    GxbSound sound = {};
    u32 send_left = 0, send_right = 0;  // into the effect lines
    s16 fir[8] = {}, iir[4] = {};  // what `fir_hz` and `iir_hz` belong to
    u16 fir_hz = 0, iir_hz = 0;
};
Channel channels[kChannels];

// What the chip plays must stay where it is until the voice is off, which is some milliseconds after it was told to stop.
struct Held { int wave = kWaveUnknown; bool stopped = false; } held[GXB_AUDIO_VOICES];

// Turned down in this step and stopped in the next: a voice that stops at full volume clicks.
int leaving[GXB_AUDIO_VOICES];
int leaving_count;

bool chip;  // false: no sound, and every note goes its way all the same
unsigned char bad_waves;

// --- oscillators ---------------------------------------------------------------------------------------------------------------
// The mixer could make some simple waves itself, one round for each 32 samples at a pitch of 1.0. Here they are short loops,
// written once at the start, behind the silence in the reserved part of the sample memory.
constexpr u32 kOscillatorBlocks = 4;  // 256 samples: the shortest loop that the chip can always follow
constexpr u32 kOscillatorBytes = kOscillatorBlocks * GXB_ADPCM_BLOCK_BYTES;
constexpr u16 kOscillators[] = {0, 1, 3, 4, 7, 10, 11, 12};
static_assert(kOscillatorPlace + sizeof kOscillators / 2 * kOscillatorBytes == kReverbPlace && kPlacesEnd <= GXB_ARAM_RESERVED);

s16 table16(u32 index) { return static_cast<s16>(JASDsp::DSPRES_FILTER[index / 2] >> (index & 1 ? 0 : 16)); }
s32 sine(u32 x) { return table16(512 + (x & 127)); }  // a quarter turn in 128 steps
s32 pattern(u32 row, u32 x) { return table16(256 + row * 64 + (x & 63)); }

s32 oscillator(u16 kind, u32 i) {
    const u32 x = i & 31;
    switch (kind) {
        case 0: return x < 16 ? 0x4000 : -0x4000;
        case 1: return static_cast<s16>(x << 11);
        case 3: return x < 8 ? 0x4000 : -0x4000;
        case 4: return pattern(1, x * 2);
        case 11: return pattern(2, x * 2);
        case 12: return pattern(3, x * 2);
        default: return pattern(0, x * 2);
    }
}

void make_oscillators() {
    u32 at = kOscillatorPlace;
    for (const u16 kind : kOscillators) {
        u8 bytes[kOscillatorBytes];
        gxb::tone::encode(bytes, kOscillatorBlocks, [&](u32 i) { return oscillator(kind, i); });
        gxbAramWrite(at, bytes, sizeof bytes);
        at += kOscillatorBytes;
    }
}

bool set_oscillator(JASDsp::TChannel& ch) {
    for (u32 i = 0; i < sizeof kOscillators / 2; ++i) {
        if (kOscillators[i] != ch._100) continue;
        ch._118 = kWavePhysical + kOscillatorPlace + i * kOscillatorBytes;
        ch._100 = kWaveSource;  // a wave like any other from here on
        ch._102 = 1;
        ch._110 = 0, ch._114 = kOscillatorBlocks * kBlock;
        ch._68 = 0;
        return true;
    }
    return false;
}

// --- a channel's wave --------------------------------------------------------------------------------------------------------------

// Everything that comes from a file. The chip only checks the end of its memory, so a bad wave would play someone else's.
bool wave_is_good(const JASDsp::TChannel& ch) {
    const u32 end = ch._114, start = ch._110;
    if (ch._100 != kWaveSource || ch._118 % 4 || !end || end % kBlock || end / kBlock > GXB_MEM_ARAM_BYTES / GXB_ADPCM_BLOCK_BYTES) return false;
    return !ch._102 || (start % kBlock == 0 && start < end && end - start >= 256);
}

void leave(Channel& state) {
    if (state.voice < 0) return;
    state.sound.left = state.sound.right = 0;
    gxb_audio_set(state.voice, &state.sound);
    leaving[leaving_count++] = state.voice;
    state.voice = -1;
    state.hold = Channel::kGoes;
}

// A pause that keeps the voice. Turned down in one step and held in the next.
void stand(Channel& state) {
    if (state.voice < 0 || state.hold == Channel::kHeld) return;
    if (state.hold == Channel::kTurnedDown) {
        gxb_audio_hold(state.voice);
        state.hold = Channel::kHeld;
        return;
    }
    state.sound.left = state.sound.right = 0;
    gxb_audio_set(state.voice, &state.sound);
    state.hold = Channel::kTurnedDown;
}
void go_on(Channel& state) {
    if (state.hold == Channel::kGoes) return;
    if (state.hold == Channel::kHeld) gxb_audio_go(state.voice);
    state.hold = Channel::kGoes;
    state.fresh = true;
}

void leave_wave(Channel& state) {
    if (state.wave >= 0) gxbWaveLeave(state.wave);
    state.wave = kWaveUnknown;
    state.address = 0;
    state.waited = 0;
}

void stop_voice(int voice) {
    gxb_audio_stop(voice);
    held[voice].stopped = true;
}

// False only when no voice is free, which passes within 2 ms.
bool take_voice(const JASDsp::TChannel& ch, Channel& state) {
    if (!chip) return true;
    GxbWave wave = {};
    wave.start = state.address;
    wave.length = gxbAdpcmBytes(ch._114);
    wave.skip = gxbAdpcmBytes(state.place);
    if (ch._102) {
        wave.loop_start = gxbAdpcmBytes(ch._110);
        wave.loop_length = wave.length - wave.loop_start;
    }
    state.voice = state.stream ? gxb_audio_start_together(&wave, &state.sound) : gxb_audio_start(&wave, &state.sound);
    state.fresh = true;
    if (state.voice >= 0) {
        Held& its = held[state.voice];
        if (its.wave >= 0) gxbWaveLeave(its.wave);
        its = {state.wave, false};
        if (state.wave >= 0) gxbWaveShare(state.wave);
    }
    return state.voice >= 0;
}

// --- how it sounds --------------------------------------------------------------------------------------------------------------------

u16 capped(u32 volume) { return static_cast<u16>(volume < 0xFFFF ? volume : 0xFFFF); }
u32 loudness(u16 volume) { return static_cast<u32>(static_cast<s16>(volume) < 0 ? -static_cast<s16>(volume) : static_cast<s16>(volume)); }
u32 behind(u32 volume) { return volume * 46341 >> 16; }  // 3 dB less, as in any mix of four speakers into two

BusVolume* buses(JASDsp::TChannel& ch) { return reinterpret_cast<BusVolume*>(reinterpret_cast<u8*>(&ch) + 0x10); }

void set_volumes(JASDsp::TChannel& ch, Channel& state) {
    u32 left = 0, right = 0, send_left = 0, send_right = 0;
    if (ch._58) {  // the mixer pans by itself: pan and depth, 0 to 127 each
        ch._54 = ch._56;
        const u32 x = ch._50 >> 8, y = ch._50 & 0xFF, volume = loudness(ch._56);
        const auto corner = [&](u32 a, u32 b) { return (static_cast<u32>(sine(a) * sine(b)) >> 15) * volume >> 15; };
        left = corner(x ^ 127, y ^ 127) + behind(corner(x ^ 127, y));
        right = corner(x, y ^ 127) + behind(corner(x, y));
        const u32 share = loudness(ch._52);
        send_left = capped(left) * share >> 15, send_right = capped(right) * share >> 15;
    } else {
        BusVolume* bus = buses(ch);
        for (int i = 0; i < kBuses; ++i) {
            bus[i].now = bus[i].target;
            const u32 volume = loudness(bus[i].target);
            switch (bus[i].bus) {
                case kLeft: left += volume; break;
                case kRight: right += volume; break;
                case kBackLeft: left += behind(volume); break;
                case kBackRight: right += behind(volume); break;
                case kLine0: case kLine2: send_left += volume; break;
                case kLine1: case kLine3: send_right += volume; break;
                default: break;
            }
        }
    }
    state.sound.left = capped(left);
    state.sound.right = capped(right);
    state.send_left = capped(send_left);
    state.send_right = capped(send_right);
}

// The game's table has none of these. Whether one of its sequences brings its own, only the real files can tell.
void cuts_low() { GXB_LOG_ONCE("audio: a note with a filter that takes the low notes away. It is played without"); }

void set_filters(const JASDsp::TChannel& ch, Channel& state) {
    u32 hz = 0;
    if (ch.mFilterMode & 0x1F) {
        if (memcmp(state.fir, ch.fir_filter_params, sizeof state.fir)) {
            memcpy(state.fir, ch.fir_filter_params, sizeof state.fir);
            state.fir_hz = static_cast<u16>(gxb::filter::fir8(state.fir));
            if (gxb::filter::fir8_cuts_low(state.fir)) cuts_low();
        }
        hz = state.fir_hz;
    }
    if (ch.mFilterMode & 0x20) {
        if (memcmp(state.iir, ch.iir_filter_params, sizeof state.iir)) {
            memcpy(state.iir, ch.iir_filter_params, sizeof state.iir);
            state.iir_hz = static_cast<u16>(gxb::filter::biquad(state.iir));
            if (gxb::filter::biquad_cuts_low(state.iir)) cuts_low();
        }
        if (state.iir_hz && (!hz || state.iir_hz < hz)) hz = state.iir_hz;
    }
    state.sound.cutoff = static_cast<u16>(hz);
}

// The mixer's soft end: half as loud in each step, until nothing is left. 38 ms from the loudest.
bool fade_out(JASDsp::TChannel& ch) {
    bool silent = true;
    if (ch._58) {
        ch._56 = static_cast<u16>(loudness(ch._54) / 2);
        silent = !ch._56;
    } else {
        for (int i = 0; i < kBuses; ++i) {
            BusVolume& bus = buses(ch)[i];
            bus.target = static_cast<u16>(loudness(bus.now) / 2);
            silent &= !bus.target;
        }
    }
    return silent;
}

// --- a step ------------------------------------------------------------------------------------------------------------------------------

void finish(JASDsp::TChannel& ch, Channel& state) {
    state.playing = false;
    ch.mIsFinished = 1;
    leave_wave(state);
}

// Whether the note's wave is there. If not the note waits, before its first sample. A sound that would come half a second late is
// left out, but a long tone is still worth it.
bool has_wave(JASDsp::TChannel& ch, Channel& state) {
    if (state.address) return true;
    if (state.wave < 0) state.wave = gxbWaveTake(state.key);
    const WaveState found = state.wave >= 0 ? gxbWaveState(state.wave) : state.wave == kWaveNoRoom ? kWaveComing : kWaveBroken;
    if (found == kWaveThere) {
        if (state.waited) gxbWaveWasLate(state.waited);
        state.address = gxbWavePlace(state.wave);
        return true;
    }
    constexpr u32 kTooLate = 200;
    if (found == kWaveBroken || (++state.waited > kTooLate && !ch._102)) {
        gxbWaveMissed();
        finish(ch, state);
    }
    return false;
}

void show_place(JASDsp::TChannel& ch, Channel& state) {
    ch._68 = static_cast<int>(state.place);
    ch._70 = static_cast<int>(ch._118 + gxbAdpcmBytes(state.place));
    ch._74 = state.left - static_cast<s32>(kBlock);
}

void begin(JASDsp::TChannel& ch, Channel& state) {
    ch._8 = 0;
    leave(state);
    leave_wave(state);
    gxbReverbForget(static_cast<int>(&state - channels));
    if (ch._100 != kWaveSource && !set_oscillator(ch)) {
        GXB_LOG_ONCE("audio: a note with an oscillator that doesn't exist. Not played");
        return finish(ch, state);
    }
    if (!wave_is_good(ch)) {
        if (bad_waves < 8) {
            ++bad_waves;
            gxb_log("audio: bad wave, kind %u, at %x, loop %u from %u to %u. Not played", ch._100, static_cast<unsigned>(ch._118), ch._102,
                    static_cast<unsigned>(ch._110), static_cast<unsigned>(ch._114));
        }
        return finish(ch, state);
    }
    if (ch._118 >= kWavePhysical) state.address = ch._118 - kWavePhysical;
    else state.key = gxbWaveFind(ch._118, gxbAdpcmBytes(ch._114));
    state.playing = true;
    state.place = static_cast<u32>(ch._68);
    state.part = 0;
    state.left = static_cast<s32>(ch._114 - state.place);
    show_place(ch, state);
}

// 80 samples on, at the pitch of this step.
void move(JASDsp::TChannel& ch, Channel& state) {
    state.part += static_cast<u32>(ch.mPitch) * gxb::steps::kSamples;
    const u32 samples = state.part >> 12;
    state.part &= 0xFFF;
    state.place += samples;
    state.left -= static_cast<s32>(samples);
    const u32 round = ch._114 - ch._110;
    if (ch._102) {
        if (state.left <= 0) state.left += static_cast<s32>((static_cast<u32>(-state.left) / round + 1) * round);
        if (state.place >= ch._114) state.place = ch._110 + (state.place - ch._114) % round;
    } else if (state.left <= 0) {
        // The voice is at its end too, give or take a millisecond, and stops there by itself.
        if (state.voice >= 0) gxb_audio_finish(state.voice), held[state.voice].stopped = true, state.voice = -1;
        return finish(ch, state);
    }
    show_place(ch, state);
}

void render(JASDsp::TChannel& ch, Channel& state) {
    state.stream = state.marked;
    state.marked = false;
    if (!ch.mIsActive || ch.mIsFinished) {
        leave(state);
        leave_wave(state);
        state.playing = false;
        return;
    }
    if (ch._8) begin(ch, state);
    if (!state.playing) return;

    const bool silent = ch.mForcedStop && fade_out(ch);
    set_volumes(ch, state);
    if (silent) {
        leave(state);
        return finish(ch, state);
    }
    if (ch.mPauseFlag || !ch.mPitch) return state.stream ? stand(state) : leave(state);
    go_on(state);

    if (!has_wave(ch, state)) return;
    set_filters(ch, state);
    state.sound.pitch = ch.mPitch;
    if (state.voice >= 0) gxb_audio_set(state.voice, &state.sound);
    else if (!take_voice(ch, state)) return;  // the note waits where it is
    if (chip && (state.send_left | state.send_right)) {
        gxbReverbSend(static_cast<int>(&state - channels), {state.address, state.place, state.part, ch.mPitch, ch._102 ? ch._110 : 0, ch._114, ch._102 != 0,
                                                            state.send_left, state.send_right, state.sound.cutoff});
    }
    move(ch, state);
}

}  // namespace

bool gxbAudioStart() { return gxb_audio_open(gxbAramBlock(), GXB_MEM_ARAM_BYTES); }

void gxbAudioOpen() {
    make_oscillators();
    chip = gxbAudioStart();
}

void gxbDspRender(unsigned group) {
    if (group == 0) {
        for (int i = 0; i < leaving_count; ++i) stop_voice(leaving[i]);
        leaving_count = 0;
    }
    for (unsigned i = group * 16; i < group * 16 + 16 && i < kChannels; ++i) render(JASDsp::CH_BUF[i], channels[i]);
    if (group == 3 && chip) gxbReverbStep();
}

void gxbDspRest() {
    for (int i = 0; i < GXB_AUDIO_VOICES; ++i) {
        if (held[i].wave < 0 || !held[i].stopped || gxb_audio_resting(i)) continue;
        gxbWaveLeave(held[i].wave);
        held[i] = {};
    }
}

float gxbMasterLevel = 1.0f;
static float quiet = 1.0f;
void gxbDspMixerLevel(float level) {
    gxbMasterLevel = level;
    gxb_audio_master(static_cast<unsigned short>(level * quiet * 4096.0f));
}
void gxbDspQuiet(float part) {
    quiet = part;
    gxbDspMixerLevel(gxbMasterLevel);
}

void gxbDspSetWave(JASDsp::TChannel* channel, const JASWaveInfo& wave, unsigned address, unsigned skip) {
    JASDsp::TChannel& ch = *channel;
    ch._118 = address;
    ch._64 = kBlock;
    ch._100 = wave.mFormat == GXB_ADPCM_FORMAT ? kWaveSource : 0xFFFF;
    ch._11C = wave.mSampleCount;
    ch._102 = static_cast<u16>(wave.mLoopFlags != 0);
    ch._110 = ch._102 ? static_cast<u32>(wave.mSampleLoopStart) : 0;
    ch._114 = static_cast<u32>(ch._102 ? wave.mSampleLoopEnd : wave.mSampleCount);
    ch._104 = wave.mpLastSample;
    ch._106 = wave.mpPenultSample;
    // 1 means "from the loop", which has no rounding to do.
    u32 from = ch._102 && skip == 1 ? ch._110 : gxbWaveSample(skip, wave.mpLastSample);
    if (from >= ch._114) from = 0;  // as the mixer did
    ch._68 = static_cast<int>(from);
}

void gxbDspStream(JASDsp::TChannel* channel) { channels[channel - JASDsp::CH_BUF].marked = true; }

bool gxbDspFollow(JASDsp::TChannel* const* group, int count, unsigned long long next, bool lost, int& ahead) {
    ahead = 0;
    JASDsp::TChannel& ch = *group[0];
    Channel& state = channels[&ch - JASDsp::CH_BUF];
    if (state.voice < 0 || !state.playing || state.hold != Channel::kGoes) return false;
    const unsigned long long now = gxb_time_ns();
    const int bytes = gxb_audio_place(state.voice);
    // If somebody got in between, the two don't belong together.
    if (bytes < 0 || next < now || gxb_time_ns() - now > 500000) return false;

    // `place` is where the wave is when the next step begins. The chip says a block, and moves on 32 of its samples at a time.
    const s32 round = static_cast<s32>(ch._114 - ch._110);
    const u32 step = static_cast<u32>(ch.mPitch) * gxb::steps::kSamples >> 12;
    const s32 ours = static_cast<s32>(state.place) - static_cast<s32>(step * ((next - now) / 1000) / (gxb::steps::kWhole / 1000));
    const s32 wide = static_cast<s32>(kBlock + (ch.mPitch * 22u >> 12));
    ahead = (static_cast<s32>(static_cast<u32>(bytes) / GXB_ADPCM_BLOCK_BYTES * kBlock) - ours) % round;
    if (ahead < -round / 2) ahead += round;
    if (ahead > round / 2) ahead -= round;
    if (ahead < 0) ahead = ahead < -wide ? ahead + wide : 0;

    // At first the chip is as far off as the step in which it began was late. After that only the crystals are, by a few in 10,000, and
    // the place moves smoothly. So a chip that stands still can't hold the stream up.
    constexpr s32 kBegin = 3400, kSmooth = 8;
    if (lost) {
        if (ahead < -kBegin) ahead += round;  // it can only have gone on
    } else {
        const s32 most = state.fresh ? kBegin : kSmooth;
        if (ahead > kBegin || ahead < -kBegin) GXB_LOG_ONCE("audio: the chip isn't where a stream should be");
        ahead = ahead > most ? most : ahead < -most ? -most : ahead;
    }
    state.fresh = false;
    if (!ahead) return true;
    for (int i = 0; i < count; ++i) {
        JASDsp::TChannel& other = *group[i];
        Channel& its = channels[&other - JASDsp::CH_BUF];
        const s32 place = static_cast<s32>(its.place - other._110) + ahead;
        its.place = other._110 + static_cast<u32>((place % round + round) % round);
        its.left = static_cast<s32>(other._114 - its.place);
        show_place(other, its);
    }
    return true;
}

void gxbAudioMissingBank(unsigned bank) {
    static u32 told[8];  // 256 banks
    if (bank >= 256 || told[bank / 32] & 1u << bank % 32) return;
    told[bank / 32] |= 1u << bank % 32;
    gxb_log("audio: bank %u isn't there. Its notes are silent", bank);
}

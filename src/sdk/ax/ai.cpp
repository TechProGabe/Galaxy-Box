// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Wii's audio output woke the audio thread each time it had played a buffer. Here an alarm wakes it once a step, and the
// thread asks the clock how many steps are due (steps.h): an alarm that comes late or not at all changes nothing in the long run.
#include "gxb/clock.h"
#include "gxb/game_audio.h"
#include "gxb/log.h"
#include "sdk/ax/remote.h"
#include "sdk/ax/reverb.h"
#include "sdk/ax/steps.h"
#include "sdk/ax/waves.h"
#include "sdk/thp/player.h"
#include "sdk/thp/sound.h"

#include "JSystem/JAudio2/JASAiCtrl.hpp"
#include "JSystem/JAudio2/JASDriverIF.hpp"
#include <revolution/ai.h>
#include <revolution/os.h>

namespace {

OSAlarm alarm;
AIDCallback wake;
bool alarm_set;
gxb::steps::Clock steps_clock;  // the audio thread's, like all below
unsigned in_frame;

// A line in the log every minute, for whoever has a console: does it keep time, and what does it cost?
struct Minute {
    unsigned steps, rounds, most, lost_ms;
    unsigned long long busy_ns, worst_ns;
} minute;
constexpr unsigned kMinute = 24021;  // steps in 60 s

void on_alarm(OSAlarm*, OSContext*) {
    if (wake) wake();
}

void report() {
    GxbAudioStats voices;
    gxb_audio_stats(&voices);
    gxb_log("[audio] steps=%u rounds=%u most=%u lost_ms=%u step_us=%u round_most_us=%u voices_most=%u refused=%u stuck=%u", minute.steps,
            minute.rounds, minute.most, minute.lost_ms, static_cast<unsigned>(minute.busy_ns / 1000 / minute.steps),
            static_cast<unsigned>(minute.worst_ns / 1000), voices.most_busy, voices.refused, voices.stuck);
    const GxbStreamStats& streams = gxbStreamStats();
    if (streams.rows) {
        gxb_log("[audio] streams: rows=%u dry=%u silent=%u failed=%u row_most_ms=%u", streams.rows, streams.dry, streams.silent, streams.failed,
                streams.worst_ms);
    }
    gxbStreamStatsSeen();
    gxbWavesReport();
    gxbReverbReport();
    minute = {};
}

}  // namespace

GxbVolumes gxbVolumes = {1.0f, 1.0f, 1.0f};

// Ears hear a tenth of the power as half as loud, and the square comes close to that: 50 % is 12 dB less, 10 % is 40 dB less.
void gxb_volume_set(int music, int effects, int remote) {
    const auto factor = [](int percent) {
        const float x = static_cast<float>(percent < 0 ? 0 : percent > 100 ? 100 : percent) / 100.0f;
        return x * x;
    };
    gxbVolumes.music = factor(music);
    gxbVolumes.effects = factor(effects);
    gxbVolumes.remote = factor(remote);
}

void gxbAudioRound() {
    const unsigned long long now = gxb_time_ns();
    unsigned lost;
    const unsigned count = steps_clock.due(now, lost);
    if (!count) return;
    for (unsigned i = 0; i < count; ++i) {
        if (in_frame == 0) {
            JASDriver::updateDac();
            JASDriver::updateDacCallback();
        }
        in_frame = (in_frame + 1) % gxb::steps::kFrame;
        JASDriver::updateDSP();
    }
    gxb_audio_work();
    gxbDspRest();
    gxbWavesWork();
    gxbStreamsFollow(steps_clock.next(), lost != 0);
    gxbReverbLook(lost != 0);
    gxbRemoteWork();
    gxb::thp::poll();
    gxb::thp::sound_round();

    const unsigned long long took = gxb_time_ns() - now;
    minute.steps += count, ++minute.rounds, minute.lost_ms += lost, minute.busy_ns += took;
    if (count > minute.most) minute.most = count;
    if (took > minute.worst_ns) minute.worst_ns = took;
    if (minute.steps >= kMinute) report();
}

extern "C" {

AIDCallback AIRegisterDMACallback(AIDCallback callback) {
    const AIDCallback before = wake;
    wake = callback;
    return before;
}

// On the audio thread, as the clock is its own.
void AIStartDMA() {
    if (!alarm_set) OSCreateAlarm(&alarm);
    alarm_set = true;
    steps_clock.start(gxb_time_ns());
    // Rounded down, so there is never less than one alarm for a step.
    OSSetPeriodicAlarm(&alarm, OSGetTime(), static_cast<OSTime>(gxb_ns_to_os_ticks(gxb::steps::kWhole)), on_alarm);
}

void AIStopDMA() {
    if (alarm_set) OSCancelAlarm(&alarm);
    steps_clock.stop();
}

// The chip mixes and plays by itself: there are no buffers to hand over.
void AIInit(u8*) {}
void AIInitDMA(u32, u32) {}
void AISetDSPSampleRate(u32) {}

}  // extern "C"

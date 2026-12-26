// SPDX-License-Identifier: GPL-3.0-or-later
//
// What DirectSound takes from the system, and the sound units' own registers. For src/hw/ only. src/hw/audio_memory.nolto.cpp.
#pragma once

#include <stdint.h>

namespace gxb::audio {

struct Taken {
    uint32_t objects, object_bytes;          // from the kernel's pool, `new` and the library's own
    uint32_t contiguous, contiguous_bytes;
    uint32_t failed;                         // requests of any kind that got nothing
};
extern Taken taken;

// 1: every request is logged with its result, not only the ones that failed. For the start in the sound test.
extern bool say_all;

// Not 0: the first call of each kind to the chip is logged before it is made, again each time this number changes. The sound test sets its page.
extern uint8_t say_steps;
#define GXB_AUDIO_STEP(what, voice)                          \
    do {                                                     \
        static uint8_t said;                                 \
        if (said != gxb::audio::say_steps) {                 \
            said = gxb::audio::say_steps;                    \
            if (said) gxb_log("audio: " what ", voice %d", voice); \
        }                                                    \
    } while (0)

// One line each: how the sound units were left by whoever ran before, or how they are now. Only reads.
void say_units(const char* when);

// After a crash: silence, and nothing reads our memory any more. A few writes to the units, so for any thread and any level. The chip's interrupt
// stays on, because DirectSound still wants to talk to the chip when the kernel tells it that the console starts again, and would wait for ever.
void rest();

}  // namespace gxb::audio

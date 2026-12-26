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

// The trace, in developer builds and in the sound test: every request with its result, and the first call of each kind to the chip before it is
// made. So a start that never ends says where. Other builds only log requests that fail.
#ifndef GXB_AUDIO_TRACE
#define GXB_AUDIO_TRACE 0
#endif
#if GXB_AUDIO_TRACE
extern bool say_all;
extern uint8_t say_steps;  // not 0: calls are logged, once more each time it changes
void trace_voices();       // no more requests: the voices ask for the same four things 80 times
inline void trace_start() { say_all = true; }
inline void trace_steps(uint8_t number) { say_steps = number; }
#define GXB_AUDIO_STEP(what, voice)                          \
    do {                                                     \
        static uint8_t said;                                 \
        if (said != gxb::audio::say_steps) {                 \
            said = gxb::audio::say_steps;                    \
            if (said) gxb_log("audio: " what ", voice %d", voice); \
        }                                                    \
    } while (0)
#else
constexpr bool say_all = false;
inline void trace_voices() {}
inline void trace_start() {}
inline void trace_steps(uint8_t) {}
#define GXB_AUDIO_STEP(what, voice) static_cast<void>(0)
#endif

// One line each: how the sound units were left by whoever ran before, or how they are now. Only reads.
void say_units(const char* when);

// After a crash: silence, and nothing reads our memory any more. A few writes to the units, so for any thread and any level. The chip's interrupt
// stays on, because DirectSound still wants to talk to the chip when the kernel tells it that the console starts again, and would wait for ever.
void rest();

}  // namespace gxb::audio

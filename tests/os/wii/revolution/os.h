/* SPDX-License-Identifier: GPL-3.0-only
 *
 * What the Wii's own scheduler, as decompiled by Petari, needs to be compiled for this computer. Only the test uses it. */
#pragma once
#include <revolution/os/OSAlarm.h>
#include <revolution/os/OSContext.h>
#include <revolution/os/OSInterrupt.h>
#include <revolution/os/OSMessage.h>
#include <revolution/os/OSMutex.h>
#include <revolution/os/OSThread.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ASSERT(x) ((void)0)
#define NO_INLINE
#define OS_TIMER_CLOCK 60750000
#define OSTicksToSeconds(ticks) ((ticks) / OS_TIMER_CLOCK)
#define OSTicksToMilliseconds(ticks) ((ticks) / (OS_TIMER_CLOCK / 1000))
#define OSTicksToMicroseconds(ticks) (((ticks) * 8) / (OS_TIMER_CLOCK / 125000))
#define OSSecondsToTicks(sec) ((sec) * (s64)OS_TIMER_CLOCK)

typedef void (*OSErrorHandler)(void);
extern u32 __OSFpscrEnableBits;
void __OSUnlockAllMutex(OSThread*);
void __OSPromoteThread(OSThread*, OSPriority);
OSPriority __OSGetEffectivePriority(OSThread*);
void __OSReschedule(void);

#ifdef __cplusplus
}
#endif

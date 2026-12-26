/* SPDX-License-Identifier: GPL-3.0-only
 *
 * How code outside the game's threads reaches them: drive, sound, video, GPU. docs/threads.md says why.
 *
 * On the Wii such code runs in an interrupt: the game's threads stand still, it may wake them, and it may not wait. These
 * functions keep that. No other header, so it can be included next to Petari's headers and next to RXDK's. */
#ifndef GXB_SDK_OS_INTERRUPT_H
#define GXB_SDK_OS_INTERRUPT_H

#ifdef __cplusplus
extern "C" {
#endif

/* The calling thread becomes the game's main thread, at priority 16. Call it right before the game starts. The first OS
 * call does it too, but that could come from the wrong thread. */
void gxb_os_init(void);

/* Runs fn(arg) as an interrupt, on the calling thread, which may be any but must be able to wait. No game thread runs
 * meanwhile. fn may use every OS call that doesn't wait: OSSendMessage and OSReceiveMessage with OS_MESSAGE_NOBLOCK,
 * OSWakeupThread, OSResumeThread, alarms. It must be short, and must not read files or wait for the GPU. */
void gxb_os_interrupt(void (*fn)(void*), void* arg);

/* The same from where nothing may wait, such as Direct3D's vertical blank callback: connect once, on a normal thread, then
 * raise as often as needed. fn runs on the interrupt thread a moment later; raised twice before that, it runs once, so
 * let it look at a count. Raising needs an IRQL of DISPATCH_LEVEL or lower. */
int gxb_os_line_connect(void (*fn)(void*), void* arg);
void gxb_os_line_raise(int line);

/* The stacks we allocate, for the memory report: 0 and the line's name, size and most bytes ever used, or -1 past the last.
 * Threads that have ended aren't listed. */
int gxb_os_stack(unsigned index, const char** id, unsigned* size, unsigned* peak);

#ifdef __cplusplus
}
#endif

#endif

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Time, CPU speed, code repair and floating-point modes (card S02). Why it works this way: docs/boot-safety.md.
 *
 * Written so that both Petari's headers and RXDK's can stand next to it: no other header, no fixed-width type names. */
#ifndef GXB_CLOCK_H
#define GXB_CLOCK_H

#ifdef __cplusplus
extern "C" {
#endif

/* Any function like printf that writes one line, such as the log's. It is called on the thread that made the call. */
typedef void (*GxbLog)(const char* format, ...);

/* Code that may run in an interrupt has to leave the x87 and SSE registers alone: the kernel doesn't save them there. */
#if defined(__i386__) && defined(__clang__)
#define GXB_INTEGER_ONLY __attribute__((target("general-regs-only")))
#else
#define GXB_INTEGER_ONLY
#endif

/* --- time ---------------------------------------------------------------------------------------- */

/* Nanoseconds since some moment before the program started. The only clock. Never goes back, doesn't follow the CPU's speed.
 * Any thread, any IRQL, and before main. Each call reads a chipset port, about a microsecond with interrupts off (boot.log
 * has the measured cost), so code that asks many times a frame should ask once and keep the answer. */
unsigned long long gxb_time_ns(void);

/* The Wii's OSGetTime unit: a quarter of its 243 MHz bus clock. 1 second is 60,750,000 ticks, 4000 ns are 243.
 * Both ways are exact for any 64-bit value: rounding never adds up, however long the console has been on. */
#define GXB_OS_TICKS_PER_SECOND 60750000u

GXB_INTEGER_ONLY static inline unsigned long long gxb_ns_to_os_ticks(unsigned long long ns) {
    unsigned long long whole = ns / 4000u;
    return whole * 243u + (unsigned int)(ns - whole * 4000u) * 243u / 4000u;
}

/* Rounds up, so an alarm set for this moment is never early, and going there and back gives the same tick. */
GXB_INTEGER_ONLY static inline unsigned long long gxb_os_ticks_to_ns(unsigned long long ticks) {
    unsigned long long whole = ticks / 243u;
    return whole * 4000u + ((unsigned int)(ticks - whole * 243u) * 4000u + 242u) / 243u;
}

/* OSGetTime without its starting date, which S04 adds. OSGetTick is the low 32 bits; they wrap every 70.7 seconds. */
GXB_INTEGER_ONLY static inline unsigned long long gxb_os_ticks(void) {
    return gxb_ns_to_os_ticks(gxb_time_ns());
}

/* --- boot, only on the Xbox ---------------------------------------------------------------------- */

typedef struct GxbSpeed {
    unsigned int cpu_khz;     /* measured against the clock */
    unsigned int cpu_set_khz; /* what the chipset and CPU are set to; 0 if the CPU's multiplier isn't known */
    unsigned int bus_khz;     /* what the chipset is set to; stock is 133,333 */
} GxbSpeed;

/* Compares the program's code with the file it was loaded from and undoes what a BIOS changed. Call it before the USB and
 * graphics libraries start. Takes 72 KB while it runs. Logs every change it finds. */
enum GxbCode {
    GXB_CODE_SAME,      /* nothing was changed */
    GXB_CODE_REPAIRED,  /* changes were found and undone */
    GXB_CODE_CHANGED,   /* changes are still there: too many to be a BIOS patch, or a write had no effect */
    GXB_CODE_UNCHECKED  /* no answer: the file couldn't be read or is another build */
};
int gxb_code_repair(GxbLog log);

/* Logs the clock's rate and cost, and measures the CPU. About 15 ms. Call it after gxb_code_repair. The speeds are to show
 * and to log. Nothing may depend on them. */
void gxb_clock_start(GxbLog log, GxbSpeed* speed);

/* The display check. Hand gxb_clock_vblank to the vertical blank interrupt with the count of blanks so far, and call
 * gxb_clock_check_display once a frame on the main thread, with the mode's refresh rate (50 or 60), until it stops
 * answering GXB_CLOCK_CHECKING: 3 seconds, or 6 if the clock was wrong. After that it does nothing and may go on being called. */
enum GxbClock {
    GXB_CLOCK_CHECKING,
    GXB_CLOCK_AGREES,
    GXB_CLOCK_CORRECTED, /* the clock was wrong and now follows the display */
    GXB_CLOCK_UNDONE,    /* a correction didn't help, so it was taken back */
    GXB_CLOCK_UNKNOWN    /* nothing to compare with, or too far off to believe: the clock was left as it is */
};
void gxb_clock_vblank(unsigned int count);
int gxb_clock_check_display(unsigned int refresh_hz, GxbLog log);

/* For testing on a console, only in debug builds. The first makes the clock run at `percent` of its speed; the second
 * changes code in two places the way two known BIOSes do. gxb_clock_check_display and gxb_code_repair should notice. */
void gxb_clock_test_skew(unsigned int percent);
void gxb_code_test_patch(GxbLog log);

/* --- floating point ------------------------------------------------------------------------------ */

#if defined(__i386__) || defined(__x86_64__)
#define GXB_X87_MODE 0x027Fu   /* round to nearest, 53-bit results like the Wii's double, no exceptions */
#define GXB_SSE_MODE 0x1F80u   /* round to nearest, denormals kept, no exceptions */

/* Both are per thread. Call it first in main and first in every thread, before the thread's own function runs (S04's
 * start routine, the sound thread, anything made with CreateThread). Not in interrupts: they may not use floating point. */
static inline void gxb_float_mode_set(void) {
    unsigned short x87 = GXB_X87_MODE;
    unsigned int sse = GXB_SSE_MODE;
    __asm__ volatile("fldcw %0\n\tldmxcsr %1" : : "m"(x87), "m"(sse));
}

/* 1 if this thread still has those modes. For after library calls that might change them. */
static inline int gxb_float_mode_ok(void) {
    unsigned short x87;
    unsigned int sse;
    __asm__ volatile("fnstcw %0\n\tstmxcsr %1" : "=m"(x87), "=m"(sse));
    /* Left out: x87 bits without a meaning, and SSE's six flags for what has happened so far. */
    return (x87 & 0x0F3Fu) == (GXB_X87_MODE & 0x0F3Fu) && (sse & 0xFFC0u) == GXB_SSE_MODE;
}
#endif

#ifdef __cplusplus
}
#endif

#endif

// boot.log. Works from C and C++, in game code too, so it uses only built-in types. Implemented by src/hw/log.cpp on the
// console and src/host/log.cpp in the host build.
//
// Any thread, any IRQL, interrupts off: a line goes into a buffer in memory and nothing waits. No heap, no FPU, about 400
// bytes of stack. Formats: d i u x X c s p f % with flags, width, precision and h l ll z. Not e, g, n or wide text.
// A line longer than 253 characters, time included, is cut and ends in "...".
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Opens E:\UDATA\<title id>\boot.log, keeping the last one as boot_prev.log and older ones as
// boot_2.log to boot_8.log. Without a writable E: it is D:\boot.log.
// Returns 0 if neither works; lines then stay in memory.
int gxb_log_open(void);

// Until gxb_log_start_writer(), a line is on the disk when this returns: whatever freezes a boot is right after the last
// line. From then on a low-priority thread writes, at most two seconds later, and a frame never waits for the disk.
void gxb_log(const char* format, ...) __attribute__((format(printf, 1, 2)));
void gxb_log_start_writer(void);

// Same as gxb_log, and repeated at the top of crash.log and hang.log. For the few lines every report needs: pack version,
// CPU speed, video mode. 512 bytes in all.
void gxb_log_fact(const char* format, ...) __attribute__((format(printf, 1, 2)));

// Writes everything out before it returns. Not at raised IRQL. For leaving the program.
void gxb_log_flush(void);

// Logs `text` the first time only. For stubs: GXB_LOG_ONCE("stub: DVDOpen"); costs one byte and a compare.
void gxb_log_once(unsigned char* seen, const char* text);
#define GXB_LOG_ONCE(text)                            \
    do {                                              \
        static unsigned char gxb_seen;                \
        if (!gxb_seen) gxb_log_once(&gxb_seen, text); \
    } while (0)

#ifdef __cplusplus
}
#endif

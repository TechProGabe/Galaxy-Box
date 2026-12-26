// SPDX-License-Identifier: GPL-3.0-only
//
// gxb/video.h in the host build, which has no screen: a 480p display at 59.94 Hz that shows nothing, by the clock.
#ifdef GXB_HOST
#include <revolution/os.h>

#include "gxb/clock.h"
#include "gxb/video.h"

namespace {

GxbVideo video = {640, 480, 60, 1, 0};
OSAlarm alarm;
void (*on_blank)(int);
int on_blank_arg;

void tick(OSAlarm*, OSContext*) { on_blank(on_blank_arg); }

}  // namespace

extern "C" {

const GxbVideo* gxb_video(void) { return &video; }

unsigned gxb_video_blanks(void) { return static_cast<unsigned>(gxb_time_ns() * 3 / 50050000u); }

void gxb_video_on_blank(void (*fn)(int), int arg) {
    on_blank = fn;
    on_blank_arg = arg;
    OSCreateAlarm(&alarm);
    const OSTime period = static_cast<OSTime>(gxb_ns_to_os_ticks(50050000u / 3));
    OSSetPeriodicAlarm(&alarm, OSGetTime() + period, period, tick);
}

void gxb_video_place(int, int) {}
GxbVideoArea gxb_video_area(void) { return {0, 12, 640, 456}; }
void gxb_video_adjust(int, int, int, int) {}
void gxb_video_borders(void) {}
void gxb_video_black(void) {}
void gxb_video_next(void) {}
unsigned gxb_video_gpu_wait_us(void) { return 0; }
void gxb_video_shown(unsigned blanks[4]) { blanks[0] = blanks[1] = blanks[2] = blanks[3] = 0; }

}  // extern "C"
#endif

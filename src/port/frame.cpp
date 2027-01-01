// SPDX-License-Identifier: GPL-3.0-only
//
// Frame pacing (S08). gxb/frame.h says what each call is for, gxb/frame_core.h decides how many steps.
//
// All of it runs on the game's main thread. Every wait here ends in OSSleepThread or OSSleepTicks, because a thread that waits
// in the kernel keeps the CPU by the Wii's rules (docs/threads.md), and then the worker that builds a scene never runs.
#include "gxb/frame.h"

#include <stdint.h>

#include "gxb/clock.h"
#include "gxb/frame_core.h"
#include "gxb/log.h"
#include "gxb/video.h"
#include "gxb/watchdog.h"

extern "C" {
void OSSleepTicks(long long ticks);
void VIWaitForRetrace(void);
unsigned long VIGetRetraceCount(void);
void GXCopyDisp(void* dest, unsigned char clear);
void GXSetDrawDone(void);
void GXWaitDrawDone(void);
}

namespace {

constexpr int kLeast = 2;  // D-08: 30 pictures a second
constexpr uint64_t kReport = 10000000000ull;
constexpr uint64_t kFast = 200000000;  // ns of steps for each picture while the game runs fast. Long beside a picture, which is only black then
constexpr int kMostFast = 60;  // steps in it. No console gets much further, and what the game notes for the next picture stays short everywhere
constexpr long long kRest = GXB_OS_TICKS_PER_SECOND / 2000;

struct Report {
    uint32_t pictures, steps, many;  // many: pictures with more steps than usual
    uint32_t slowest_us;
    uint64_t gpu_us, blank_us;
};

struct Frames {
    gxb::core::Pacer pacer;
    Report report;
    uint64_t reported, started;  // when the last report was, and when this picture started
    uint64_t lost_ns;
    uint32_t start_blank;
    int steps, last_steps;
    bool running, shown, marked;  // marked: the GPU has a mark after the last picture
    bool rested;                  // since this picture started, the other threads had the CPU
    bool held;
    bool fast, burst;       // the game runs fast; this picture's steps do, or did until one of them ended it
    uint64_t steps_from;
    int burst_steps;
    bool picture_next;      // the step that runs is the last before the picture
    bool stepping;          // the picture is finished, and the steps run
    bool drawn_over;        // one of them drew into it
};
Frames frames;
uint32_t pictures;  // all of them
void (*between)(), (*after_step)();
void (*before_show[GXB_SHOW_PLACES])();

uint32_t blanks() { return static_cast<uint32_t>(VIGetRetraceCount()); }
void wait_blank() {
    frames.rested = true;
    VIWaitForRetrace();
}
uint32_t to_us(uint64_t ns) { return static_cast<uint32_t>(ns / 1000); }

void write_report(uint64_t now) {
    Report& r = frames.report;
    unsigned shown[4];
    gxb_video_shown(shown);
    const uint64_t lost = frames.pacer.lost_ns();
    const uint32_t tenths = static_cast<uint32_t>((now - frames.reported) / 100000000u);
    // "undrawn" are the doubled steps: another one followed before the next picture.
    // One line of the log holds 256 bytes with the time.
    gxb_log("frame: %u.%u s, %u pictures, %u steps (%u undrawn), %u late, %u ms lost, slowest %u.%u ms, waited %u ms for GPU, "
            "%u ms for blank, stood 1-4 blanks: %u %u %u %u",
            static_cast<unsigned>(tenths / 10), static_cast<unsigned>(tenths % 10), static_cast<unsigned>(r.pictures),
            static_cast<unsigned>(r.steps), static_cast<unsigned>(r.steps > r.pictures ? r.steps - r.pictures : 0), static_cast<unsigned>(r.many),
            static_cast<unsigned>((lost - frames.lost_ns) / 1000000u), static_cast<unsigned>(r.slowest_us / 1000),
            static_cast<unsigned>(r.slowest_us / 100 % 10), static_cast<unsigned>(r.gpu_us / 1000), static_cast<unsigned>(r.blank_us / 1000),
            shown[0], shown[1], shown[2], shown[3]);
    r = Report();
    frames.lost_ns = lost;
    frames.reported = now;
}

}  // namespace

extern "C" {

void gxb_frame_start(void) {
    frames = Frames();
    frames.pacer.set_least(kLeast);
    gxb_watchdog_loading(1);  // until the first picture
}

int gxb_frame_steps(void) {
    Frames& f = frames;
    if (f.marked) GXWaitDrawDone();
    GXSetDrawDone();
    f.marked = true;
    if (!f.running) {
        f.running = true;
        f.started = f.reported = gxb_time_ns();
        f.pacer.start(f.started, f.pacer.least());
        f.start_blank = blanks();
        f.steps = f.pacer.least();
    }
    f.last_steps = f.held ? 0 : f.steps;
    f.burst = f.picture_next = f.drawn_over = false;
    f.stepping = f.last_steps > 0;
    f.burst_steps = f.last_steps;
    if (f.fast) {
        if (f.last_steps == 1) f.last_steps = 2;  // the last step is a drawn one, and then the picture follows
        f.steps_from = gxb_time_ns();
    }
    f.report.steps += static_cast<uint32_t>(f.last_steps);
    if (f.last_steps > f.pacer.least()) ++f.report.many;
    return f.last_steps;
}

int gxb_frame_left(int left) {
    Frames& f = frames;
    if (after_step) after_step();
    if (f.picture_next) {
        if (!f.burst) f.report.steps -= static_cast<uint32_t>(left - 1), f.last_steps -= left - 1;
        return 0;
    }
    if (left == 1 || !(f.fast || f.burst)) return left - 1;
    // `left` counts nothing here: 2 is an undrawn step, 1 the drawn one before the picture
    if (f.burst) ++f.report.steps;
    f.burst = true;
    return f.fast && ++f.burst_steps < kMostFast && gxb_time_ns() - f.steps_from < kFast ? 2 : 1;
}

void gxb_frame_fast(int on) {
    frames.fast = on != 0;
    if (on) frames.steps_from = gxb_time_ns();
}
void gxb_frame_drawn_over(void) { frames.drawn_over = frames.drawn_over || frames.stepping; }
void gxb_frame_picture_next(void) {
    frames.picture_next = true;
    gxb_frame_step(1);  // and so a drawn one: what it put off so far is made up for as in any other
}
void gxb_frame_after_step(void (*fn)(void)) { after_step = fn; }

int gxb_frame_last_steps(void) { return frames.last_steps; }
int gxb_frame_due_steps(void) { return frames.steps; }
void gxb_frame_hold(int on) { frames.held = on != 0; }
int gxb_frame_held(void) { return frames.held; }
unsigned gxb_frame_pictures(void) { return pictures; }

void gxb_frame_show(void* xfb) {
    Frames& f = frames;
    f.stepping = false;
    if (f.drawn_over) return;
    // The flip comes with the first blank after the GPU gets here. Asked for too early, a quick picture between slower ones would
    // come a blank too soon.
    const uint32_t hold = static_cast<uint32_t>(f.pacer.least() - 1);
    if (blanks() - f.start_blank < hold) {
        const uint64_t from = gxb_time_ns();
        do wait_blank();
        while (blanks() - f.start_blank < hold);
        f.report.blank_us += to_us(gxb_time_ns() - from);
    }
    for (void (*const fn)() : before_show) {
        if (fn) fn();
    }
    gxb_video_next();
    GXCopyDisp(xfb, 0);  // the driver flips, and tells the watchdog
    ++f.report.pictures, ++pictures;
    f.report.gpu_us += gxb_video_gpu_wait_us();
    if (!f.shown) {
        f.shown = true;
        gxb_watchdog_loading(0);
        gxb_log("frame: the game's first picture");
    }
}

void gxb_frame_between(void (*fn)(void)) { between = fn; }
void gxb_frame_before_show(int place, void (*fn)(void)) { before_show[place] = fn; }

void gxb_frame_wait(void) {
    if (between && !frames.held) between();  // a long stay in there counts as a pause: the pacer starts no burst after it
    Frames& f = frames;
    const uint64_t from = gxb_time_ns();
    uint64_t now = from;
    while (!f.pacer.due(now, blanks() - f.start_blank)) {
        wait_blank();
        now = gxb_time_ns();
    }
    // Late, and never waited for anything. The files being loaded, and the scene being built, need some time all the same.
    if (!f.rested) {
        gxb_frame_rest();
        now = gxb_time_ns();
    }
    f.rested = false;
    // Everything about the next picture uses this one reading.
    f.steps = f.pacer.take(now);
    f.start_blank = blanks();
    f.report.blank_us += to_us(now - from);
    const uint32_t took = to_us(now - f.started);
    if (took > f.report.slowest_us) f.report.slowest_us = took;
    f.started = now;
    if (now - f.reported >= kReport) write_report(now);
}

void gxb_frame_rest(void) {
    frames.rested = true;
    OSSleepTicks(kRest);
}

void gxb_frame_set_least_steps(int steps) { frames.pacer.set_least(steps); }

}  // extern "C"

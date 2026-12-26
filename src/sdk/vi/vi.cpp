// SPDX-License-Identifier: GPL-3.0-only
//
// The Wii's video interface as the game sees it (S08): the retrace count, its callbacks, and settings that take effect at the
// next retrace after a VIFlush. The picture itself goes from GXCopyDisp to the driver, so a frame buffer here is just an
// address that comes back.
//
// Direct3D's interrupt counts blanks and raises a line (docs/threads.md). The line runs with interrupts off, so what it shares
// with the threads needs no more than OSDisableInterrupts. If it comes late, the count catches up in one go and the callbacks
// run once: JUTVideo divides by the time between two calls.
//
// Checked against a model of Petari's vi.c in tests/video/. Memory: under 100 bytes of statics.
#include <revolution/os.h>
#include <revolution/vi.h>

#include "gxb/log.h"
#include "gxb/video.h"
#include "sdk/os/interrupt.h"

namespace {

struct Settings {
    void* buffer;
    BOOL black;
};

struct Video {
    bool ready;
    u32 blanks;               // of the screen, when the line last ran
    volatile u32 retraces;
    Settings wanted;          // set, but not flushed
    Settings flushed;         // takes effect at the next retrace
    Settings now;
    bool flush;
    BOOL dimming;
    VIRetraceCallback pre, post;
    OSThreadQueue waiting;
    OSThread* main;           // the one thread that may call Direct3D
};
Video vi;

void on_retrace(void*) {
    const u32 blanks = gxb_video_blanks(), passed = blanks - vi.blanks;
    if (passed == 0) return;
    vi.blanks = blanks;
    vi.retraces = vi.retraces + passed;
    if (vi.pre) vi.pre(vi.retraces);
    if (vi.flush) {
        vi.flush = false;
        vi.now = vi.flushed;
    }
    if (vi.post) vi.post(vi.retraces);
    OSWakeupThread(&vi.waiting);
}

class NoInterrupts {
public:
    NoInterrupts() : enabled_(OSDisableInterrupts()) {}
    ~NoInterrupts() { OSRestoreInterrupts(enabled_); }

private:
    BOOL enabled_;
};

VIRetraceCallback exchange(VIRetraceCallback& slot, VIRetraceCallback next) {
    NoInterrupts off;
    const VIRetraceCallback old = slot;
    slot = next;
    return old;
}

}  // namespace

extern "C" {

void VIInit(void) {
    if (vi.ready) return;
    vi.ready = true;
    vi.main = OSGetCurrentThread();
    vi.dimming = TRUE;
    vi.wanted.black = vi.flushed.black = vi.now.black = TRUE;
    OSInitThreadQueue(&vi.waiting);
    vi.blanks = gxb_video_blanks();
    gxb_video_on_blank(gxb_os_line_raise, gxb_os_line_connect(on_retrace, nullptr));
}

// The mode is chosen before the game starts, from the dashboard's settings. What is left is the size of the game's picture.
void VIConfigure(const GXRenderModeObj* mode) { gxb_video_place(mode->fbWidth, mode->efbHeight); }

void VIFlush(void) {
    NoInterrupts off;
    vi.flushed = vi.wanted;
    vi.flush = true;
}

void VIWaitForRetrace(void) {
    VIInit();  // without it nobody would ever wake us
    bool black;
    {
        NoInterrupts off;
        const u32 count = vi.retraces;
        do OSSleepThread(&vi.waiting);
        while (count == vi.retraces);
        black = vi.now.black && OSGetCurrentThread() == vi.main;
    }
    // Only the end of the game gets here with black on: it blackens the screen and waits once. Before the first picture this
    // does nothing, so the loading screen stays.
    if (black) gxb_video_black();
}

void VISetNextFrameBuffer(void* buffer) { vi.wanted.buffer = buffer; }
void* VIGetNextFrameBuffer(void) { return vi.flushed.buffer; }
void* VIGetCurrentFrameBuffer(void) { return vi.now.buffer; }
void VISetBlack(BOOL black) { vi.wanted.black = black; }

u32 VIGetRetraceCount(void) { return vi.retraces; }
VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback callback) { return exchange(vi.pre, callback); }
VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback callback) { return exchange(vi.post, callback); }

// Always NTSC: the game is the American one, and its steps are timed by the clock and not by the screen, so 50 Hz is no
// business of the game's.
u32 VIGetTvFormat(void) { return VI_NTSC; }
u32 VIGetDTVStatus(void) { return gxb_video()->progressive ? 1 : 0; }

// The Wii dims the picture after five minutes without input. The Xbox doesn't, and the game must not think it happened: it
// would turn the sound down.
BOOL VIEnableDimming(BOOL enable) {
    NoInterrupts off;
    const BOOL old = vi.dimming;
    vi.dimming = enable;
    return old;
}
u32 VIGetDimmingCount(void) { return 18000; }

// A filter in the Wii's composite output. The Xbox's video chip has its own, set from the dashboard's mode.
void VISetTrapFilter(VIBool) {}

}  // extern "C"

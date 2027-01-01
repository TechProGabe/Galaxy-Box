// tests/video/run.py: a screen, a GPU, a clock and an operating system in virtual time, and on them first src/sdk/vi/vi.cpp next to
// a model, then the game's own main loop.
#include <Game/System/DrawSyncManager.hpp>
#include <Game/System/MainLoopFramework.hpp>
#include <Game/Util/BothDirList.hpp>
#include <Game/Util/SchedulerUtil.hpp>
#include <JSystem/JUtility/JUTAssert.hpp>
#include <JSystem/JUtility/JUTConsole.hpp>
#include <JSystem/JUtility/JUTDirectPrint.hpp>
#include <JSystem/JUtility/JUTVideo.hpp>
#include <JSystem/JUtility/JUTXfb.hpp>
#include <revolution.h>

#include "gxb/frame.h"
#include "gxb/video.h"
#include "sdk/os/interrupt.h"

extern "C" {
int printf(const char*, ...);
int vprintf(const char*, __builtin_va_list);
void exit(int);
}

namespace {

typedef unsigned long long Ns;
const Ns kMs = 1000000;
int checks;

void check(bool ok, const char* format, ...) {
    ++checks;
    if (ok) return;
    __builtin_va_list args;
    __builtin_va_start(args, format);
    vprintf(format, args);
    printf("\n");
    exit(1);
}

u32 random_state = 777;
u32 random_upto(u32 most) {
    random_state = random_state * 1664525u + 1013904223u;
    return (random_state >> 8 & 0xFFFFFF) % (most + 1);
}

// --- the world -----------------------------------------------------------------------------------
struct World {
    Ns now;
    double field_ns;
    unsigned blanks;
    Ns next_blank;
    void (*on_blank)(int);
    int on_blank_arg;
    void (*line)(void*);
    bool raised;
    Ns line_late;          // the interrupt thread gets to the line this much after the blank
    Ns line_at;
    bool interrupts;       // on

    // The GPU: at most one picture is waiting for its flip while another is drawn
    Ns gpu_work;           // for each picture
    Ns gpu_free;           // when it can start the next picture: there are two buffers, so after the flip
    Ns done;               // when the last picture given to it is drawn
    Ns previous_done;      // ... and the one before
    Ns mark;               // GXSetDrawDone
    Ns flips[3];           // when pictures become due to be shown; 0: none
    unsigned pictures, shown, shown_for[8], last_flip, black_calls, next_calls;
    bool kicked;
    unsigned sleeps;
};
World w;

void run_line() {
    if (!w.raised || !w.interrupts || w.now < w.line_at) return;
    w.raised = false;
    w.interrupts = false;
    w.line(nullptr);
    w.interrupts = true;
}

// Time only passes here. Blanks and the line come at their own moments.
void pass(Ns ns) {
    const Ns end = w.now + ns;
    for (;;) {
        run_line();
        Ns next = w.next_blank;
        if (w.raised && w.interrupts && w.line_at < next) next = w.line_at;
        if (next > end) break;
        w.now = next > w.now ? next : w.now;
        if (w.now < w.next_blank) continue;
        w.next_blank = (Ns)((w.blanks + 2) * w.field_ns);
        ++w.blanks;
        for (Ns& flip : w.flips) {
            if (!flip || flip > w.now) continue;
            flip = 0;
            ++w.shown;
            const unsigned fields = w.blanks - w.last_flip;
            ++w.shown_for[fields < 7 ? fields : 7];
            w.last_flip = w.blanks;
            break;
        }
        if (w.on_blank) w.on_blank(w.on_blank_arg);
    }
    w.now = end;
    run_line();
}

Ns next_blank_after(Ns time) {
    unsigned n = (unsigned)(time / w.field_ns);
    while ((Ns)(n * w.field_ns) < time) ++n;
    return (Ns)(n * w.field_ns);
}

void reset_world(double field_ns) {
    void (*const line)(void*) = w.line;
    void (*const on_blank)(int) = w.on_blank;
    const int arg = w.on_blank_arg;
    const Ns now = w.now;
    w = World();
    w.line = line, w.on_blank = on_blank, w.on_blank_arg = arg;
    w.field_ns = field_ns;
    w.interrupts = true;
    // The clock and the count go on, on a blank of the new screen
    w.now = next_blank_after(now + kMs) + 1;
    w.blanks = (unsigned)(w.now / field_ns);
    w.next_blank = (Ns)((w.blanks + 1) * field_ns);
    w.last_flip = w.blanks;
}

const GxbVideo video = {640, 480, 60, 1, 0};
int placed_width, placed_height, loading;

}  // namespace

// --- what the code under test calls ----------------------------------------------------------------
extern "C" {

unsigned long long gxb_time_ns(void) { return w.now; }
void gxb_log(const char* format, ...) {
    static int lines;
    if (++lines > 3) return;   // a sample
    __builtin_va_list args;
    __builtin_va_start(args, format);
    printf("    ");
    vprintf(format, args);
    printf("\n");
}
void gxb_watchdog_loading(int on) { loading += on ? 1 : -1; }

const GxbVideo* gxb_video(void) { return &video; }
unsigned gxb_video_blanks(void) { return w.blanks; }
void gxb_video_on_blank(void (*fn)(int), int arg) { w.on_blank = fn, w.on_blank_arg = arg; }
void gxb_video_place(int width, int height) { placed_width = width, placed_height = height; }
void gxb_video_black(void) { ++w.black_calls; }
void gxb_video_next(void) { ++w.next_calls; }
unsigned gxb_video_gpu_wait_us(void) { return 0; }
void gxb_video_shown(unsigned blanks[4]) { blanks[0] = blanks[1] = blanks[2] = blanks[3] = 0; }

int gxb_os_line_connect(void (*fn)(void*), void*) {
    check(!w.line, "a second line");
    w.line = fn;
    return 3;
}
void gxb_os_line_raise(int line) {
    check(line == 3, "line %d", line);
    if (!w.raised) w.line_at = w.now + w.line_late;
    w.raised = true;
}

static OSThread main_thread, other_thread, *thread = &main_thread;
OSThread* OSGetCurrentThread(void) { return thread; }
void OSInitThreadQueue(OSThreadQueue* queue) { queue->head = queue->tail = nullptr; }
BOOL OSDisableInterrupts(void) {
    const BOOL old = w.interrupts;
    w.interrupts = false;
    return old;
}
BOOL OSRestoreInterrupts(BOOL on) {
    const BOOL old = w.interrupts;
    w.interrupts = on != 0;
    run_line();
    return old;
}
void OSSleepThread(OSThreadQueue* queue) {
    const bool interrupts = w.interrupts;
    ++w.sleeps;
    w.interrupts = true;
    queue->head = thread;
    for (int i = 0; queue->head; ++i) {
        check(i < 1000, "nobody wakes a thread");
        pass(kMs);
    }
    w.interrupts = interrupts;
}
void OSWakeupThread(OSThreadQueue* queue) { queue->head = nullptr; }
void OSSleepTicks(OSTime ticks) {
    ++w.sleeps;
    pass((Ns)ticks * 4000 / 243);
}
OSTime OSGetTime(void) { return (OSTime)(w.now / 4000 * 243 + w.now % 4000 * 243 / 4000); }
OSTick OSGetTick(void) { return (OSTick)OSGetTime(); }

// The queue JUTVideo's callback sends to. It has room for one message.
void OSInitMessageQueue(OSMessageQueue* queue, OSMessage* messages, s32 count) {
    queue->msgArray = messages, queue->msgCount = count, queue->firstIndex = queue->usedCount = 0;
}
BOOL OSSendMessage(OSMessageQueue* queue, OSMessage message, s32) {
    if (queue->usedCount == queue->msgCount) return FALSE;
    queue->msgArray[0] = message;
    queue->usedCount = 1;
    return TRUE;
}
BOOL OSReceiveMessage(OSMessageQueue* queue, OSMessage* message, s32 flags) {
    while (queue->usedCount == 0) {
        if (flags == OS_MESSAGE_NOBLOCK) return FALSE;
        pass(kMs);
    }
    *message = queue->msgArray[0];
    queue->usedCount = 0;
    return TRUE;
}
}

// --- the GPU ---
extern "C" {
void GXFlush(void) {
    if (w.kicked) return;
    w.kicked = true;
    w.previous_done = w.done;
    w.done = (w.now > w.gpu_free ? w.now : w.gpu_free) + w.gpu_work;
}
void GXSetDrawDone(void) { w.mark = w.done; }
void GXWaitDrawDone(void) {
    while (w.now < w.mark) gxb_frame_rest();
}
void GXDrawDone(void) {
    while (w.now < w.done) gxb_frame_rest();
}
// As src/nv2a/driver.cpp: the flip is queued behind the drawing, then the picture before must be done.
void GXCopyDisp(void* xfb, GXBool) {
    check(xfb != nullptr, "a picture without a place");
    check(w.next_calls == w.pictures + 1, "gxb_video_next");
    GXFlush();
    w.kicked = false;
    ++w.pictures;
    const Ns ready = w.done > w.now ? w.done : w.now;
    const Ns flip = next_blank_after(ready);
    for (Ns& slot : w.flips) {
        if (slot) continue;
        slot = flip;
        break;
    }
    w.gpu_free = flip;
    while (w.now < w.previous_done) gxb_frame_rest();
}
}

// --- the parts of the game that stay out ---
JUTConsoleManager* JUTConsoleManager::sManager;
void JUTConsoleManager::draw() const {}
static double print_memory[64];
JUTDirectPrint* JUTDirectPrint::sDirectPrint = (JUTDirectPrint*)print_memory;
void JUTDirectPrint::changeFrameBuffer(void*, u16, u16) {}
void JUTAssertion::flushMessage() {}
void JUTAssertion::flushMessage_dbPrint() {}
DrawSyncManager* DrawSyncManager::sInstance;
void DrawSyncManager::prepareReset() {}
void DrawSyncManager::resetIfAborted() {}
void DrawSyncManager::clearFifo() {}
namespace MR {
    BothDirPtrLink::BothDirPtrLink(void*) {}
    BothDirPtrLink::~BothDirPtrLink() {}
    BothDirPtrList::BothDirPtrList(bool) { mHead = nullptr; }
    bool BothDirPtrList::append(BothDirPtrLink*) { return true; }
    bool BothDirPtrList::remove(BothDirPtrLink*) { return true; }
    ProhibitSchedulerAndInterrupts::ProhibitSchedulerAndInterrupts(bool) {}
    ProhibitSchedulerAndInterrupts::~ProhibitSchedulerAndInterrupts() {}
};  // namespace MR

// The loop itself is the game's, cut out of GameSystem.cpp by run.py. draw, update and calcAnim only take time.
struct Load {
    Ns draw, step, capture;
    Ns (*extra)(unsigned step);
};
struct ObjHolder {
    unsigned captures;
    void captureIfAllowForScreenPreserver();
};
class GameSystem {
public:
    void frameLoop();
    void draw();
    void update();
    void calcAnim();
    void check_undrawn();
    ObjHolder* mObjHolder;
    Load load;
    unsigned draws, updates, calcs, since_draw, most_since_draw;
    bool asked;  // this step wants the picture next
    bool fast, last_undrawn;  // fast: how many steps a picture has isn't known before
};
#include "frame_loop.inc"

void ObjHolder::captureIfAllowForScreenPreserver() {
    ++captures;
    check(captures == w.pictures + 1 || w.pictures == 0, "the screen was given away before the capture");
}
void GameSystem::draw() {
    ++draws;
    check(!fast || !last_undrawn, "the last step before a picture is an undrawn one");
    since_draw = 0;
    pass(load.draw);
}
void GameSystem::update() {
    check(updates == calcs, "update without calcAnim");
    // What the steps write must not be in use by the GPU: the picture before this one has to be done.
    check(w.now >= w.previous_done, "a step while the GPU still draws the picture before");
    ++updates;
    if (++since_draw > most_since_draw) most_since_draw = since_draw;
    check_undrawn();
    pass(load.step + (load.extra ? load.extra(updates) : 0));
}
// Of the steps before a picture only the last is seen (src/port/frame_skip.cpp). A worker's work is never left out.
void GameSystem::check_undrawn() {
    last_undrawn = gxb_frame_undrawn() != 0;
    if (!fast && !asked) check(last_undrawn == (since_draw < static_cast<unsigned>(gxb_frame_last_steps())), "step %u of %d", since_draw, gxb_frame_last_steps());
    thread = &other_thread;
    check(!gxb_frame_undrawn(), "a worker leaves out work");
    thread = &main_thread;
}
void GameSystem::calcAnim() {
    ++calcs;
    check_undrawn();
}

namespace {

// --- vi.cpp next to a model ---
struct Model {
    void *wanted, *flushed, *now;
    bool flush;
    u32 count;
    unsigned pre, post;
} model;
u32 pre_saw, post_saw;
unsigned pres, posts;
void* in_pre;

void pre_callback(u32 count) {
    ++pres;
    pre_saw = count;
    check(!w.interrupts, "a callback with interrupts on");
    check(VIGetRetraceCount() == count, "the count in a callback");
    in_pre = VIGetCurrentFrameBuffer();
    // What JUTVideo does: set and flush here takes effect at once.
    if (count % 5 == 0) {
        VISetNextFrameBuffer((void*)(__SIZE_TYPE__)(count * 32));
        VIFlush();
    }
}
void post_callback(u32 count) {
    ++posts;
    post_saw = count;
    if (count % 5 == 0) check(VIGetCurrentFrameBuffer() == (void*)(__SIZE_TYPE__)(count * 32), "a flush in the first callback comes too late");
}

void test_vi() {
    reset_world(1001e6 / 60);
    VIInit();
    VIInit();
    check(VISetPreRetraceCallback(pre_callback) == nullptr && VISetPostRetraceCallback(post_callback) == nullptr, "first callbacks");
    check(VISetPreRetraceCallback(pre_callback) == pre_callback, "the old callback comes back");
    check(VIGetTvFormat() == VI_NTSC && VIGetDTVStatus() == 1 && VIGetDimmingCount() > 0, "constants");
    check(VIEnableDimming(FALSE) == TRUE && VIEnableDimming(TRUE) == FALSE, "dimming");

    u32 count = VIGetRetraceCount();
    unsigned blanks = w.blanks;
    void *wanted = VIGetNextFrameBuffer(), *flushed = wanted, *shown = VIGetCurrentFrameBuffer();
    bool flush = false;
    for (int i = 0; i < 200000; ++i) {
        w.line_late = random_upto(4) ? random_upto(300000) : random_upto(60) * kMs;   // sometimes blanks are missed
        const unsigned before = pres;
        switch (random_upto(5)) {
        case 0:
            wanted = (void*)(__SIZE_TYPE__)(random_upto(1000) * 32 + 32);
            VISetNextFrameBuffer(wanted);
            check(VIGetNextFrameBuffer() == flushed, "shown before the flush");
            break;
        case 1:
            VIFlush();
            flushed = wanted, flush = true;
            check(VIGetNextFrameBuffer() == flushed && VIGetCurrentFrameBuffer() == shown, "a flush takes effect at the retrace");
            break;
        case 2: {
            const BOOL old = OSDisableInterrupts();
            pass(random_upto(40) * kMs);
            check(pres == before && VIGetRetraceCount() == count, "a retrace with interrupts off");
            OSRestoreInterrupts(old);
            break;
        }
        case 3:
            pass(random_upto(20000000));
            break;
        default: {
            const u32 from = VIGetRetraceCount();
            VIWaitForRetrace();
            check(VIGetRetraceCount() != from, "VIWaitForRetrace came back too early");
        }
        }
        // Follow what happened. One call for each time the line ran, with the newest count.
        const u32 passed = VIGetRetraceCount() - count;
        check((passed == 0) == (pres == before) && pres == posts, "%lu retraces, %u calls", passed, pres - before);
        if (passed) {
            check(pre_saw == VIGetRetraceCount() && post_saw == pre_saw, "the callbacks' count");
            check(pres - before <= passed, "more calls than retraces");
            if (VIGetRetraceCount() % 5 == 0 || VIGetNextFrameBuffer() != flushed) {
                wanted = flushed = shown = VIGetNextFrameBuffer(), flush = false;   // from pre_callback
            }
            if (flush) shown = flushed, flush = false;
            check(VIGetCurrentFrameBuffer() == shown, "the frame buffer after a retrace");
        }
        count = VIGetRetraceCount();
    }
    w.line_late = 0;
    VIWaitForRetrace();
    count = VIGetRetraceCount(), blanks = w.blanks;
    pass(1000 * kMs * 60);
    check(VIGetRetraceCount() - count == w.blanks - blanks, "retraces lost");

    // Black reaches the screen only from the main thread.
    VISetBlack(TRUE);
    VIFlush();
    w.black_calls = 0;
    thread = &other_thread;
    VIWaitForRetrace();
    check(w.black_calls == 0, "Direct3D from another thread");
    thread = &main_thread;
    VIWaitForRetrace();
    check(w.black_calls == 1, "not black");
    VISetBlack(FALSE);
    VIFlush();
    VIWaitForRetrace();
    check(w.black_calls == 1, "still black");
    VISetPreRetraceCallback(nullptr);
    VISetPostRetraceCallback(nullptr);
    printf("vi: ok\n");
}

// --- the game's loop ---
GameSystem game;
ObjHolder holder;
int xfbs[3];

struct Case {
    const char* name;
    double field_ns;
    Load load;
    Ns gpu;
    double pictures;     // a second, about
    bool full_speed;
};

void play(const Case& c, unsigned seconds) {
    reset_world(c.field_ns);
    w.gpu_work = c.gpu;
    w.line_late = 100000;
    game = GameSystem();
    game.mObjHolder = &holder;
    holder.captures = 0;
    game.load = c.load;
    gxb_frame_start();
    check(loading == 1, "the start doesn't count as a load");
    const Ns begin = w.now;
    while (w.now - begin < seconds * 1000 * kMs) {
        game.frameLoop();
        if (w.pictures == 0) holder.captures = 0;   // the very first one is never shown, as on the Wii
        const short drawing = JUTXfb::getManager()->mDrawingXfbIndex;
        check(drawing < 0 || drawing != JUTXfb::getManager()->getDisplayingXfbIndex(), "drawing into the picture on the screen");
    }
    check(loading == 0, "the watchdog still waits for a load");
    const double fields = (double)(w.now - begin) * 60 / 1001e6, rate = (double)w.pictures * 1e9 / (double)(w.now - begin);
    printf("  %-26s %6.2f pictures/s, %.3f steps/s; on screen for 1-4 fields: %u %u %u %u\n", c.name, rate,
           (double)game.updates * 1e9 / (double)(w.now - begin), w.shown_for[1], w.shown_for[2], w.shown_for[3], w.shown_for[4]);
    check(game.updates == game.calcs && game.draws >= w.pictures && game.draws <= w.pictures + 1, "draws and steps");
    check(game.most_since_draw <= 4, "%u steps in a picture", game.most_since_draw);
    check(rate > c.pictures * 0.97 && rate < c.pictures * 1.03, "%s: %.2f pictures a second", c.name, rate);
    // A picture's steps come at its end, so there is up to a picture to go.
    if (c.full_speed) check(game.updates > fields - 6 && game.updates < fields + 6, "%s: %u steps in %.1f fields", c.name, game.updates, fields);
    check(w.sleeps >= w.pictures, "%s: the other threads never ran", c.name);
}

void test_loop() {
    static GXRenderModeObj mode;
    mode.fbWidth = 640, mode.efbHeight = 456, mode.xfbHeight = 456, mode.viTVmode = VI_TVMODE_NTSC_PROG;
    JUTVideo::createManager(&mode);
    check(placed_width == 640 && placed_height == 456, "the picture's size");
    MainLoopFramework::createManager(nullptr, &xfbs[0], &xfbs[1], &xfbs[2], true);
    const double ntsc = 1001e6 / 60;
    const Ns us = 1000;
    const Case cases[] = {
        {"easy", ntsc, {5 * kMs, 3 * kMs}, 15 * kMs, 29.97, true},
        {"CPU nearly full", ntsc, {12 * kMs, 9 * kMs}, 15 * kMs, 29.97, true},
        {"GPU nearly full", ntsc, {5 * kMs, 3 * kMs}, 31 * kMs, 29.97, true},
        {"both nearly full", ntsc, {14 * kMs, 9 * kMs}, 30 * kMs, 29.97, true},
        {"CPU at 39 ms", ntsc, {18 * kMs, 9 * kMs}, 15 * kMs, 25, true},
        {"GPU at 45 ms", ntsc, {5 * kMs, 3 * kMs}, 45 * kMs, 19.98, true},
        {"GPU at 58 ms", ntsc, {5 * kMs, 3 * kMs}, 58 * kMs, 14.99, true},
        {"a slow step now and then", ntsc, {8 * kMs, 5 * kMs, 0, [](unsigned step) -> Ns { return step % 150 == 0 ? 40 * kMs : 0; }}, 15 * kMs, 29.4, true},
        {"far too slow", ntsc, {60 * kMs, 10 * kMs}, 15 * kMs, 10, false},
        {"50 Hz", 20e6, {5 * kMs, 3 * kMs}, 15 * kMs, 25, true},
        {"50 Hz, slow", 20e6, {15 * kMs, 10 * kMs}, 15 * kMs, 25, true},
        {"uneven", ntsc, {100 * us, 1 * kMs, 0, [](unsigned) -> Ns { return random_upto(14000) * 1000; }}, 20 * kMs, 29.9, true},
    };
    for (const Case& c : cases) play(c, 600);

    // A pause: one long step doesn't make the game run on afterwards.
    reset_world(ntsc);
    w.gpu_work = 10 * kMs;
    game = GameSystem();
    game.mObjHolder = &holder;
    holder.captures = 0;
    game.load = {5 * kMs, 2 * kMs, 0, [](unsigned step) -> Ns { return step == 41 ? 9000 * kMs : 0; }};
    gxb_frame_start();
    for (int i = 0; i < 60; ++i) {
        game.frameLoop();
        if (w.pictures == 0) holder.captures = 0;
        check(game.since_draw == 2 && gxb_frame_last_steps() == 2, "%u steps around a pause", game.since_draw);
    }

    // A scene of the game runs fast to its end (U10): on and off between two steps. Many steps for each picture then, the last of them drawn, and
    // both the picture and the watchdog get their turn. Afterwards all is as before, but for the one long picture
    static unsigned hooked;
    static const unsigned kFrom = 41, kTo = 3000;
    gxb_frame_after_step([] {
        ++hooked;
        if (hooked == kFrom) game.fast = true, gxb_frame_fast(1);
        if (hooked == kTo) gxb_frame_fast(0);
    });
    const Ns lengths[] = {1 * kMs, 7 * kMs, 90 * kMs};
    for (const Ns step : lengths) {  // the last: slower than a picture's share
        hooked = 0;
        reset_world(ntsc);
        w.gpu_work = 10 * kMs;
        game = GameSystem();
        game.mObjHolder = &holder;
        holder.captures = 0;
        game.load = {5 * kMs, step, 0, nullptr};
        gxb_frame_start();
        unsigned pictures = 0, after = 0;
        while (after < 50) {
            const unsigned before = game.updates;
            const Ns from = w.now;
            game.frameLoop();
            if (w.pictures == 0) holder.captures = 0;
            const unsigned steps = game.updates - before;
            if (before >= kFrom && game.updates < kTo) {
                ++pictures;
                check(steps >= 2 && steps <= 60 && (steps - 2) * step <= 202 * kMs && w.now - from < 200 * kMs + 3 * step + 40 * kMs, "%u steps in %llu ns while fast", steps, w.now - from);
            }
            if (before >= kTo) {
                game.fast = false;
                ++after;
                if (step < 10 * kMs) check(steps == 2 || (after == 1 && steps <= 4), "%u steps for picture %u after a fast scene", steps, after);
            }
        }
        check(hooked == game.updates, "the hook ran %u times in %u steps", hooked, game.updates);
        printf("  fast, a step of %2llu ms: %u steps in %u pictures\n", step / kMs, kTo - kFrom, pictures);
    }
    gxb_frame_after_step(nullptr);

    // A step asks for the picture right after it: the first of two is then the only one and a drawn one. The next picture has its two again,
    // also when the last step asked, and while the game runs fast the picture comes too
    for (unsigned asks = 41; asks <= 42; ++asks) {
        for (int runs_fast = 0; runs_fast < 2; ++runs_fast) {
            const bool fast = runs_fast;
            reset_world(ntsc);
            w.gpu_work = 10 * kMs;
            game = GameSystem();
            game.mObjHolder = &holder;
            holder.captures = 0;
            static unsigned asking;
            asking = asks;
            game.load = {5 * kMs, 2 * kMs, 0, [](unsigned step) -> Ns {
                if (step == asking) gxb_frame_picture_next(), game.asked = true;
                return 0;
            }};
            gxb_frame_start();
            while (game.updates < asks - (asks % 2 ? 1 : 2)) game.frameLoop();
            if (fast) game.fast = true, gxb_frame_fast(1);
            game.frameLoop();
            check(game.updates == asks, "%u steps when step %u asked for the picture", game.updates, asks);
            if (!fast) check(gxb_frame_last_steps() == static_cast<int>(game.since_draw), "%d steps told, %u were", gxb_frame_last_steps(), game.since_draw);
            check(!game.last_undrawn, "the step that asked for the picture was left an undrawn one");
            game.asked = false;
            gxb_frame_fast(0);
            game.fast = false;
            game.frameLoop();
            check(game.since_draw == 2, "%u steps after the picture that was asked for", game.since_draw);
        }
    }

    // A step draws into the finished picture, as the observatory's map does while the stage loads: that picture isn't shown, all others are.
    // The same call from the drawing itself changes nothing
    reset_world(ntsc);
    w.gpu_work = 10 * kMs;
    game = GameSystem();
    game.mObjHolder = &holder;
    holder.captures = 0;
    game.load = {5 * kMs, 2 * kMs, 0, [](unsigned step) -> Ns {
        if (step == 41 || step == 60) gxb_frame_drawn_over();
        return 0;
    }};
    gxb_frame_start();
    for (unsigned i = 0, missing = 0; i < 60; ++i) {
        const unsigned before = w.pictures;
        game.frameLoop();
        if (w.pictures == 0) holder.captures = 0;
        else if (w.pictures == before) ++missing, --holder.captures, check(game.updates == 42 || game.updates == 60, "no picture after step %u", game.updates);
        gxb_frame_drawn_over();  // no step runs
        check(i < 59 || missing == 2, "%u pictures were kept back", missing);
    }

    // The end of the game: the screen goes black, once, and nothing is left behind for the line to call.
    w.black_calls = 0;
    MainLoopFramework::setForOSResetSystem();
    check(w.black_calls == 1, "no black at the end");
    pass(100 * kMs);
    printf("loop: ok, %d checks\n", checks);
}

}  // namespace

// Petari's operator new isn't linked.
extern "C" void* calloc(__SIZE_TYPE__, __SIZE_TYPE__);
extern "C" void free(void*);
void* operator new(__SIZE_TYPE__ size) { return calloc(1, size); }
void operator delete(void* block) noexcept { free(block); }

int main() {
    test_vi();
    test_loop();
}

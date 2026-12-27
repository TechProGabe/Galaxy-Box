// SPDX-License-Identifier: GPL-3.0-only
//
// See splash.h. Direct3D is only asked for room in the push buffer, a fence and the flip, as in src/nv2a/device.cpp.
#include "hw/splash.h"

#include <string.h>

#include "gxb/clock.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/video.h"
#include "gxb/watchdog.h"
#include "hw/loading_music.h"
#include "hw/video.h"
#include "port/splash/scene.h"
#include "sdk/gx/backend.h"

namespace gxb::splash {
namespace {

constexpr uint32_t kPiece = 480;  // words that Direct3D is asked room for at once; the driver's limit is 512
// Seconds. The first line stands under the closed cube until it opens, and is gone by then. All of this is the most it takes: as soon as
// loading is over, what is left of it moves up
constexpr float kClosed = 3.4f, kFades = 0.3f, kBreaks = 3.0f, kDive = 1.9f;
// Then the whole screen is up for `kLeast` before the dive, and the cube opens after kClosedLeast at the earliest
// From one picture to the next, what moves goes on by this many of the display's pictures at most. Opening the sound takes most of a second,
// and what should have moved meanwhile would jump
constexpr uint32_t kPause = 10;
constexpr float kLeast = 5.6f, kClosedLeast = 2.4f, kBreaksFast = 2.2f, kBreaksSkipped = 0.8f;
// Of the dive. What is left is dim, and stays on the screen until the game's first picture: black would only make its own black longer
constexpr float kLast = 0.93f;

static_assert(kMemory <= gx::kRingSize, "the driver's vertex ring lends its memory");

struct State {
    Scene scene;
    void* memory;
    uint32_t* words;     // of one picture, kMostWords
    Surface surface;
    Look look;
    const char* note;    // for when nothing else is to be said
    float opens;         // when the cube does
    float target;        // progress to get to
    float breaks;        // how long the cube takes to fall in and burst
    float bad[kMostBad];
    float before;        // when the last picture was made
    uint32_t first, blank, fence, pictures;  // blanks: of the first and the last picture
    uint64_t start, cpu, most;  // ns
} s;

void push(const uint32_t* w, uint32_t n) {
    for (uint32_t count; n; w += count, n -= count) {
        count = piece(w, n, kPiece);
        DWORD* const room = D3DDevice_BeginPush(count);
        memcpy(room, w, count * 4);
        D3DDevice_EndPush(room + count);
    }
}

// Since the first picture. Counted in the display's pictures: motion is as even as they are
float now() { return static_cast<float>(gxb_video_blanks() - s.first) / static_cast<float>(gxb_video()->refresh_hz); }

// The chip has drawn the last picture and the display has turned to it, so nothing below waits. 30 pictures a second, as the game's
bool ready() { return !s.pictures || (gxb_video_blanks() - s.blank >= 2 && !D3DDevice_IsFencePending(s.fence)); }

void draw() {
    // Both buffers have to be in video::pictures, for the message when memory runs out. begin() notes one, but waits for the display, so the
    // other's place is worked out below
    if (!s.pictures) s.surface.pitch = video::begin().pitch;
    const uint64_t from = gxb_time_ns();
    if (!s.pictures) s.start = from, s.first = gxb_video_blanks();
    const float passed = now() - s.before;  // for the sound, which doesn't wait
    if (const uint32_t stood = s.pictures ? gxb_video_blanks() - s.blank : 0; stood > kPause) s.first += stood - kPause;
    const float time = now(), step = time - s.before;
    s.before = time;
    Look& l = s.look;
    if (!l.error) {
        l.seconds = time;
        l.first_light = (s.opens - l.seconds) / kFades;
        if (l.seconds >= s.opens) l.open += step / s.breaks;
        if (l.open > 1) l.open = 1;
    }
    // It never runs back, and a jump becomes a quick flow
    if (l.open > (s.breaks < kBreaks ? 0.58f : 0.86f) && s.target > l.progress) {
        const float flow = (0.35f + 4 * (s.target - l.progress)) * step;
        l.progress = l.progress + flow < s.target ? l.progress + flow : s.target;
    }
    D3DSurface* const back = D3DDevice_GetBackBuffer2(0);
    const uint32_t color = back->Data & 0x0FFFFFFF;
    D3DResource_Release(reinterpret_cast<D3DResource*>(back));
    if (s.pictures == 1) {
        video::pictures[1] = {video::pictures[0].pixels + static_cast<int32_t>(color - s.surface.color) / 4, s.surface.pitch};
    }
    s.surface.color = color;
    push(s.words, s.scene.picture(l, s.surface, s.words));
    s.fence = D3DDevice_InsertFence();
    const uint64_t took = gxb_time_ns() - from;
    D3DDevice_Swap(0);
    s.blank = gxb_video_blanks();
    gxb_watchdog_frame();
    ++s.pictures;
    s.cpu += took;
    if (took > s.most) s.most = took;
    music::work(passed);  // the picture is on its way, so this may take a little
}

void draw_next() {
    while (!ready()) video::device->BlockUntilVerticalBlank();
    draw();
}

}  // namespace

bool open(bool wide, const char* note) {
    if (!gxb_mem_arena_open()) return false;
    void *low, *high;
    gxb_mem_arena(GXB_MEM2, &low, &high);
    D3DSurface* const depth = D3DDevice_GetDepthStencilSurface2();
    if (!depth) return false;
    s = State{};
    s.words = static_cast<uint32_t*>(high) - kMostWords;
    // As device_start() will take it, so that it finds the same place free again
    s.memory = gxb_mem_take("frame.ring", "loading screen", GXB_POOL("frame.ring", gx::kRingSize), 0x4000, GXB_MEM_COMBINED);
    s.scene.start(s.memory, gxb_gpu_address(s.memory));
    s.surface.depth = depth->Data & 0x0FFFFFFF, s.surface.depth_pitch = 640 * 4;
    D3DResource_Release(reinterpret_cast<D3DResource*>(depth));
    s.look.wide = wide, s.look.first = "TechProGabe Presents...", s.look.title = "GALAXY-BOX", s.look.bad = s.bad;
    s.look.step = s.note = note ? note : "STARTING";
    s.opens = kClosed, s.breaks = kBreaks;
    // Two at once: Direct3D shows its first picture only with the second, and until then whatever is in the memory
    draw();
    draw();
    return true;
}

void show(const char* step, int progress, const char* error) {
    s.look.step = step ? step : s.note, s.look.error = error;
    s.target = static_cast<float>(progress) * 0.001f;
    // Only a check has steps to tell. Any other start is over too soon for music
    if (step && !error) music::play();
    if (error) music::fade_out();
    if (error) draw_next();
    else if (ready()) draw();
}

void damaged(int progress) {
    if (s.look.bad_count < kMostBad) s.bad[s.look.bad_count++] = static_cast<float>(progress) * 0.001f;
}

void finish(bool (*skip)()) {
    // The check's last words stay until they fade with the rest: a new line would only flash up
    if (s.look.error || now() < s.opens) s.look.step = s.note;
    s.look.error = nullptr;
    s.breaks = kBreaksFast;
    const float gone = now() + kFades;
    if (s.opens > gone) s.opens = gone > kClosedLeast ? gone : kClosedLeast;
    float until = s.opens + kBreaksFast > kLeast ? s.opens + kBreaksFast : kLeast;
    if (music::playing()) {  // before the dive
        music::fade_out();
        if (until < now() + music::kFadeOut) until = now() + music::kFadeOut;
    }
    bool skipped = false;
    while (s.look.seconds < until && !skipped) {
        // So that the last star is lit when the time is over
        const float whole = (s.look.seconds + 0.1f - s.opens - 0.58f * kBreaksFast) / (until - s.opens - 0.58f * kBreaksFast);
        if (whole > s.target) s.target = whole < 1 ? whole : 1;
        draw_next();
        skipped = skip();
    }
    // Whatever isn't there yet comes while the camera is on its way, at the same pace. Nothing jumps
    s.target = 1;
    if (s.look.first_light > 0) s.look.title = s.look.step = nullptr;  // not begun: then not at all
    if (s.opens > now() + kFades) s.opens = now() + kFades;
    if (skipped) s.breaks = kBreaksSkipped;
    const float from = s.look.seconds;
    while (s.look.dive < kLast) {
        s.look.dive = (now() - from) / kDive;
        if (s.look.dive > kLast) s.look.dive = kLast;
        draw_next();
    }
    music::close();
    D3DDevice_BlockUntilIdle();
    gxb_log("loading screen: %u pictures in %u ms, %u us of CPU for one, at most %u", static_cast<unsigned>(s.pictures),
            static_cast<unsigned>((gxb_time_ns() - s.start) / 1000000u), static_cast<unsigned>(s.cpu / s.pictures / 1000u),
            static_cast<unsigned>(s.most / 1000u));
    gxb_mem_give(s.memory);
    s = State{};
}

}  // namespace gxb::splash

// SPDX-License-Identifier: GPL-3.0-only
//
// See screen.h. Direct3D is only asked for room in the push buffer, a fence and the flip, as in src/nv2a/device.cpp.
#include "port/splash/screen.h"

#include <string.h>

#include "gxb/clock.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/video.h"
#include "gxb/watchdog.h"
#include "hw/video.h"
#include "port/splash/scene.h"

namespace gxb::splash {
namespace {

constexpr uint32_t kPiece = 480;  // words that Direct3D is asked room for at once; the driver's limit is 512
constexpr float kClosed = 0.5f, kBreaks = 0.8f, kLeast = 2.0f, kDive = 0.9f;  // seconds

struct Extra {  // behind the vertices, and only for the CPU
    Scene scene;
    uint32_t words[kMostWords];
};
constexpr uint32_t kAll = (kMemory + sizeof(Extra) + 4095) & ~4095u;

struct State {
    Extra* extra;
    Surface surface;
    Look look;
    float target;        // progress to get to
    uint64_t start, before;
    uint32_t fence, blank, pictures;
    uint64_t cpu, most;  // ns
} s;

// A state word between a primitive's begin and end stops the console, and asking for room may write one. So a piece ends between two
void push(const uint32_t* w, uint32_t n) {
    for (const uint32_t* const end = w + n; w < end;) {
        const uint32_t* to = w;
        for (const uint32_t* next = w; next < end;) {
            const bool begins = (*next & 0x1FFC) == 0x17FC && next[1] != 0;
            do next += 1 + (*next >> 18 & 0x7FF);
            while (begins && ((*next & 0x1FFC) != 0x17FC || next[1] != 0));
            if (begins) next += 2;
            if (next - w > static_cast<int>(kPiece)) break;
            to = next;
        }
        const uint32_t count = static_cast<uint32_t>(to - w);
        DWORD* const room = D3DDevice_BeginPush(count);
        memcpy(room, w, count * 4);
        D3DDevice_EndPush(room + count);
        w = to;
    }
}

float seconds(uint64_t from, uint64_t to) { return static_cast<float>(to - from) * 1e-9f; }

// The chip has drawn the last picture and the display has turned to it, so nothing below waits. 30 pictures a second, as the game's
bool ready() { return !s.pictures || (gxb_video_blanks() - s.blank >= 2 && !D3DDevice_IsFencePending(s.fence)); }

void draw() {
    const uint64_t from = gxb_time_ns();
    if (!s.pictures) s.start = s.before = from;
    const float step = seconds(s.before, from);
    s.before = from;
    Look& l = s.look;
    if (!l.error) l.seconds = seconds(s.start, from), l.open = (l.seconds - kClosed) / kBreaks;
    if (l.open < 0) l.open = 0;
    // It never runs back, and a jump becomes a quick flow
    if (l.open > 0.4f && s.target > l.progress) {
        const float flow = (0.35f + 4 * (s.target - l.progress)) * step;
        l.progress = l.progress + flow < s.target ? l.progress + flow : s.target;
    }
    const video::Picture to = video::begin();
    s.surface.color = gxb_gpu_address(to.pixels), s.surface.pitch = to.pitch;
    push(s.extra->words, s.extra->scene.picture(l, s.surface, s.extra->words));
    s.fence = D3DDevice_InsertFence();
    const uint64_t took = gxb_time_ns() - from;
    D3DDevice_Swap(0);
    s.blank = gxb_video_blanks();
    gxb_watchdog_frame();
    ++s.pictures;
    s.cpu += took;
    if (took > s.most) s.most = took;
}

void draw_next() {
    while (!ready()) video::device->BlockUntilVerticalBlank();
    draw();
}

}  // namespace

bool open(bool wide) {
    if (!gxb_mem_arena_open()) return false;
    void *low, *high;
    gxb_mem_arena(GXB_MEM2, &low, &high);
    uint8_t* const at = static_cast<uint8_t*>(high) - kAll;
    s = State{};
    s.extra = reinterpret_cast<Extra*>(at + kMemory);
    const uint32_t gpu = gxb_gpu_address(at);
    if (!s.extra->scene.start(at, gxb_gpu_combined(gpu), gpu)) return false;
    // From here on the vertices are only written past the caches. This empties them of that memory
    gxb_mem_cpu_wrote(at, kMemory);
    gxb_mem_gpu_sync();
    D3DSurface* const depth = D3DDevice_GetDepthStencilSurface2();
    if (!depth) return false;
    s.surface.depth = depth->Data & 0x0FFFFFFF, s.surface.depth_pitch = 640 * 4;
    D3DResource_Release(reinterpret_cast<D3DResource*>(depth));
    s.look.wide = wide, s.look.title = "GALAXY-BOX";
    return true;
}

void show(const char* step, int progress, const char* error) {
    s.look.step = step, s.look.error = error;
    s.target = static_cast<float>(progress) * 0.001f;
    if (error) draw_next();
    else if (ready()) draw();
}

void finish(bool (*skip)()) {
    s.look.step = s.look.error = nullptr;
    bool skipped = false;
    while (s.look.seconds < kLeast && !skipped) {
        // So that the last star is lit when the time is over
        const float whole = (s.look.seconds + 0.1f - kClosed) / (kLeast - kClosed);
        if (whole > s.target) s.target = whole < 1 ? whole : 1;
        draw_next();
        skipped = skip();
    }
    s.look.progress = s.target = 1;
    const float from = s.look.seconds;
    while (s.look.dive < 1) {
        draw_next();
        s.look.dive = (s.look.seconds - from) / kDive;
    }
    for (int i = 0; i < 2; ++i) draw_next();  // black, both buffers
    D3DDevice_BlockUntilIdle();
    gxb_log("loading screen: %u pictures in %u ms, %u us of CPU for one, at most %u", static_cast<unsigned>(s.pictures),
            static_cast<unsigned>((gxb_time_ns() - s.start) / 1000000u), static_cast<unsigned>(s.cpu / s.pictures / 1000u),
            static_cast<unsigned>(s.most / 1000u));
    s = State{};
}

}  // namespace gxb::splash

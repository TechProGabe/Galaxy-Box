// SPDX-License-Identifier: GPL-3.0-or-later
//
// The push buffer, fences, frames and waits. See nv2a.h.
#include "nv2a/nv2a.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace gxb {
namespace nv2a {

Config config;
Frame last;
Marks most;

namespace {

// --- waits -----------------------------------------------------------------------------------------
const char* const kWaitName[WAIT_KINDS] = {"none", "push buffer full", "fence", "frame", "flip", "other"};

struct Noted {
    uint32_t frame, us;
    Wait why;
};
enum { kNoted = 96 };         // more than one a frame between two reports is a story the totals tell
// The flip and the frame before set the pace, so nearly every frame waits for them. Only one longer than a picture is worth a line
enum { kPace = 20000 };

struct State {
    bool started;
    // the wait going on; read by dump()
    volatile Wait waiting;
    uint64_t wait_start;

    Frame now;                // the one being built
    uint64_t frame_start;
    uint32_t fence;           // after everything in the frame before
    uint32_t* room;           // what begin() gave
    uint32_t* room_end;       // where the layer's last words ended
    gx::Stats stats;          // the layer's counters when the frame began

    Noted noted[kNoted];
    uint32_t nnoted, unnoted, unnoted_us;
    uint32_t reported;        // frame number of the last report
    bool synced;              // the GPU sees all that the CPU wrote before this frame
} s;

void wait_ended() {
    const Wait why = s.waiting;
    if (why == WAIT_NONE) return;
    s.waiting = WAIT_NONE;
    const uint32_t us = static_cast<uint32_t>((config.gpu.now() - s.wait_start) / 1000);
    s.now.wait_us[why] += us;
    s.now.waits++;
    if (us > most.wait_us) most.wait_us = us;
    if ((why == WAIT_FLIP || why == WAIT_FRAME) && us < kPace) return;
    if (s.nnoted < kNoted) s.noted[s.nnoted++] = {s.now.number, us, why};
    else s.unnoted++, s.unnoted_us += us;
}

void tell(const char* line) {
    if (config.log) config.log(line);
}

// Not Direct3D's BlockOnFence: it forgets all but the newest 64 fences, and returns at once for an older one.
void wait_until_passed(uint32_t fence, Wait why) {
    const Gpu& g = config.gpu;
    if (!g.pending(fence)) return;
    g.kick(), gx::gx_kicked();
    wait_began(why);
    while (g.pending(fence)) g.relax();   // for ever if the GPU hangs: the watchdog sees that no frame comes, and reports
    wait_ended();
}

// --- gx::Driver ------------------------------------------------------------------------------------
// Before the first words of a frame, so before Direct3D can kick any of them.
void sync() {
    s.synced = true;
    const uint64_t from = config.gpu.now();
    config.gpu.sync();
    s.now.sync_us += static_cast<uint32_t>((config.gpu.now() - from) / 1000);
}

uint32_t* room(uint32_t words) {
    if (!s.synced) sync();
    uint32_t* const at = config.gpu.begin(words);
    if (at != s.room_end) gx::gx_kicked();      // words of Direct3D's own are between: a segment was full, and it has started the GPU
    s.room = at;
    if (s.waiting != WAIT_NONE) wait_ended();
    return s.room;
}
void pushed(uint32_t* end) {
    s.now.push_bytes += static_cast<uint32_t>(end - s.room) * 4;
    s.room_end = end;
    config.gpu.end(end);
}
void kick() { config.gpu.kick(), gx::gx_kicked(); }
uint32_t fence() {
    const uint32_t f = config.gpu.fence();      // also starts the GPU
    gx::gx_kicked();
    if (s.waiting != WAIT_NONE) wait_ended();   // its words needed room too
    return f;
}
bool passed(uint32_t f) { return !config.gpu.pending(f); }
void wait(uint32_t f) { wait_until_passed(f, WAIT_FENCE); }

void copy(const gx::Copy& c) {
    if (c.display) present();
    else copy_texture(c);
}

void change_texels(uint32_t gpu, uint32_t bytes, void (*f)(uint8_t*, uint32_t, unsigned), unsigned how) {
    config.gpu.change(gpu, bytes, f, how);
    s.synced = false;   // once more, before the next words
}

gx::Driver driver;

// Where the GPU reads the push buffer, from its start. While it runs a mesh's commands where they lie, that is where it will go on.
uint32_t gpu_get() {
    const uint32_t get = config.gpu.reg(0x3244) - config.gpu.push_gpu;
    return get < config.gpu.push_bytes ? get : (config.gpu.reg(0x324C) & 0x1FFFFFFC) - config.gpu.push_gpu;
}

// How far the GPU is behind
uint32_t behind() {
    const uint32_t put = config.gpu.reg(0x3240) - config.gpu.push_gpu, get = gpu_get();
    const uint32_t size = config.gpu.push_bytes;
    if (put >= size || get >= size) return 0;
    return put >= get ? put - get : put + size - get;
}

template <class T> void raise(T& mark, T v) {
    if (v > mark) mark = v;
}

}  // namespace

void log_line(const char* format, ...) {
    char line[240];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    tell(line);
}

void wait_began(Wait why) {
    // Direct3D calls again when a wait it meant to sleep through turns into a short spin
    if (!s.started || s.waiting != WAIT_NONE) return;
    s.wait_start = config.gpu.now();
    s.waiting = why;
}

void data_written() { s.synced = false; }

void count_copy(uint32_t pixels) { s.now.copies++, s.now.copy_pixels += pixels; }

void start(const Config& c) {
    config = c;
    memset(&s, 0, sizeof s);
    last = Frame{};
    most = Marks{};
    copy_reset();

    // Direct3D sends what it still holds back with the next begin(), so this must be its last word.
    // The layer sets everything else (draw.cpp, setup()), and depth clamping, which these two are the limits of.
    uint32_t* p = config.gpu.begin(8);
    const float near_far[2] = {0.0f, 16777215.0f};
    *p++ = 2u << 18 | 0x0394;              // CLIP_MIN, CLIP_MAX
    memcpy(p, near_far, 8), p += 2;
    *p++ = 1u << 18 | 0x0290;              // CONTROL0: stencil writes, textures in perspective, depth not from w
    *p++ = 0x00100001;
    config.gpu.end(p);

    driver = {};
    driver.room = room, driver.pushed = pushed, driver.kick = kick;
    driver.fence = fence, driver.passed = passed, driver.wait = wait;
    driver.ring = c.ring, driver.ring_gpu = c.ring_gpu, driver.ring_size = c.ring_bytes;
    driver.texture = copy_find, driver.copy = copy, driver.copy_done = copy_done, driver.bent_far = copy_bent_far, driver.copy_bends = copy_bends, driver.into = copy_into;
    driver.let_go = [](const void* start, uint32_t bytes) { copy_forget(reinterpret_cast<uintptr_t>(start), bytes); };
    driver.change_texels = c.gpu.change ? change_texels : nullptr;
    driver.count_begin = c.gpu.count_begin, driver.count_end = !c.gpu.count_end ? nullptr : [](unsigned place) { config.gpu.count_end(place), gx::gx_kicked(); }, driver.counted = c.gpu.counted;
    driver.log = c.log;
    gx::gx_set_driver(&driver);
    Surfaces on = {};
    config.gpu.surfaces(&on);
    gx::gx_set_target(gx::Target{0, 0, 1, 1, on.width, on.height, 16777215.0f, 0});
    gx::gx_state_lost();

    s.started = true;
    s.stats = gx::gx_stats;
    s.now.number = 1;
    s.frame_start = config.gpu.now();
}

void present() {
    const uint32_t before = s.fence;
    s.fence = fence();
    raise(most.push_behind, behind());
    // Nothing here is in the way of the layer's shadow of the state: the flip only touches the color offset.
    config.gpu.swap(), gx::gx_kicked();
    if (s.waiting != WAIT_NONE) wait_ended();
    // The frame before this one, not this one: the GPU always has work while the CPU makes the next.
    if (before) wait_until_passed(before, WAIT_FRAME);

    const uint64_t t = config.gpu.now();
    const gx::Stats& g = gx::gx_stats;
    Frame& f = s.now;
    f.frame_us = static_cast<uint32_t>((t - s.frame_start) / 1000);
    uint32_t waited = 0;
    for (uint32_t us : f.wait_us) waited += us;
    f.cpu_us = f.frame_us > waited ? f.frame_us - waited : 0;
    f.ring_bytes = g.ring_bytes - s.stats.ring_bytes;
    f.draws = g.draws - s.stats.draws, f.joined = g.joined - s.stats.joined, f.vertices = g.vertices - s.stats.vertices;
    raise(most.push_bytes, f.push_bytes), raise(most.ring_bytes, f.ring_bytes);
    raise(most.copy_pixels, f.copy_pixels), raise(most.sync_us, f.sync_us), raise(most.frame_us, f.frame_us), raise(most.cpu_us, f.cpu_us);
    if (f.draws > most.draws) most.draws = f.draws, most.joined = f.joined;
    last = f;
    s.stats = g;
    s.frame_start = t;
    f = Frame{};
    f.number = last.number + 1;
    s.synced = false;
    if (last.number - s.reported >= kReportFrames) report();
}

void report() {
    log_line("gpu: frame %u: most in a frame: %u draws, %u of them joined, push %u bytes, ring %u, cpu %u us, frame %u us; gpu behind by %u bytes, "
             "longest wait %u us, cache %u us, copies hold %u, %u pixels, %u early",
             static_cast<unsigned>(last.number), static_cast<unsigned>(most.draws), static_cast<unsigned>(most.joined), static_cast<unsigned>(most.push_bytes), static_cast<unsigned>(most.ring_bytes),
             static_cast<unsigned>(most.cpu_us), static_cast<unsigned>(most.frame_us), static_cast<unsigned>(most.push_behind),
             static_cast<unsigned>(most.wait_us), static_cast<unsigned>(most.sync_us), static_cast<unsigned>(most.copies_bytes),
             static_cast<unsigned>(most.copy_pixels), static_cast<unsigned>(most.copies_early));
    // Several waits a line: "wait: 1201 frame 312, 1202 fence 40" is frame number, reason, microseconds.
    char line[160];
    int used = 0;
    for (uint32_t i = 0; i < s.nnoted; i++) {
        const Noted& n = s.noted[i];
        used += snprintf(line + used, sizeof line - static_cast<size_t>(used), "%s%u %s %u", used ? ", " : "wait: ",
                         static_cast<unsigned>(n.frame), kWaitName[n.why], static_cast<unsigned>(n.us));
        if (used > 120 || i + 1 == s.nnoted) tell(line), used = 0;
    }
    if (s.unnoted) log_line("wait: and %u more, %u us in all", static_cast<unsigned>(s.unnoted), static_cast<unsigned>(s.unnoted_us));
    s.nnoted = s.unnoted = s.unnoted_us = 0;
    s.reported = last.number;
}

// --- dump ------------------------------------------------------------------------------------------
namespace {

// No printf here: this has to work with the C library in any state.
struct Text {
    char at[120];
    unsigned n = 0;
    Text& add(const char* t) {
        while (*t && n < sizeof at - 1) at[n++] = *t++;
        return *this;
    }
    Text& hex(uint32_t v) {
        for (int i = 28; i >= 0 && n < sizeof at - 1; i -= 4) at[n++] = "0123456789abcdef"[v >> i & 15];
        return *this;
    }
    Text& dec(uint32_t v) {
        char d[10];
        int k = 0;
        do d[k++] = static_cast<char>('0' + v % 10);
        while (v /= 10);
        while (k && n < sizeof at - 1) at[n++] = d[--k];
        return *this;
    }
    const char* end() { return at[n] = 0, at; }
};

}  // namespace

void dump(void (*print)(const char* format, ...)) {
    const auto line = [print](const char* text) { print("%s", text); };
    if (!s.started) return line("[gpu] driver not started");
    const Gpu& g = config.gpu;
    static const struct { const char* name; uint32_t at; } regs[] = {
        {"put", 0x3240}, {"get", 0x3244}, {"dma state", 0x3228}, {"dma sub", 0x324C}, {"cache status", 0x3214},
        {"cache put", 0x3210}, {"cache get", 0x3270}, {"intr", 0x0100}, {"pgraph intr", 0x400100}, {"nsource", 0x400108},
        {"pgraph status", 0x400700}, {"trapped method", 0x400704}, {"trapped data", 0x400708}, {"scan-out", 0x600800}};
    {
        Text t;
        t.add("[gpu] frame ").dec(s.now.number).add(", draw ").dec(gx::gx_stats.draws - s.stats.draws);
        t.add(", waiting for: ").add(kWaitName[s.waiting < WAIT_KINDS ? s.waiting : WAIT_NONE]);
        t.add(", fence ").hex(s.fence);
        line(t.end());
    }
    for (unsigned i = 0; i < sizeof regs / sizeof *regs;) {
        Text t;
        t.add("[gpu]");
        for (unsigned k = 0; k < 4 && i < sizeof regs / sizeof *regs; k++, i++) t.add(" ").add(regs[i].name).add(" ").hex(g.reg(regs[i].at));
        line(t.end());
    }
    // Where the GPU reads now. It fetches ahead of what it executes, so the culprit is usually some words before.
    const uint32_t words = g.push_bytes / 4, get = gpu_get() / 4;
    if (!g.push || !words || get >= words) return line("[gpu] get is outside the push buffer");
    if (g.reg(0x3244) - g.push_gpu >= g.push_bytes) line("[gpu] in a mesh's commands, called from:");
    enum { BEFORE = 96, AFTER = 32, ROW = 8 };
    for (uint32_t i = 0; i < BEFORE + AFTER; i += ROW) {
        const uint32_t at = (get + words - BEFORE + i) % words;
        Text t;
        t.add(i == BEFORE ? "[gpu]>" : "[gpu] ").hex(g.push_gpu + at * 4).add(":");
        for (uint32_t k = 0; k < ROW; k++) t.add(" ").hex(g.push[(at + k) % words]);
        line(t.end());
    }
}

}  // namespace nv2a
}  // namespace gxb

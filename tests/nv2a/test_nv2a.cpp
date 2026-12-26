/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The driver in src/nv2a against the chip model. run.py builds and runs this; each test can be named on the command line. */
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "../gx/generate.h"
#include "chip.h"
#include "gxb/query.h"
#include "nv2a/gfx_test.h"
#include "nv2a/gfx_test_ways.h"
#include "picture.h"

extern "C" void gxb_log_stub(const char* text) { printf("without a driver: %s\n", text); }

using namespace gxb;
using gen::Game;
using gen::Memory;
using gen::Options;

namespace {

uint32_t seed = 1, count_ = 1;
std::string pictures;

struct Setup {
    chip::Chip c;
    Memory mem{8u << 20};
    ref::Checker check;
    uint8_t* fifo;
    explicit Setup(uint32_t push_bytes = 256 * 1024, uint32_t ring = 256 * 1024, uint32_t s = seed) : c(push_bytes / 4, ring) {
        c.m.rng.seed(s);
        fifo = (uint8_t*)mem.take(0x80000);      /* the game's */
        c.m.on_draw = [this](const rec::Nv& nv, const rec::DrawCall& d) { check.on_draw(nv, d); };
        gx::gx_stats = gx::Stats{};
        nv2a::start(chip::config(c));
    }
    ~Setup() { gx::gx_set_driver(nullptr); }
    void end() {
        GXFlush();
        c.finish();
        if (!check.want.empty()) rec::fail("draws that never came", (long)check.want.size());
    }
    Game game(Options o, uint32_t s) {
        Game g(s, mem, check, o);
        g.fifo = fifo;
        /* the generator numbers its textures' formats as it likes; the decoder wants real ones */
        static const uint8_t formats[] = {0x01, 0x02, 0x04, 0x05, 0x06, 0x0C, 0x0F, 0x1A};
        for (size_t i = 0; i < g.textures.size(); i++) g.textures[i]->nv_format = (g.textures[i]->nv_format & ~0xFF00u) | (uint32_t)formats[i % 8] << 8;
        /* The driver only knows its own copies, so what the generator calls plain images become records too, but one */
        for (size_t i = 1; i < g.plain.size(); i++) memcpy(g.plain[i], g.textures[i], sizeof(GxbTexture));
        g.made.clear();
        g.begin();
        return g;
    }
    uint64_t words_again() const {
        uint64_t n = 0;
        for (const auto& a : c.again)
            if ((a.first & ~0xC0u) != 0x1B20) n += a.second;      /* a palette goes again with each new texture, on purpose */
        return n;
    }
};

struct Run {
    std::vector<uint64_t> sums;
    uint64_t words, again;
    uint32_t rows, rows_again, wraps;
};
Run sequence(uint32_t s, int draws, bool resend, uint32_t push_bytes, uint32_t ring, double speed) {
    Setup t(push_bytes, ring, s);
    t.c.speed = speed;
    Options o;
    o.resend = resend;
    Game g = t.game(o, s);
    for (int i = 0; i < draws; i++) {
        for (unsigned k = g.r(10); k; k--) g.call();
        g.draw();
        if (i % 50 == 49) GXFlush(), nv2a::present();
    }
    t.end();
    return {t.check.sums, t.c.words_run, t.words_again(), t.c.rows, t.c.rows_again, t.c.wraps};
}

/* Every draw arrives with the state, constants and vertices the slow reference works out from the GX calls. Nothing is sent
 * that the GPU has, and sending everything each time gives the same draws. */
void random_draws() {
    uint64_t passes = 0, words = 0, all = 0;
    uint32_t wraps = 0, rows = 0, rows_again = 0;
    for (uint32_t i = 0; i < 6 * count_; i++) {
        const double speed = i % 3 == 0 ? 0.5 : i % 3 == 1 ? 20 : 2000;       /* a GPU that lags, keeps up, or waits */
        const Run a = sequence(seed * 100 + i, 1400, false, 128 * 1024, 256 * 1024, speed);
        const Run b = sequence(seed * 100 + i, 1400, true, 512 * 1024, 512 * 1024, 2000);
        CHECK(a.sums == b.sums);
        if (a.again) rec::fail("state words were sent that the GPU had", (long)a.again);
        rows += a.rows, rows_again += a.rows_again;
        CHECK(b.again > 0);                      /* so that this test can fail */
        passes += a.sums.size(), words += a.words, all += b.words, wraps += a.wraps;
    }
    CHECK(wraps > 6);
    /* The layer marks a constant row when it changes. One that changes and changes back before a draw reads it goes again */
    printf("  no state word sent twice; %u of %u constant rows held what the GPU had\n", rows_again, rows);
    CHECK(rows_again * 50 < rows);
    printf("  %llu passes, %llu words each; %llu when everything is sent again; the push buffer wrapped %u times\n", (unsigned long long)passes,
           (unsigned long long)(words / passes), (unsigned long long)(all / passes), wraps);
}

/* A slow GPU and a small ring: whatever is overwritten too early shows as wrong vertices. A fast one is never waited for. */
void fences() {
    for (const double speed : {0.1, 0.4, 5000.0}) {
        Setup t(128 * 1024, 224 * 1024);
        t.c.speed = speed;
        Options o;
        o.simple_tev = true;
        Game g = t.game(o, seed);
        for (int i = 0; i < 1500; i++) g.draw(GX_TRIANGLESTRIP, 40);
        t.end();
        CHECK(gx::gx_stats.ring_bytes > 3 * 224 * 1024);
        if (speed < 1) CHECK(gx::gx_stats.ring_waits > 0);
        else CHECK(gx::gx_stats.ring_waits == 0);
        printf("  %.1f words a us: %u ring waits\n", speed, (unsigned)gx::gx_stats.ring_waits);
    }
    /* a fence that has passed isn't waited for, and one that hasn't is */
    Setup t;
    const nv2a::Gpu& g = nv2a::config.gpu;
    const uint32_t a = g.fence();
    t.c.finish();
    CHECK(!g.pending(a));
    t.c.stopped = true;
    CHECK(g.pending(g.fence()));
    t.c.stopped = false;
    t.c.finish();
}

/* Frames: the GPU is never more than one behind, a GPU with little to do is paced by the display, and every wait is in the log */
void frames() {
    for (const double speed : {0.3, 1000.0}) {
        Setup t;
        t.c.speed = speed;
        Options o;
        Game g = t.game(o, seed);
        uint32_t frames = 0, frame_waits = 0, fence_waits = 0, all = 0, pace = 0;
        for (int f = 0; f < 60; f++) {
            for (int i = 0; i < 30; i++) g.call(), g.draw();
            GXFlush();
            const uint32_t before = t.c.syncs;
            nv2a::present();
            CHECK(t.c.syncs == before);
            CHECK(t.c.swaps - t.c.flips <= 2);
            frames++;
            CHECK(nv2a::last.number == frames && nv2a::last.draws + nv2a::last.joined > 0 && nv2a::last.push_bytes > 0);
            uint32_t waited = 0;
            for (uint32_t us : nv2a::last.wait_us) waited += us;
            CHECK(nv2a::last.frame_us >= waited && nv2a::last.cpu_us <= nv2a::last.frame_us);
            frame_waits += nv2a::last.wait_us[nv2a::WAIT_FRAME] > 0, fence_waits += nv2a::last.wait_us[nv2a::WAIT_FENCE] > 0, all += nv2a::last.waits;
            for (const auto why : {nv2a::WAIT_FRAME, nv2a::WAIT_FLIP}) pace += nv2a::last.wait_us[why] > 0 && nv2a::last.wait_us[why] < 20000;
        }
        t.end();
        CHECK(t.c.syncs >= 60 && t.c.syncs <= 62);           /* the CPU's caches: once a frame */
        CHECK(frame_waits > 40);
        CHECK(all > 0);
        t.c.log.clear();
        nv2a::report();
        uint32_t listed = 0;
        for (const std::string& line : t.c.log)
            if (!line.compare(0, 6, "wait: ")) listed += (uint32_t)std::count(line.begin(), line.end(), ',') + 1, CHECK(line.size() < 160);
        const uint32_t worth = all - pace;                   /* the usual waits for the picture have no line */
        if (worth <= 96) CHECK(listed == worth);
        else CHECK(t.c.log.back().find("and " + std::to_string(worth - 96) + " more") != std::string::npos);
        CHECK(nv2a::most.push_bytes > 0 && nv2a::most.push_behind > 0 && nv2a::most.wait_us > 0);
        printf("  %.1f words a us: %u waits, frame %u us, cpu %u us\n", speed, all, (unsigned)nv2a::last.frame_us, (unsigned)nv2a::last.cpu_us);
    }
    /* new data in the middle of a frame */
    Setup t;
    Game g = t.game({}, seed);
    g.draw(GX_TRIANGLES, 6), GXFlush();
    const uint32_t before = t.c.syncs;
    g.draw(GX_TRIANGLES, 6), GXFlush();
    CHECK(t.c.syncs == before);
    gxb::gx::gx_data_written();
    g.draw(GX_TRIANGLES, 6), GXFlush();
    CHECK(t.c.syncs == before + 1);
    t.end();
}

/* Full push buffer: the wait is counted under its own name */
void full() {
    Setup t(64 * 1024, 1024 * 1024);
    t.c.speed = 0.2;
    Game g = t.game({}, seed);
    for (int i = 0; i < 2500; i++) g.call(), g.draw(GX_TRIANGLES, 3);
    GXFlush(), nv2a::present();
    printf("  %u bytes in a frame, waited %u us for room and %u us at fences\n", (unsigned)nv2a::last.push_bytes,
           (unsigned)nv2a::last.wait_us[nv2a::WAIT_PUSH], (unsigned)nv2a::last.wait_us[nv2a::WAIT_FENCE]);
    CHECK(nv2a::last.wait_us[nv2a::WAIT_PUSH] > 0);
    t.end();
}

/* The values of methods.inc do refuse things */
void decoder() {
    const auto wrong = [](uint32_t at, uint32_t v) {
        const chip::Method* m = chip::methods().by_offset[at / 4];
        CHECK(m);
        return chip::Methods::wrong(*m, v) != nullptr;
    };
    CHECK(!wrong(0x0354, 0x203) && wrong(0x0354, 3));                    /* depth function: GL's numbers, not GX's */
    CHECK(!wrong(0x0344, 0x302) && wrong(0x0344, 4));
    CHECK(!wrong(0x030C, 1) && wrong(0x030C, 2));
    CHECK(!wrong(0x0208, 0x128) && wrong(0x0208, 0x028) && wrong(0x0208, 0x12B));
    CHECK(wrong(0x0208, 0x09090223) && !wrong(0x0208, 0x09090213) && !wrong(0x0208, 0x09090228) && wrong(0x0208, 0x09090218) && wrong(0x0208, 0x09090219));
    CHECK(!wrong(0x0208, 0x123) && !wrong(0x0208, 0x129));               /* linear ones may differ: the console draws into these */
    CHECK(!wrong(0x1760, 0x1032) && wrong(0x1760, 0x1033));
    CHECK(!wrong(0x1B04, 0x00011229) && wrong(0x1B44, 0x0001F229));
    CHECK(wrong(0x0394, 0x7FC00000) && wrong(0x0110, 1));
    CHECK(!chip::methods().by_offset[0x0440 / 4]);                       /* a fixed-function matrix: nobody sends one */
    printf("  %zu methods\n", chip::methods().list.size());
}

std::vector<std::string> said;
void say(const char* format, ...) {
    char line[256];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    said.push_back(line);
}

/* A GPU that stops, and the report on it */
void hang() {
    gx::gx_set_driver(nullptr);
    Setup t;
    Game g = t.game({}, seed);
    for (int i = 0; i < 100; i++) g.call(), g.draw();
    GXFlush();
    t.c.kicked = t.c.put, t.c.pass(3000);
    t.c.stopped = true;
    t.c.registers[0x400704] = 0x000817FC;
    for (int i = 0; i < 5; i++) g.draw();
    GXFlush();
    said.clear();
    nv2a::wait_began(nv2a::WAIT_FENCE);
    const uint64_t get = t.c.get, before = t.c.ns;
    nv2a::dump(say);
    CHECK(t.c.get == get && t.c.ns == before);         /* it only looks */
    CHECK(said.size() == 1 + 4 + 16);
    CHECK(said[0].find("waiting for: fence") != std::string::npos);
    bool trapped = false, marked = false;
    for (const std::string& line : said) {
        CHECK(line.size() < 120 && !line.compare(0, 5, "[gpu]"));
        trapped |= line.find("trapped method 000817fc") != std::string::npos;
        if (line.compare(0, 6, "[gpu]>")) continue;
        marked = true;
        char want[40];
        snprintf(want, sizeof want, "%08x: %08x", chip::PUSH_GPU + (unsigned)(get % t.c.push.size()) * 4, t.c.push[get % t.c.push.size()]);
        CHECK(line.find(want) != std::string::npos);   /* the first word the GPU hasn't read */
    }
    CHECK(trapped && marked);
    if (getenv("GX_LOG")) for (const std::string& line : said) puts(line.c_str());
    t.c.stopped = false;
    t.end();
    printf("  %zu lines\n", said.size());
}

/* What the chip's tile registers may say */
void tiles() {
    Setup t;
    auto& r = t.c.registers;
    nv2a::Surfaces s;
    nv2a::config.gpu.surfaces(&s);
    const auto put = [&](uint32_t i, uint32_t start, uint32_t bytes, uint32_t pitch, bool depth) {
        for (uint32_t base : {0x100240u, 0x400900u}) {
            r[base + i * 16] = start | 1 | (depth ? 2 : 0);
            r[base + i * 16 + 4] = (start + bytes - 1) & ~0x3FFFu;       /* the low bits can read back as 0 */
            r[base + i * 16 + 8] = pitch;
        }
        for (uint32_t base : {0x100300u, 0x400980u}) r[base + i * 4] = depth ? 0x84000000u : 0;
    };
    const auto check = [&] { return nv2a::check_tiles(nv2a::config.gpu.reg, s); };
    CHECK(!check());                                                     /* none at all */
    const uint32_t one = 640 * 480 * 4;
    put(0, chip::COLOR_A, 2 * one, 2560, false), put(1, chip::DEPTH, one, 2560, true);
    CHECK(check());
    s.color = chip::COLOR_B;
    CHECK(check());                                                      /* the second color buffer is in the same tile */
    r[0x400980 + 4] = 0;
    CHECK(!check());                                                     /* PGRAPH's copy differs */
    r[0x100304] = 0;
    CHECK(!check());                                                     /* depth without compression */
    put(1, chip::DEPTH, one, 2560, true), r[0x100248] = r[0x400908] = 5120;
    CHECK(!check());
    put(0, chip::COLOR_A, one, 2560, false);
    CHECK(!check());                                                     /* only the first color buffer */
    CHECK(t.c.log.back().find("tile 1, compressed") != std::string::npos);
    t.end();
}

uint8_t copy_memory[nv2a::kTestCopies];

/* Copies of the picture: what they hold for each format, their memory, and that the layer's state survives them */
void copies() {
    Setup t;
    picture::Screen screen;
    screen.attach(t.c);
    memset(copy_memory, 0xEE, sizeof copy_memory);
    enum { ROOM = 256 * 1024 };
    nv2a::start(chip::config(t.c, copy_memory, ROOM));
    GXInit(t.fifo, 0x80000);
    t.c.check_twice = false;
    for (uint32_t y = 0; y < 480; y++)
        for (uint32_t x = 0; x < 640; x++) {
            const uint32_t v = (x * 3 & 255) << 16 | (y * 5 & 255) << 8 | ((x + y) & 255) | (x * y & 255) << 24;
            memcpy(&screen.color[t.c.back - chip::COLOR_A + (y * 640 + x) * 4], &v, 4);
        }
    char names[40];
    const auto find = [](const void* p) {
        gx::TexQuery q = {};
        q.image = p;
        return nv2a::copy_find(q);
    };
    /* what the texture unit makes of a texel */
    const auto at = [&](const GxbTexture* r, uint32_t x, uint32_t y, double out[4]) {
        picture::Screen::Unit u = {&t.c, r->rt_gpu_address, r->nv_format, 0x0303, 0, r->nv_control1, 0, r->nv_image_rect};
        const picture::Texel v = u.texel(0, (int)x, (int)y);
        for (int i = 0; i < 4; i++) out[i] = v.c[i] * 255;
    };
    /* the formats and what a texel of each is: GX's own sums, in 1/255 */
    static const struct { uint8_t format; uint32_t bytes; } formats[] = {{0x00, 1}, {0x01, 1}, {0x02, 2}, {0x03, 2}, {0x04, 2}, {0x05, 4}, {0x06, 4}, {0x20, 1},
        {0x22, 2}, {0x23, 2}, {0x27, 1}, {0x28, 1}, {0x29, 1}, {0x2A, 1}};
    for (const auto& f : formats)
        for (int half = 0; half < 2; half++) {
            gx::Copy c = {};
            c.dest = names, c.x = 101, c.y = 57, c.w = 90, c.h = 60, c.format = f.format, c.half = (uint8_t)half;
            c.full_w = (uint16_t)(100 >> half), c.full_h = (uint16_t)(60 >> half);      /* cut off by the screen's edge */
            nv2a::copy_done(names);
            nv2a::most.copies_bytes = 0;
            nv2a::copy_texture(c);
            t.c.finish();
            CHECK(nv2a::most.copies_bytes == ((90u >> half) * f.bytes + 63 & ~63u) * (60u >> half));
            const GxbTexture* r = find(names);
            CHECK(r && r->magic == GXB_TEX_MAGIC && r->width == 90 >> half && r->height == 60 >> half && r->flags & GXB_TEX_LINEAR);
            CHECK(r->src_width == 100 >> half && r->src_height == 60 >> half);
            for (int y = 0; y < r->height; y++)
                for (int x = 0; x < r->width; x++) {
                    double sum[4] = {};
                    const int n = half + 1;
                    for (int k = 0; k < n * n; k++) {
                        const picture::Rgba8 p = screen.look(t.c.back, 101 + x * n + k % n, 57 + y * n + k / n);
                        sum[0] += p.r, sum[1] += p.g, sum[2] += p.b, sum[3] += p.a;
                    }
                    for (double& v : sum) v /= n * n;
                    double off[4] = {1.6, 1.6, 1.6, 1.6};
                    const auto all = [&](double v) { sum[0] = sum[1] = sum[2] = v; };
                    const double bright = (66 * sum[0] + 129 * sum[1] + 25 * sum[2]) / 256 + 16, alpha = sum[3];
                    switch (f.format) {
                    case 0x00: case 0x01: all(bright), sum[3] = bright; break;
                    case 0x02: case 0x03: all(bright); break;
                    case 0x04: sum[3] = 255, off[0] = off[2] = 5.1, off[1] = 3.1; break;
                    case 0x20: case 0x28: sum[3] = sum[0], all(sum[0]); break;
                    case 0x22: case 0x23: all(sum[0]); break;
                    case 0x27: all(alpha); break;
                    case 0x29: sum[3] = sum[1], all(sum[1]); break;
                    case 0x2A: sum[3] = sum[2], all(sum[2]); break;
                    }
                    double got[4];
                    at(r, (uint32_t)x, (uint32_t)y, got);
                    for (int i = 0; i < 4; i++)
                        if (fabs(got[i] - sum[i]) > off[i]) printf("format %x half %d at %d %d: wanted %g, got %g\n", f.format, half, x, y, sum[i], got[i]), rec::fail("a copy is wrong", i);
                }
        }
    /* With BEND_LINEAR no copy is swizzled, whatever is said of it */
    {
        nv2a::bend_copy = nv2a::BEND_LINEAR;
        gx::Copy c = {};
        c.dest = names + 3, c.w = 90, c.h = 40, c.format = 4;
        nv2a::copy_bends(names + 3, true), nv2a::copy_texture(c);
        const GxbTexture* const r = find(names + 3);
        CHECK(r && r->flags & GXB_TEX_LINEAR && !nv2a::copy_bent_far(r->rt_gpu_address));
        nv2a::copy_texture(c);
        CHECK(find(names + 3)->flags & GXB_TEX_LINEAR);
    }
    /* one that a draw bends by more than 8 pixels: from the next copy on it is swizzled. Where the power of two costs no more memory, as it
     * is with its edge repeated, else in half the columns */
    for (const nv2a::BendCopy as : {nv2a::BEND_565, nv2a::BEND_8888})
    for (int tight = 0; tight < 2; tight++) {
        nv2a::bend_copy = as;
        const int bytes = as == nv2a::BEND_565 ? 2 : 4;
        nv2a::start(chip::config(t.c, copy_memory, ROOM));
        const int wide = tight ? 90 : 126, tall = tight ? 40 : 64;
        gx::Copy c = {};
        c.dest = names + 1, c.x = 101, c.y = 57, c.w = (uint16_t)wide, c.h = (uint16_t)tall, c.full_w = (uint16_t)(wide + 10), c.full_h = c.h, c.format = 4;
        nv2a::copy_texture(c);
        const GxbTexture* r = find(names + 1);
        CHECK(r && r->flags & GXB_TEX_LINEAR && !nv2a::copy_bent_far(r->rt_gpu_address + 128) && nv2a::copy_bent_far(r->rt_gpu_address));
        nv2a::copy_texture(c), t.c.finish();
        r = find(names + 1);
        const int across = tight ? 64 : 128;
        CHECK(r && !(r->flags & GXB_TEX_LINEAR) && r->flags & GXB_TEX_PADDED && !nv2a::copy_bent_far(r->rt_gpu_address));
        CHECK((r->nv_format >> 20 & 15) == (tight ? 6u : 7u) && (r->nv_format >> 24 & 15) == 6 && r->pixel_size == (uint32_t)(across * 64 * bytes) && (r->nv_format >> 8 & 0xFF) == (bytes == 2 ? 5u : 6u));
        /* what coordinates of 0..1 are multiplied by: the game believes in 10 pixels more than the screen had */
        CHECK(fabsf((float)r->src_width / r->width - (tight ? 100.0f / 90 : 136.0f / 128)) < 1e-6f && r->src_height == tall && r->height == 64);
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < across; x++) {
                const double from = tight ? (x + 0.5) * wide / 64 - 0.5 : std::min(x, wide - 1);
                const int a = std::max((int)floor(from), 0), b = std::min(a + 1, wide - 1), row = 57 + std::min(y, tall - 1);
                const picture::Rgba8 p = screen.look(t.c.back, 101 + a, row), q = screen.look(t.c.back, 101 + b, row);
                const double part = std::max(from - a, 0.0), want[3] = {p.r + (q.r - p.r) * part, p.g + (q.g - p.g) * part, p.b + (q.b - p.b) * part};
                double got[4];
                at(r, (uint32_t)x, (uint32_t)y, got);
                for (int i = 0; i < 3; i++)
                    if (fabs(got[i] - want[i]) > 5.2) printf("tight %d at %d %d: wanted %g, got %g\n", tight, x, y, want[i], got[i]), rec::fail("a swizzled copy is wrong", i);
            }
    }
    /* the game may say so before: then the first copy is right too, and what a draw finds out holds until the game says something else */
    {
        gx::Copy c = {};
        c.dest = names + 2, c.w = 90, c.h = 40, c.format = 4;
        const auto linear = [&](bool yes) {
            nv2a::copy_bends(names + 2, yes), nv2a::copy_texture(c);
            const GxbTexture* const r = find(names + 2);
            return r && r->flags & GXB_TEX_LINEAR;
        };
        CHECK(!linear(true) && !linear(true) && linear(false) && linear(false));
        CHECK(nv2a::copy_bent_far(find(names + 2)->rt_gpu_address) && !linear(false) && !linear(false) && !linear(true) && linear(false));
    }
    nv2a::bend_copy = nv2a::BEND_LINEAR;
    nv2a::start(chip::config(t.c, copy_memory, ROOM));
    CHECK(t.c.reg(0x0210) == t.c.back && t.c.reg(0x0214) == chip::DEPTH && t.c.reg(0x020C) == (2560 | 2560 << 16) && t.c.reg(0x0200) == 640u << 16);
    /* many: old ones make room, and no two overlap */
    for (int i = 0; i < 40; i++) {
        gx::Copy c = {};
        c.dest = names + i, c.w = (uint16_t)(20 + i * 7 % 90), c.h = (uint16_t)(20 + i * 5 % 60), c.format = 6;
        nv2a::copy_texture(c);
        std::vector<std::pair<uint32_t, uint32_t>> held;
        for (int k = i / 4 * 4; k <= i; k++)             /* those of this frame: asking for one keeps it */
            if (const GxbTexture* r = find(names + k)) held.emplace_back(r->rt_gpu_address, r->rt_gpu_address + r->pixel_size);
        std::sort(held.begin(), held.end());
        for (size_t k = 1; k < held.size(); k++) CHECK(held[k - 1].second <= held[k].first);
        CHECK(held.size() == (size_t)(i % 4 + 1) && held.back().second <= chip::COPIES + ROOM);
        if (i % 4 == 3) nv2a::present();
    }
    gx::Copy big = {};
    big.dest = names, big.w = 640, big.h = 480, big.format = 6;
    nv2a::copy_texture(big), nv2a::copy_texture(big);
    big.format = 0x16;
    nv2a::copy_texture(big);
    t.c.finish();
    int memory = 0, depth = 0;
    for (const std::string& line : t.c.log) memory += line.find("out of memory") != std::string::npos, depth += line.find("depth reads as near") != std::string::npos;
    CHECK(memory == 1 && depth == 1);
    double zero[4];
    at(find(names), 9, 0, zero);
    CHECK(zero[0] == 0 && zero[1] == 0 && zero[2] == 0 && zero[3] == 0);
    t.end();
    /* and draws around copies are as right as without them */
    Setup u;
    nv2a::start(chip::config(u.c, copy_memory, sizeof copy_memory));
    u.c.check_twice = false;
    u.c.on_immediate = nullptr;
    Game g = u.game({}, seed);
    for (int i = 0; i < 150; i++) {
        g.call(), g.draw();
        if (i % 7) continue;
        gx::Copy c = {};
        c.dest = names, c.w = c.h = 64, c.format = 6;
        GXFlush();
        nv2a::copy_texture(c);
    }
    u.end();
}

/* What the game asks of the picture, in pictures of one to four steps. The answers come in the same steps whether the GPU is quick or
 * slow, asking and looking never waits, and nothing is told of a picture that was never asked about. */
std::string asked(double speed, uint32_t s) {
    static std::vector<uint8_t> memory(nv2a::kTestMemory);
    static uint8_t fifo[gx::kFifoUsed + 64];
    Setup t(1024 * 1024, gx::kRingSize);
    picture::Screen screen;
    screen.attach(t.c);
    t.c.m.regions.push_back({chip::TEST_MEMORY, memory.data(), (uint32_t)memory.size()});
    t.c.speed = speed;
    nv2a::start(chip::config(t.c, copy_memory, sizeof copy_memory));
    CHECK(nv2a::test_load({memory.data(), chip::TEST_MEMORY, (uint32_t)memory.size()}, fifo, sizeof fifo));
    t.c.check_twice = false;
    nv2a::test_draw(0, 0, "");
    std::mt19937 rng(s);
    const float n = 100, f = 800000, m[4][4] = {{1.8f, 0, 0, 0}, {0, 2.4f, 0, 0}, {0, 0, -n / (f - n), -f * n / (f - n)}, {0, 0, -1, 0}};
    static const float same[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    GxbDepth depth = {};
    unsigned question[2] = {}, seen = 0;
    std::string told;
    std::vector<float> walls;                            /* how far the wall was in each picture */
    bool marked = false, asking = true;
    for (int picture = 0, quiet = 0; picture < 60; picture++) {
        if (marked) GXWaitDrawDone();                    /* as gxb_frame_steps() */
        GXSetDrawDone();
        marked = true;
        const uint32_t before = t.c.relaxed;
        const int steps = 1 + (int)(rng() % 4);
        for (int i = 0; i < steps; i++) {
            unsigned z = 0;
            const int there = gxb_depth_answer(&depth, &z);
            quiet = asking ? 0 : quiet + 1;
            told += there ? '1' : '0';
            if (picture < 2) CHECK(!there);
            else if (asking && picture < 40) CHECK(there);     /* in every step, so nothing blinks */
            if (quiet > 8) CHECK(!there);
            if (!there || !asking) continue;
            const float d = f * n / (f - (float)z / 16777215 * (f - n)), was = walls[(size_t)picture - 2];
            const bool jumped = picture < 4 || std::max(was / walls[(size_t)picture - 4], walls[(size_t)picture - 4] / was) > 1.1f;
            if (std::fabs(d / was - 1) > (jumped ? 0.04f : 0.002f)) rec::fail("a wrong distance", (long)d, (long)was);
        }
        for (unsigned& q : question) {
            if (!q) continue;
            const int there = gxb_points_answer(q, 17, &seen);
            if (there == 1) CHECK(seen == 0x0FF01), q = 0;
            CHECK(there >= 0);
        }
        asking = picture < 40;
        walls.push_back(picture && rng() % 8 ? walls.back() * (0.99f + (float)(rng() % 100) / 5000) : 300 + (float)(rng() % 50000));
        const float d = walls.back();
        GXSetProjection(m, static_cast<GXProjectionType>(GX_PERSPECTIVE));
        GXSetViewport(0, 0, 640, 480, 0, 1);
        GXSetScissor(0, 0, 640, 480);
        GXLoadPosMtxImm(same, GX_PNMTX0), GXSetCurrentMtx(GX_PNMTX0);
        GXSetZMode(1, GX_LEQUAL, 1), GXSetCullMode(GX_CULL_NONE), GXSetNumChans(0);
        GXClearVtxDesc(), GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
        GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
        GXBegin(GX_TRIANGLES, GX_VTXFMT0, 3);
        GXPosition3f32(-3 * d, -3 * d, -d), GXPosition3f32(3 * d, -3 * d, -d), GXPosition3f32(0, 5 * d, -d);
        if (asking) {
            float projection[7], viewport[6];
            GXGetProjectionv(projection), GXGetViewportv(viewport);
            gxb_depth_ask(&depth, 320, 240, projection, viewport);
            float at[17][3];
            for (int i = 0; i < 17; i++) {
                const float far = i && i < 8 + 8 && i >= 8 ? 0.5f : 2;
                at[i][0] = (float)(i - 8) * far * d / 100, at[i][1] = 0, at[i][2] = -far * d;
            }
            at[0][2] = -0.5f * d, at[16][0] = 0, at[16][1] = 0, at[16][2] = -2 * d;
            question[picture & 1] = gxb_points_ask(at, 17);
        }
        CHECK(t.c.relaxed == before);
        GXSetZMode(1, GX_LEQUAL, 1), GXSetColorUpdate(1), GXSetAlphaUpdate(1);
        GXCopyDisp(memory.data(), 1);
    }
    /* What is older than the last kCounts has no answer any more, and neither has what was never asked */
    const float point[1][3] = {{0, 0, -1000}};
    const unsigned first = gxb_points_ask(point, 1);
    CHECK(gxb_points_answer(first, 1, &seen) == 0 && gxb_points_answer(0, 1, &seen) == -1);
    GXDrawDone();
    CHECK(gxb_points_answer(first, 1, &seen) == 1 && seen == 1);
    for (int i = 0; i < gx::kCounts; i++) gxb_points_ask(point, 1);
    CHECK(gxb_points_answer(first, 1, &seen) == -1);
    t.c.finish();
    gx::gx_set_driver(nullptr);
    return told;
}
void counts() {
    for (uint32_t s = seed; s < seed + 3; s++) CHECK(asked(200, s) == asked(4, s));
}

/* Which side of a triangle GX calls the front, by the game's own ShadowVolumeBox::drawShape: its two passes only mark what lies inside
 * the box if GX_CULL_BACK leaves the near faces (GX_GEQUAL, first GX_CULL_FRONT added, then GX_CULL_BACK taken away). Its corners in its
 * order, side = x, up = y, front = z, and the depth in the middle of the picture says which face is there. */
void closed() {
    static const int kPoints[8][3] = {{1, 1, 1}, {1, 1, -1}, {1, -1, 1}, {1, -1, -1}, {-1, 1, 1}, {-1, 1, -1}, {-1, -1, 1}, {-1, -1, -1}};
    static const int kStrip[10] = {0, 1, 2, 3, 6, 7, 4, 5, 0, 1}, kFront[6] = {0, 0, 2, 6, 4, 0}, kBehind[6] = {1, 1, 5, 7, 3, 1};     /* 12 and 13 are 0 and 1 without a way down */
    uint32_t got[3];
    for (int cull = 0; cull < 3; cull++) {
        Setup t;
        t.c.m.on_draw = nullptr;
        picture::Screen screen;
        screen.attach(t.c);
        std::fill(screen.depth.begin(), screen.depth.end(), 0xFF);
        GXInit(t.fifo, 0x80000);
        const float n = 10, f = 1000, m[4][4] = {{1.5f, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, -n / (f - n), -f * n / (f - n)}, {0, 0, -1, 0}};
        const float c = 0.8f, s = 0.6f, at[3][4] = {{c, 0, s, 0}, {0, 1, 0, 0}, {-s, 0, c, -200}};
        GXSetProjection(m, static_cast<GXProjectionType>(GX_PERSPECTIVE));
        GXSetViewport(0, 0, 640, 480, 0, 1), GXSetScissor(0, 0, 640, 480);
        GXLoadPosMtxImm(at, GX_PNMTX0), GXSetCurrentMtx(GX_PNMTX0);
        GXSetZMode(1, GX_ALWAYS, 1), GXSetNumChans(0);                       /* so that what isn't culled is seen, in the order drawn */
        GXSetCullMode(static_cast<GXCullMode>(cull == 0 ? GX_CULL_BACK : cull == 1 ? GX_CULL_FRONT : GX_CULL_NONE));
        if (cull == 2) GXSetZMode(1, GX_LEQUAL, 1);
        GXClearVtxDesc(), GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
        GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
        const auto send = [](GXPrimitive kind, const int* list, int count) {
            GXBegin(kind, GX_VTXFMT0, (u16)count);
            for (int i = 0; i < count; i++) GXPosition3f32((float)kPoints[list[i]][0] * 40, (float)kPoints[list[i]][1] * 40, (float)kPoints[list[i]][2] * 40);
        };
        send(static_cast<GXPrimitive>(GX_TRIANGLESTRIP), kStrip, 10), send(static_cast<GXPrimitive>(GX_TRIANGLEFAN), kFront, 6), send(static_cast<GXPrimitive>(GX_TRIANGLEFAN), kBehind, 6);
        GXFlush(), t.c.finish();
        uint32_t word;
        memcpy(&word, &screen.depth[(240 * 640 + 320) * 4], 4);
        got[cull] = word >> 8;
    }
    printf("  the depth in the middle of the shadow box: %u with GX_CULL_BACK, %u with GX_CULL_FRONT, %u for the nearest\n", got[0], got[1], got[2]);
    CHECK(got[0] == got[2] && got[1] > got[0]);
}

/* Page 12's ways on a console that stops */
void bend_ways() {
    using nv2a::TestWays;
    TestWays w;
    char file[TestWays::HEAD + TestWays::COUNT];
    CHECK(!w.begin(nullptr, 0) && w.now == 0);
    w.is[0] = TestWays::TRYING, w.file(file);
    CHECK(w.begin(file, sizeof file) && w.now == 1 && w.is[0] == TestWays::STOPPED && w.is[1] == TestWays::NEW);      /* it stopped at the first */
    w.next();
    CHECK(w.now == 2);
    w.next();
    CHECK(w.now == 1);                                                      /* the first never again */
    w.is[1] = TestWays::PASSED, w.file(file);
    CHECK(!w.begin(file, sizeof file) && w.now == 1 && w.is[1] == TestWays::PASSED);
    w.is[1] = TestWays::TRYING, w.file(file);
    CHECK(w.begin(file, sizeof file) && w.now == 2);
    w.is[2] = TestWays::TRYING, w.file(file);
    CHECK(w.begin(file, sizeof file) && w.now == 2 && w.is[2] == TestWays::STOPPED);       /* there is no other */
    file[0] = 'x';
    CHECK(!w.begin(file, sizeof file) && w.now == 0 && !w.begin(file, 3));
}

void smaller(Setup& t, picture::Screen& screen) {
    constexpr float K = 0.9375f;
    constexpr int X = 28, Y = 16;
    gx::gx_set_target(gx::Target{X, Y, K, K, 640, 480, 16777215.0f, 0});
    std::fill(screen.color.begin(), screen.color.end(), 0);      /* src/hw/video.cpp does that beside the picture */
    int bad = 0, cells_seen = 0;
    nv2a::test_draw(0, 0, ""), t.c.finish();
    for (unsigned page = 0; page < nv2a::test_pages(); page++) {
        const bool counting = !strcmp(nv2a::test_name(page), "VISIBILITY COUNTS"), bent = page == nv2a::test_bent_page();
        nv2a::bend_copy = bent ? nv2a::BEND_565 : nv2a::BEND_LINEAR;
        screen.rounding = strcmp(nv2a::test_name(page), "WATER") ? NvRounding::kFloat : NvRounding::kNearest;
        for (int i = counting ? 0 : 1; i < 2; i++) nv2a::test_draw(page, 1.3f, "");
        const uint32_t shown = t.c.back == chip::COLOR_A ? chip::COLOR_B : chip::COLOR_A;
        t.c.finish();
        if (!pictures.empty()) screen.save(shown, pictures + "/small" + std::to_string(page) + ".ppm");
        unsigned n;
        const nv2a::TestCell* const cells = nv2a::test_cells(&n);
        for (unsigned i = 0; i < n; i++) {
            const nv2a::TestCell& c = cells[i];
            const int x0 = X + c.x * 15 / 16, y0 = Y + (int)((float)c.y * K) + 1, w = c.w * 15 / 16, h = (int)((float)c.h * K) - 2;
            int wrong = 0, worst = 0;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    const picture::Rgba8 a = screen.look(shown, x0 + x, y0 + y), b = screen.look(shown, x0 + w + x, y0 + y);
                    const int off = std::max({abs(a.r - b.r), abs(a.g - b.g), abs(a.b - b.b)});
                    wrong += off > c.tolerance, worst = std::max(worst, off);
                }
            cells_seen++;
            /* These compare with what is right for a square of 64 pixels only: the smaller level of a texture, two pixels made one, a count */
            static const char* const other[] = {"MIPMAPS", "LOD BIAS +1", "MAX LOD 2", "TEX MATRIX", "COPY HALF", "I8 HALF", "COUNT PIXELS",
                                              "EYE LIGHT", "RIM X4"};     /* faces of 7.5 pixels */
            bool skip = false;
            for (const char* o : other) skip |= !strcmp(c.label, o);
            if (skip || wrong <= w * h / 20) continue;
            printf("  smaller, %s, %s: %d of %d pixels differ, by up to %d (allowed %d)\n", nv2a::test_name(page), c.label, wrong, w * h, worst, c.tolerance);
            bad++;
        }
        for (int y = 0; y < 480; y++)                             /* nothing beside it */
            for (int x = 0; x < 640; x++) {
                const bool inside = x >= X && x < X + 600 && y >= Y && y < Y + 450;
                const picture::Rgba8 a = screen.look(shown, x, y);
                if (!inside && (a.r | a.g | a.b)) rec::fail("something was drawn beside the picture", x, y);
            }
    }
    printf("  a picture of 600 x 450: %d cells of %d differ\n", bad, cells_seen);
    CHECK(!bad);
    gx::gx_set_target(gx::Target{0, 0, 1, 1, 640, 480, 16777215.0f, 0});
}

/* The owner's test pages, drawn by the model: both halves of every cell must agree */
void pages() {
    static std::vector<uint8_t> memory(nv2a::kTestMemory);
    static uint8_t fifo[gx::kFifoUsed + 64];
    Setup t(1024 * 1024, gx::kRingSize);
    picture::Screen screen;
    screen.attach(t.c);
    t.c.m.regions.push_back({chip::TEST_MEMORY, memory.data(), (uint32_t)memory.size()});
    nv2a::start(chip::config(t.c, copy_memory, sizeof copy_memory));
    CHECK(nv2a::test_load({memory.data(), chip::TEST_MEMORY, (uint32_t)memory.size()}, fifo, sizeof fifo));
    t.c.check_twice = false;                             /* the copies send everything again */
    const auto unknown = gx::gx_note_count("tex_unknown");
    int bad = 0, halves = 0, fog = 0, cut = 0;
    std::vector<uint8_t> culled;
    nv2a::test_draw(0, 0, "");                           /* its clear makes the first clean picture */
    t.c.finish();
    const bool upside_down = t.c.m.nv.at(0x09C4) == 0x3F800000;
    for (unsigned page = 0, way = 0; page < nv2a::test_pages(); page++) {
        /* the GPU starts in the middle of a picture at each count. That is drawn four times, the second time as before G17 */
        const bool counting = !strcmp(nv2a::test_name(page), "VISIBILITY COUNTS");
        /* the screen's copy that is bent, in the three ways the console may take. The last cuts the bend, so one cell is wrong there */
        const bool bent = page == nv2a::test_bent_page();
        static const nv2a::BendCopy bends[3] = {nv2a::BEND_565, nv2a::BEND_8888, nv2a::BEND_LINEAR};
        nv2a::bend_copy = bent ? bends[way] : nv2a::BEND_565;
        if (bent) nv2a::test_way = nv2a::kTestWays[way], nv2a::test_way_states = "1 NEW, 2 NEW, 3 NEW";
        static const uint8_t guards[4] = {gx::RING_BREAK | gx::RING_GAP, 0, gx::RING_BREAK, gx::RING_GAP};
        const float seconds = 1.3f;
        gx::gx_ring_guard = guards[counting ? way : 0];
        t.c.eager = t.c.m.caches = true, t.c.m.stale = 0;
        const int bad_before = bad;
        screen.rounding = strcmp(nv2a::test_name(page), "WATER") ? NvRounding::kFloat : NvRounding::kNearest;    /* it compares sums */
        if (counting) nv2a::test_draw(page, seconds, "");     /* it shows the answers of the frame before */
        nv2a::test_draw(page, seconds, "16.7 MS CPU 2.1 WAIT 14.2 PUSH 23K TILES OK");
        /* the picture is complete, and the clear after it went into the other buffer */
        const uint32_t shown = t.c.back == chip::COLOR_A ? chip::COLOR_B : chip::COLOR_A;
        t.c.finish();
        if (!pictures.empty()) screen.save(shown, pictures + "/page" + std::to_string(page) + (way ? "_" + std::to_string(way + 1) : "") + ".ppm");
        if (screen.both_sides) {                             /* the same again with nothing culled: on a closed shape the near side hides the rest */
            int off = 0;
            for (size_t i = 0; i < culled.size(); i += 4) off += abs(culled[i] - screen.color[(shown - chip::COLOR_A) + i]) + abs(culled[i + 1] - screen.color[(shown - chip::COLOR_A) + i + 1]) > 40;
            printf("  %s: %d pixels are others without culling\n", nv2a::test_name(page), off);
            CHECK(off < 60);
            screen.both_sides = false;
            continue;
        }
        unsigned n;
        const nv2a::TestCell* cells = nv2a::test_cells(&n);
        for (unsigned i = 0; i < n; i++) {
            const nv2a::TestCell& c = cells[i];
            int wrong = 0, worst = 0;
            for (int y = 0; y < c.h; y++)
                for (int x = 0; x < c.w; x++) {
                    const picture::Rgba8 a = screen.look(shown, c.x + x, c.y + y), b = screen.look(shown, c.x + c.w + x, c.y + y);
                    const int off = std::max({abs(a.r - b.r), abs(a.g - b.g), abs(a.b - b.b)});
                    wrong += off > c.tolerance, worst = std::max(worst, off);
                }
            halves++;
            /* a pixel on an edge may fall to either side */
            if (wrong <= c.w * c.h / 500) continue;
            if (upside_down && !strncmp(c.label, "FOG ", 4)) { fog++; continue; }
            if (bent && way == 2 && !strcmp(c.label, "SCREEN BENT")) { cut++; continue; }
            bad++;
            printf("  %s, %s: %d pixels differ, by up to %d (allowed %d)\n", nv2a::test_name(page), c.label, wrong, worst, c.tolerance);
        }
        if (counting) {
            printf("  way %u: %d cells wrong, %u vertices from old lines\n", way + 1, bad - bad_before, t.c.m.stale);
            if (way == 1) CHECK(bad > bad_before && t.c.m.stale), bad = bad_before, t.c.m.stale = 0;      /* so the model has what the console did */
            if (++way < 4) { CHECK(!t.c.m.stale); page--; continue; }
            way = 0;
        }
        if (bent && ++way < 3) { page--; continue; }
        if (bent) CHECK(cut == 1), way = 0, nv2a::test_way = nv2a::test_way_states = nullptr;
        CHECK(!t.c.m.stale);
        printf("  page %u, %s: %u cells, %u draws, %u bytes pushed\n", page + 1, nv2a::test_name(page), n, (unsigned)nv2a::last.draws, (unsigned)nv2a::last.push_bytes);
        if (!page || !strcmp(nv2a::test_name(page), "SKINNED MESH")) {
            culled.assign(screen.color.begin() + (shown - chip::COLOR_A), screen.color.begin() + (shown - chip::COLOR_A) + 640 * 480 * 4);
            screen.both_sides = true, page--;
        }
    }
    /* The same pages as a picture of 600 x 450 inside the screen (U09): the state layer's target puts it there. A cell's halves are 60
     * columns apart then, still whole ones. Everything that reads a copy, bends it, looks through it or asks for a pixel is on them */
    smaller(t, screen);
    /* and while the vertices drift through the whole ring: 120 pictures are more than eight rounds of it */
    t.c.m.on_draw = [&](const rec::Nv& nv, const rec::DrawCall& d) { for (const uint32_t i : d.index) picture::Screen::fetch(t.c, nv, i); };
    for (unsigned page = 0; page < nv2a::test_pages(); page++) {
        if (strcmp(nv2a::test_name(page), "VISIBILITY COUNTS")) continue;
        t.c.eager = t.c.m.caches = true, t.c.m.stale = 0;
        const uint32_t before = gx::gx_stats.ring_bytes;
        for (int i = 0; i < 120; i++) nv2a::test_draw(page, 1.3f, ""), t.c.finish();
        printf("  120 pictures with counts: %u bytes of the ring, %u vertices from old lines\n", (unsigned)(gx::gx_stats.ring_bytes - before), t.c.m.stale);
        CHECK(!t.c.m.stale);
    }
    CHECK(gx::gx_note_count("tex_unknown") == unknown);
    if (fog) printf("  KNOWN FAULT, not in src/nv2a: %d fog cells are wrong, because src/sdk/gx/draw.cpp sends FOG_PARAMS (1, 1, 0).\n"
                    "  The vertex programs give the amount of fog and the combiners want 1 for none, so it has to be (2, -1, 0).\n", fog);
    if (bad) rec::fail("cells whose halves differ", bad, halves);
    gx::gx_set_driver(nullptr);
}

const struct { const char* name; void (*f)(); } kTests[] = {
    {"decoder", decoder}, {"random", random_draws}, {"fences", fences}, {"frames", frames}, {"full", full}, {"hang", hang},
    {"tiles", tiles}, {"copies", copies}, {"counts", counts}, {"closed", closed}, {"ways", bend_ways}, {"pages", pages}};

} /* namespace */

int main(int argc, char** argv) {
    std::vector<std::string> only;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--seed" && i + 1 < argc) seed = (uint32_t)atoi(argv[++i]);
        else if (a == "--count" && i + 1 < argc) count_ = (uint32_t)atoi(argv[++i]);
        else if (a == "--pictures" && i + 1 < argc) pictures = argv[++i];
        else only.push_back(a);
    }
    for (const auto& t : kTests) {
        bool run = only.empty();
        for (const auto& o : only) run |= o == t.name;
        if (!run) continue;
        printf("%s\n", t.name);
        fflush(stdout);
        t.f();
    }
    printf("all passed\n");
    return 0;
}

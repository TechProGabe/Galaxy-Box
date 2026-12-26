/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The chip model with a picture in it, what can be read back from it, and what drawing costs. */
#ifndef GXB_TESTS_FX_SCENE_H
#define GXB_TESTS_FX_SCENE_H
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "../nv2a/chip.h"
#include "../nv2a/picture.h"
#include "bridge.h"
#include "gxb/gpu.h"
#include "gxb/post.h"
#include "sdk/gx/gx_calls.h"

namespace fx {
using namespace gxb;
using rec::fail;

inline std::string pictures;
enum { POOL = 1740 * 1024, W = 640, H = 456, TOP = 12 };       /* the ledger's line; the picture in the middle of 480 lines */

struct Color { double v[4]; };                                 /* 0 to 255 */
struct Image {
    int w = 0, h = 0;
    std::vector<Color> at;
    Image() = default;
    Image(int w_, int h_) : w(w_), h(h_), at((size_t)(w_ * h_)) {}
    Color& operator()(int x, int y) { return at[(size_t)(y * w + x)]; }
    const Color& operator()(int x, int y) const { return at[(size_t)(y * w + x)]; }
    /* 0..1 over the whole image, linear filter, edges repeat */
    Color sample(double u, double v) const {
        const double x = u * w - 0.5, y = v * h - 0.5, fx = std::floor(x), fy = std::floor(y), a = x - fx, b = y - fy;
        const auto get = [&](double i, double k) -> const Color& { return (*this)(std::clamp((int)i, 0, w - 1), std::clamp((int)k, 0, h - 1)); };
        Color c;
        for (int i = 0; i < 4; i++)
            c.v[i] = (get(fx, fy).v[i] * (1 - a) + get(fx + 1, fy).v[i] * a) * (1 - b) + (get(fx, fy + 1).v[i] * (1 - a) + get(fx + 1, fy + 1).v[i] * a) * b;
        return c;
    }
};

/* What the chip did, and a guess at how long it takes: four pixels a clock with up to two textures, half that with more, at 233
 * MHz; or the bytes it moves at 3.2 GB/s, half of what the memory can do, if that is longer. Depth counts as 4 bytes though it is
 * compressed, and every texture read as a whole texel though a magnified texture is read once for many pixels. 20 us for each
 * wait for idle around a change of target. Only a console can say what is true. */
struct Cost {
    uint64_t passes = 0, pixels = 0, written = 0, reads = 0, bytes = 0, targets = 0;
    double ms = 0;
    Cost operator-(const Cost& o) const { return {passes - o.passes, pixels - o.pixels, written - o.written, reads - o.reads, bytes - o.bytes, targets - o.targets, ms - o.ms}; }
    void print(const char* what) const {
        printf("  %-34s %2u passes, %7u pixels, %7u written, %7u reads, %8u bytes, %2u changes of target: %.2f ms\n", what, (unsigned)passes, (unsigned)pixels,
               (unsigned)written, (unsigned)reads, (unsigned)bytes, (unsigned)targets, ms);
    }
};

struct Machine {
    chip::Chip c{1024 * 1024 / 4, 256 * 1024};
    picture::Screen screen;
    std::vector<uint8_t> pool = std::vector<uint8_t>(POOL, 0xEE);
    alignas(32) uint8_t fifo[gx::kFifoUsed + 64];
    Cost cost;
    explicit Machine(int wide = 0) {
        c.check_twice = false;
        screen.attach(c);
        const auto draw = c.m.on_draw;
        const auto quad = c.on_immediate;
        c.m.on_draw = [this, draw](const rec::Nv& nv, const rec::DrawCall& d) { count(nv, [&] { draw(nv, d); }); };
        c.on_immediate = [this, quad](chip::Chip& k) { count(k.m.nv, [&] { quad(k); }); };
        gx::gx_stats = gx::Stats{};
        nv2a::start(chip::config(c, pool.data(), POOL));
        GXInit(fifo, sizeof fifo);
        gx::gx_set_target(gx::Target{0, TOP, 1, 1, 640, 480, 16777215.0f, 0});
        GXSetViewport(0, 0, W, H, 0, 1), GXSetScissor(0, 0, W, H);
        GXSetPixelFmt(GX_PF_RGBA6_Z24, GX_ZC_LINEAR);
        g_scene(wide);
    }
    ~Machine() { gx::gx_set_driver(nullptr); }
    uint32_t target = 0;
    template <class F> void count(const rec::Nv& nv, F draw) {
        const uint64_t pixels = screen.pixels, written = screen.written, reads = screen.reads;
        draw();
        const auto opt = [&](uint32_t at) { return nv.set[at / 4] ? nv.reg[at / 4] : 0; };
        const uint32_t kind = c.reg(0x0208) & 15, bytes = kind == 8 ? 4 : kind == 9 ? 1 : 2;
        const uint64_t p = screen.pixels - pixels, w = screen.written - written, r = screen.reads - reads;
        uint64_t moved = w * bytes * (opt(0x0304) ? 2 : 1) + (opt(0x030C) || opt(0x032C) ? p * 4 : 0) + (opt(0x032C) ? p * 4 : 0);
        for (uint32_t u = 0; u < 4 && p; u++)
            if (nv.at(0x1E70) >> u * 5 & 31 && opt(0x1B0C + u * 64) >> 30 & 1) {
                const uint32_t f = nv.at(0x1B04 + u * 64) >> 8 & 0xFF;
                moved += p * (f == 0x1B || f == 1 ? 1 : f == 0x12 || f == 6 ? 4 : 2);
            }
        cost.passes++, cost.pixels += p, cost.written += w, cost.reads += r, cost.bytes += moved;
        const double fill = (double)p / 4 * (r > p * 2 ? 2 : 1) / 233e6, memory = (double)moved / 3.2e9;
        cost.ms += std::max(fill, memory) * 1000;
        if (c.reg(0x0210) != target) target = c.reg(0x0210), cost.targets++, cost.ms += 0.02;
    }
    Cost so_far() {
        GXFlush(), c.finish();
        return cost;
    }
    Image look() {
        GXFlush(), c.finish();
        Image out(W, H);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const picture::Rgba8 p = screen.look(c.back, x, y + TOP);
                out(x, y) = {{(double)p.r, (double)p.g, (double)p.b, (double)p.a}};
            }
        return out;
    }
    std::vector<uint32_t> zs() {                               /* depth << 8 | stencil */
        GXFlush(), c.finish();
        std::vector<uint32_t> out(W * H);
        for (int y = 0; y < H; y++) memcpy(&out[(size_t)(y * W)], &screen.depth[(size_t)((y + TOP) * 2560)], W * 4);
        return out;
    }
    void show() {                                              /* as MainLoopFramework: cleared with what the switches allow */
        GXSetColorUpdate(GX_TRUE), GXSetAlphaUpdate(GX_TRUE), GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
        GXSetCopyClear(GXColor{0, 0, 0, 0}, 0xFFFFFF);
        GXSetDispCopySrc(0, 0, W, H), GXSetDispCopyDst(W, H);
        GXCopyDisp(fifo, GX_TRUE);
    }
    unsigned logged(const char* what) const {
        unsigned n = 0;
        for (const auto& line : c.log) n += line.find(what) != std::string::npos;
        return n;
    }
    void save(const std::string& name) {
        GXFlush(), c.finish();
        if (!pictures.empty()) screen.save(c.back, pictures + "/" + name + ".ppm");
    }
    unsigned held() {                                          /* bytes of copies */
        return (unsigned)nv2a::most.copies_bytes;
    }
};

/* ---- plain drawing with a camera: near 100, far 500000, 45 degrees, as the stand-ins say ---- */
struct V3 { double x, y, z; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
inline double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 unit(V3 a) { return a * (1 / std::sqrt(dot(a, a))); }
enum { NEAR_Z = 100, FAR_Z = 500000 };
inline const double kTan = std::tan(M_PI / 8);                 /* half of 45 degrees */

void camera(bool wide = false);                                /* and plain state: vertex colors, depth on, nothing else */
void vertex(V3 p, uint32_t rgba);
void plain_quad(V3 a, V3 b, V3 c, V3 d, uint32_t rgba);
/* Two pictures' difference: at most `most` anywhere but in `apart` of a million pixels, and `mean` on average */
void same(const Image& got, const Image& want, double most, double mean, const char* what, int apart = 0);

} /* namespace fx */
#undef CHECK
#define CHECK(x) do { if (!(x)) printf("%s:%d: %s\n", __FILE__, __LINE__, #x), fx::fail("check failed"); } while (0)

struct FxTest { const char* name; void (*f)(); };
extern const FxTest kPostTests[], kShadowTests[];              /* until a NULL name */
#endif

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Draws what the chip model is told to draw, slowly and plainly: vertex programs (tests/vp), triangles, textures,
 * register combiners (tests/tev), fog, tests, blending. For seeing that the test pages look as their text says, and that
 * both halves of each cell agree, before the owner looks at them on a console.
 *
 * From the names and fields of nv2a_regs.h and what they mean in OpenGL. Not measured: how the console rounds, where
 * exactly it samples, how it works out the mipmap level. No lines or anti-aliasing. */
#ifndef GXB_TESTS_NV2A_PICTURE_H
#define GXB_TESTS_NV2A_PICTURE_H

#include "../tev/nv2a_model.h"
#include "chip.h"
#include "gx/vp/vp.h"
#include "vp_run.h"

namespace picture {
using chip::Chip;
using rec::fail;
using rec::Nv;

struct Rgba8 { int r, g, b, a; };
struct Vertex { double x, y, z, w; double at[8][4]; };     /* D0, D1, fog, T0..T3 */
enum { D0, D1, FOG, T0 };

struct Texel { double c[4]; };

struct Screen {
    bool sixteenths = false;                          /* corners go to the nearest 1/16 of a pixel first, as in tests/console/painter.cpp */
    bool both_sides = false;                          /* a test's: nothing is culled, whatever the registers say */
    std::vector<uint8_t> color = std::vector<uint8_t>(640 * 480 * 8), depth = std::vector<uint8_t>(640 * 480 * 4);
    uint64_t pixels = 0;                       /* that a triangle covers */
    uint64_t written = 0;                      /* of those, the ones whose color or alpha changed hands */
    uint64_t reads = 0;                        /* of a texture, one a unit and pixel */
    uint64_t passes = 0;                       /* draws */
    NvRounding rounding = NvRounding::kFloat;  /* kNearest: each combiner result in 8 bits, for a compare that needs one exact number */

    void attach(Chip& c) {
        c.m.regions.push_back({chip::COLOR_A, color.data(), (uint32_t)color.size()});
        c.m.regions.push_back({chip::DEPTH, depth.data(), (uint32_t)depth.size()});
        c.m.on_draw = [this, &c](const Nv& nv, const rec::DrawCall& d) { draw(c, nv, d); };
        c.m.on_clear = [this, &c](const Nv& nv) { clear(c, nv); };
        c.on_immediate = [this](Chip& k) { quad(k); };
    }
    static uint8_t* memory(Chip& c, uint32_t gpu, uint32_t n) { return const_cast<uint8_t*>(c.m.fetch(gpu, n)); }
    static uint32_t load(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
    static uint32_t opt(const Nv& nv, uint32_t at) { return nv.set[at / 4] ? nv.reg[at / 4] : 0; }

    /* ---- textures ---- */
    static uint32_t swizzle(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
        uint32_t at = 0, to = 0;
        for (uint32_t b = 0; 1u << b < w || 1u << b < h; b++) {
            if (1u << b < w) at |= (x >> b & 1) << to++;
            if (1u << b < h) at |= (y >> b & 1) << to++;
        }
        return at;
    }
    static Texel argb(uint32_t v) { return {{(v >> 16 & 255) / 255.0, (v >> 8 & 255) / 255.0, (v & 255) / 255.0, (v >> 24) / 255.0}}; }
    static Texel c565(uint32_t v) { return {{(v >> 11 & 31) / 31.0, (v >> 5 & 63) / 63.0, (v & 31) / 31.0, 1}}; }
    struct Unit {
        Chip* c;
        uint32_t offset, format, address, control0, control1, filter, rect, palette = 0;
        int kind() const { return format >> 8 & 0xFF; }
        bool linear() const { const int k = kind(); return k == 0x11 || k == 0x12 || k == 0x13 || k == 0x17 || k == 0x1B || k == 0x1D || k == 0x1F || k == 0x20; }
        uint32_t w(int l) const { const uint32_t v = linear() ? rect >> 16 : 1u << (format >> 20 & 15) >> l; return v ? v : 1; }
        uint32_t h(int l) const { const uint32_t v = linear() ? rect & 0xFFFF : 1u << (format >> 24 & 15) >> l; return v ? v : 1; }
        int levels() const { return format >> 16 & 15; }
        uint32_t level_bytes(int l) const {
            const uint32_t blocks = ((w(l) + 3) / 4) * ((h(l) + 3) / 4);
            switch (kind()) {
            case 0x0C: return blocks * 8;
            case 0x0F: return blocks * 16;
            case 0x00: case 0x01: case 0x0B: case 0x19: return w(l) * h(l);
            case 0x06: return w(l) * h(l) * 4;
            }
            return w(l) * h(l) * 2;
        }
        Texel texel(int l, int x, int y) const {
            uint32_t base = offset;
            for (int i = 0; i < l; i++) base += level_bytes(i);
            const int k = kind();
            if (k == 0x0C || k == 0x0F) {
                const uint32_t size = k == 0x0C ? 8 : 16;
                const uint8_t* p = c->m.fetch(base + ((uint32_t)y / 4 * ((w(l) + 3) / 4) + (uint32_t)x / 4) * size, size);
                const int i = (y & 3) * 4 + (x & 3);
                double alpha = 1;
                if (k == 0x0F) {
                    uint64_t bits;
                    memcpy(&bits, p, 8);
                    const int a0 = p[0], a1 = p[1], code = (int)(bits >> (16 + i * 3) & 7);
                    alpha = code < 2 ? (code ? a1 : a0) : a0 > a1 ? ((8 - code) * a0 + (code - 1) * a1) / 7.0 : code < 6 ? ((6 - code) * a0 + (code - 1) * a1) / 5.0 : code == 7 ? 255 : 0;
                    alpha /= 255, p += 8;
                }
                const uint32_t ends = load(p), code = load(p + 4) >> i * 2 & 3, v0 = ends & 0xFFFF, v1 = ends >> 16;
                const Texel a = c565(v0), b = c565(v1);
                const bool four = k == 0x0F || v0 > v1;
                if (!four && code == 3) return {{0, 0, 0, 0}};
                const double t = code < 2 ? code : four ? (code - 1) / 3.0 : 0.5;
                Texel r;
                for (int n = 0; n < 3; n++) r.c[n] = a.c[n] + (b.c[n] - a.c[n]) * t;
                r.c[3] = alpha;
                return r;
            }
            const uint32_t bytes = k == 0x0B || k == 0x01 || k == 0x1B || k == 0x00 || k == 0x13 || k == 0x19 || k == 0x1F ? 1 : k == 0x06 || k == 0x12 ? 4 : 2;
            const uint8_t* p = c->m.fetch(base + (linear() ? (uint32_t)y * (control1 >> 16) + (uint32_t)x * bytes : swizzle((uint32_t)x, (uint32_t)y, w(l), h(l)) * bytes), bytes);
            const uint32_t v = bytes == 1 ? p[0] : bytes == 2 ? p[0] | (uint32_t)p[1] << 8 : load(p);
            switch (k) {
            case 0x00: case 0x13: return {{v / 255.0, v / 255.0, v / 255.0, 1}};
            case 0x19: case 0x1F: return {{1, 1, 1, v / 255.0}};
            case 0x28: case 0x17: return {{(v & 255) / 255.0, (v >> 8) / 255.0, (v & 255) / 255.0, (v >> 8) / 255.0}};
            case 0x01: case 0x1B: return {{v / 255.0, v / 255.0, v / 255.0, v / 255.0}};
            case 0x0B:                                                /* 256 colors, by DMA channel A */
                if (palette & 0x3F) fail("a palette of another size or channel", palette);
                return argb(load(c->m.fetch(palette + v * 4, 4)));
            case 0x02: return {{(v >> 10 & 31) / 31.0, (v >> 5 & 31) / 31.0, (v & 31) / 31.0, (double)(v >> 15)}};
            case 0x04: case 0x1D: return {{(v >> 8 & 15) / 15.0, (v >> 4 & 15) / 15.0, (v & 15) / 15.0, (v >> 12) / 15.0}};
            case 0x05: case 0x11: return c565(v);
            case 0x06: case 0x12: return argb(v);
            case 0x1A: case 0x20: return {{(v & 255) / 255.0, (v & 255) / 255.0, (v & 255) / 255.0, (v >> 8) / 255.0}};
            }
            fail("a texture format the model doesn't know", k);
            return {};
        }
        /* a byte as two's complement, over 128: over 127 the console's BEND FAR would not have been 4 squares off (GB21) */
        static double to_signed(double v) { const int b = (int)(v * 255 + 0.5); return (b < 128 ? b : b - 256) / 128.0; }
        static int wrap(int i, int n, uint32_t mode) {
            if (mode == 1) return ((i % n) + n) % n;
            if (mode == 2) { const int k = ((i % (2 * n)) + 2 * n) % (2 * n); return k < n ? k : 2 * n - 1 - k; }
            if (mode != 3) fail("a wrap mode the model doesn't know", mode);
            return i < 0 ? 0 : i >= n ? n - 1 : i;
        }
        Texel at(int l, double u, double v, bool smooth) const {       /* u, v in texels of level 0 */
            const double x = u * w(l) / w(0), y = v * h(l) / h(0);
            const auto get = [&](int i, int k) {
                Texel t = texel(l, wrap(i, (int)w(l), address & 15), wrap(k, (int)h(l), address >> 8 & 15));
                static const int bit[4] = {29, 30, 31, 28};
                for (int n = 0; n < 4; n++)
                    if (filter >> bit[n] & 1) t.c[n] = to_signed(t.c[n]);
                return t;
            };
            if (!smooth) return get((int)std::floor(x + 1e-6), (int)std::floor(y + 1e-6));
            const double fx = std::floor(x - 0.5), fy = std::floor(y - 0.5), a = x - 0.5 - fx, b = y - 0.5 - fy;
            const Texel p[4] = {get((int)fx, (int)fy), get((int)fx + 1, (int)fy), get((int)fx, (int)fy + 1), get((int)fx + 1, (int)fy + 1)};
            Texel r;
            for (int n = 0; n < 4; n++) r.c[n] = (p[0].c[n] * (1 - a) + p[1].c[n] * a) * (1 - b) + (p[2].c[n] * (1 - a) + p[3].c[n] * a) * b;
            return r;
        }
        Texel sample(const double uv[2], const double dx[2], const double dy[2]) const {
            const double sx = linear() ? 1 : w(0), sy = linear() ? 1 : h(0), u = uv[0] * sx, v = uv[1] * sy;
            const double rho = std::max(std::hypot(dx[0] * sx, dx[1] * sy), std::hypot(dy[0] * sx, dy[1] * sy));
            double lod = std::log2(std::max(rho, 1e-9)) + ((int32_t)(filter << 19) >> 19) / 256.0;
            lod = std::min(std::max(lod, (control0 >> 18 & 0xFFF) / 256.0), (control0 >> 6 & 0xFFF) / 256.0);
            const int min = filter >> 16 & 0xFF, mag = filter >> 24 & 15, top = levels() - 1;
            if (lod <= 0) return at(0, u, v, mag == 2);
            const bool smooth = !(min & 1);
            if (min <= 2) return at(0, u, v, smooth);
            if (min <= 4) return at(std::min((int)(lod + 0.5), top), u, v, smooth);
            const int l = std::min((int)lod, top), m = std::min(l + 1, top);
            const double f = lod - (int)lod;
            const Texel a = at(l, u, v, smooth), b = at(m, u, v, smooth);
            Texel r;
            for (int n = 0; n < 4; n++) r.c[n] = a.c[n] + (b.c[n] - a.c[n]) * f;
            return r;
        }
    };

    /* ---- pixels ---- */
    static bool compare(uint32_t func, double a, double b) {
        switch (func) {
        case 0x200: return false;
        case 0x201: return a < b;
        case 0x202: return a == b;
        case 0x203: return a <= b;
        case 0x204: return a > b;
        case 0x205: return a != b;
        case 0x206: return a >= b;
        }
        return true;
    }
    static double factor(uint32_t f, double s, double d, double sa, double da) {
        switch (f) {
        case 0: return 0;
        case 1: return 1;
        case 0x300: return s;
        case 0x301: return 1 - s;
        case 0x302: return sa;
        case 0x303: return 1 - sa;
        case 0x304: return da;
        case 0x305: return 1 - da;
        case 0x306: return d;
        case 0x307: return 1 - d;
        }
        fail("a blend factor the model doesn't know", f);
        return 0;
    }
    static double constant(const Nv& nv, uint32_t f, double s, double d, double sa, double da) {
        return f == 0x8003 ? (nv.at(0x034C) >> 24) / 255.0 : factor(f, s, d, sa, da);
    }

    /* LINEAR subtracts 1 (Prime-X's nv2a.c, after nxdk_pgraph_tests; xemu does the same). 1 is no fog */
    static double fog_factor(const Nv& nv, double coordinate) {
        if (nv.at(0x029C) != 0x2601) fail("a fog mode the model doesn't know", nv.at(0x029C));
        const auto f = [&](uint32_t at) { float x; const uint32_t v = nv.at(at); memcpy(&x, &v, 4); return (double)x; };
        return f(0x09C0) + f(0x09C4) * coordinate - 1;
    }

    struct Draw {
        Chip& c;
        const Nv& nv;
        Unit unit[4];
        NvWords words;
        uint32_t target, pitch, stages, color;     /* color: NV097_SET_SURFACE_FORMAT's */
        int l, t, r, b;
        uint32_t across, down;                     /* a swizzled surface's sides, 0 for one by rows */
        uint32_t at(int x, int y) const {
            return target + (across ? swizzle((uint32_t)x, (uint32_t)y, across, down) * bytes_of(color) : (uint32_t)y * pitch + (uint32_t)x * bytes_of(color));
        }
    };
    Draw setup(Chip& c, const Nv& nv) {
        Draw d = {c, nv, {}, {}, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        for (uint32_t i = 0; i < 4; i++) {
            const uint32_t o = 0x1B00 + i * 64;
            d.unit[i] = {&c, opt(nv, o), opt(nv, o + 4), opt(nv, o + 8), opt(nv, o + 12), opt(nv, o + 16), opt(nv, o + 20), opt(nv, o + 28), opt(nv, o + 32)};
        }
        d.stages = nv.at(0x1E70);
        const auto rgba = [&](uint32_t at, double* to) {
            const uint32_t v = opt(nv, at);
            const Texel x = argb(v);
            memcpy(to, x.c, sizeof x.c);
        };
        NvWords& w = d.words;
        w.color_icw = &nv.reg[0x0AC0 / 4], w.color_ocw = &nv.reg[0x1E40 / 4], w.alpha_icw = &nv.reg[0x0260 / 4], w.alpha_ocw = &nv.reg[0x0AA0 / 4];
        w.control = nv.at(0x1E60), w.cw0 = nv.at(0x0288), w.cw1 = nv.at(0x028C);
        for (uint32_t i = 0; i < 8; i++) {
            rgba(0x0A60 + (w.control >> 12 & 1 ? i : 0) * 4, w.c[i][0]);
            rgba(0x0A80 + (w.control >> 16 & 1 ? i : 0) * 4, w.c[i][1]);
        }
        rgba(0x1E20, w.fc[0]), rgba(0x1E24, w.fc[1]);
        d.target = c.reg(0x0210), d.pitch = c.reg(0x020C) & 0xFFFF;
        d.color = c.reg(0x0208) & 15;
        /* Type 2 is swizzled, its sides powers of two. That goes for depth too (abaire's nxdk_pgraph_tests, SwizzledColorZeta, on a console) */
        const bool swizzled = (c.reg(0x0208) & 0xF00) == 0x200;
        if (swizzled) d.across = 1u << (c.reg(0x0208) >> 16 & 15), d.down = 1u << (c.reg(0x0208) >> 24 & 15);
        if (swizzled && ((c.reg(0x0200) >> 16) > d.across || (c.reg(0x0204) >> 16) > d.down || nv.at(0x030C) || nv.at(0x032C))) fail("a swizzled surface drawn past its sides, or with depth", c.reg(0x0208));
        const uint32_t deep = swizzled && bytes_of(d.color) == 2 ? 2 : 4;        /* bytes of depth */
        if ((c.reg(0x0208) & 0xFF0) != ((swizzled ? 0x200u : 0x100u) | (deep == 2 ? 0x10u : 0x20u)) || (d.color != 3 && d.color < 8) || d.color > 10) fail("a surface format the model doesn't know", c.reg(0x0208));
        /* what makes the console stop, by Prime-X: a pitch too small for what is drawn */
        if (d.pitch < (c.reg(0x0200) >> 16) * bytes_of(d.color) || c.reg(0x020C) >> 16 < (c.reg(0x0200) >> 16) * deep || d.pitch & 63) fail("a surface pitch that can't be", c.reg(0x020C), c.reg(0x0200));
        d.l = std::max(c.reg(0x0200) & 0xFFFF, nv.at(0x02C0) & 0xFFFF), d.r = std::min((c.reg(0x0200) & 0xFFFF) + (c.reg(0x0200) >> 16), (nv.at(0x02C0) >> 16) + 1);
        d.t = std::max(c.reg(0x0204) & 0xFFFF, nv.at(0x02E0) & 0xFFFF), d.b = std::min((c.reg(0x0204) & 0xFFFF) + (c.reg(0x0204) >> 16), (nv.at(0x02E0) >> 16) + 1);
        return d;
    }
    /* The texel formats a surface can have, from and to A8R8G8B8. How the console rounds to fewer bits isn't measured: to the
     * nearest here, as OpenGL does. An 8-bit surface takes blue, a 16-bit G8B8 one green and blue. */
    static uint32_t bytes_of(uint32_t color) { return color == 8 ? 4 : color == 9 ? 1 : 2; }
    static uint32_t get(uint32_t color, const uint8_t* p) {
        if (color == 8) return load(p);
        if (color == 9) return 0xFF000000u | p[0];
        const uint32_t v = p[0] | (uint32_t)p[1] << 8;
        if (color == 10) return 0xFF000000u | v;
        const Texel t = c565(v);
        return 0xFF000000u | (uint32_t)(t.c[0] * 255 + 0.5) << 16 | (uint32_t)(t.c[1] * 255 + 0.5) << 8 | (uint32_t)(t.c[2] * 255 + 0.5);
    }
    static void put(uint32_t color, uint8_t* p, uint32_t v) {
        if (color == 3) v = ((v >> 16 & 255) * 31 + 127) / 255 << 11 | ((v >> 8 & 255) * 63 + 127) / 255 << 5 | ((v & 255) * 31 + 127) / 255;
        memcpy(p, &v, bytes_of(color));
    }
    /* Where unit u reads its texture, for the coordinates given: its own, moved by another unit's texels, or two dot products.
     * From xemu's psh.c. The matrix's registers are 00, 01, 11, 10 (xemu's pgraph.c, Direct3D's D3DTSS_BUMPENVMAT numbers), and the
     * console draws page 12 as this model does with the wrong order too (GB21). That coordinates of a bent unit aren't divided by q is what D3D8 says of its BUMPENVMAP too */
    static Texel source(const Draw& d, int u, const double at[8][4]) {
        if ((d.stages >> u * 5 & 31) != 1) fail("offsets from a unit that isn't a plain texture", u);
        const double uv[2] = {at[T0 + u][0] / at[T0 + u][3], at[T0 + u][1] / at[T0 + u][3]}, none[2] = {0, 0};
        return d.unit[u].sample(uv, none, none);
    }
    static void place(const Draw& d, int u, const double at[8][4], double uv[2]) {
        const uint32_t stage = d.stages >> u * 5 & 31, other = opt(d.nv, 0x1E78);
        const int from = u < 2 ? 0 : (int)(other >> (u == 2 ? 16 : 20) & 15);
        const double* const own = at[T0 + u];
        if (stage == 1) {
            uv[0] = own[0] / own[3], uv[1] = own[1] / own[3];
        } else if (stage == 6 && u) {
            if (from >= u) fail("a unit bent by a later one", u, from);
            const Texel t = source(d, from, at);
            const uint32_t sign = d.unit[from].filter;
            const double du = sign >> 31 & 1 ? t.c[2] : Unit::to_signed(t.c[2]), dv = sign >> 30 & 1 ? t.c[1] : Unit::to_signed(t.c[1]);
            float m[4];
            for (uint32_t i = 0; i < 4; i++) { const uint32_t v = d.nv.at(0x1B28 + (uint32_t)u * 64 + i * 4); memcpy(&m[i], &v, 4); }
            uv[0] = own[0] + m[0] * du + m[3] * dv, uv[1] = own[1] + m[1] * du + m[2] * dv;
        } else if (stage == 9 && u >= 2) {
            if ((d.stages >> (u - 1) * 5 & 31) != 0x11) fail("the second dot product without the first", u);
            for (int i = 0; i < 2; i++) {
                const int n = u - 1 + i, src = n < 2 ? 0 : (int)(other >> (n == 2 ? 16 : 20) & 15);
                if ((opt(d.nv, 0x1E74) >> (n - 1) * 4 & 7) != 1) fail("a dot product's mapping the model doesn't know", n);
                const Texel t = source(d, src, at);
                uv[i] = 0;
                for (int k = 0; k < 3; k++) uv[i] += at[T0 + n][k] * (t.c[k] * 255 - 128) / 127;
            }
        } else {
            fail("a texture stage the model doesn't know", stage);
        }
    }
    void pixel(const Draw& d, int x, int y, double z, const double at[8][4], const double ax[8][4], const double ay[8][4]) {
        const Nv& nv = d.nv;
        pixels++;
        NvCombiners k;
        k.rounding = rounding;
        memset(k.r, 0, sizeof k.r);
        const auto sat = [](double v) { return v < 0 ? 0 : v > 1 ? 1 : v; };
        const auto fog = argb(opt(nv, 0x02A8));      /* its order is A B G R */
        k.r[3][0] = fog.c[2], k.r[3][1] = fog.c[1], k.r[3][2] = fog.c[0], k.r[3][3] = opt(nv, 0x02A4) ? sat(fog_factor(nv, at[FOG][0])) : 1;
        for (int i = 0; i < 4; i++) k.r[4][i] = sat(at[D0][i]), k.r[5][i] = sat(at[D1][i]);
        k.r[12][3] = 0;
        for (int u = 0; u < 4; u++) {
            const uint32_t stage = d.stages >> u * 5 & 31;
            double* const to = k.r[8 + u];
            to[0] = to[1] = to[2] = 0, to[3] = 1;
            if (!stage) continue;
            if (stage == 0x11 && u && (d.stages >> (u + 1) * 5 & 31) == 9) continue;
            if (!(d.unit[u].control0 >> 30 & 1)) continue;
            double uv[2], dx[2], dy[2];
            place(d, u, at, uv), place(d, u, ax, dx), place(d, u, ay, dy);
            for (int i = 0; i < 2; i++) dx[i] -= uv[i], dy[i] -= uv[i];
            reads++;
            const Texel t = d.unit[u].sample(uv, dx, dy);
            memcpy(to, t.c, sizeof t.c);
        }
        /* alpha of R0 starts as unit 0's */
        double out[4];
        k.run(d.words, out);
        if (nv.at(0x0300) && !compare(nv.at(0x033C), out[3], nv.at(0x0340))) return;
        const bool stencil = opt(nv, 0x032C);
        if (nv.at(0x030C) || nv.at(0x035C) || stencil) {
            if (d.pitch != 2560) fail("depth or stencil while something other than the screen is drawn into", d.pitch);
            uint8_t* const p = memory(d.c, d.c.reg(0x0214) + (uint32_t)y * (d.c.reg(0x020C) >> 16) + (uint32_t)x * 4, 4);
            const uint32_t have = load(p), mine = (uint32_t)std::min(std::max(z + 0.5, 0.0), 16777215.0);
            uint32_t s = have & 255;
            const auto change = [&](uint32_t op) {
                const uint32_t was = s, ref = nv.at(0x0368), mask = nv.at(0x0360);
                switch (op) {
                case 0: s = 0; break;
                case 0x1E00: break;
                case 0x1E01: s = ref; break;
                case 0x1E02: s += s < 255; break;
                case 0x1E03: s -= s > 0; break;
                case 0x150A: s ^= 255; break;
                case 0x8507: s = (s + 1) & 255; break;
                case 0x8508: s = (s - 1) & 255; break;
                }
                s = (s & mask) | (was & ~mask);
                const uint32_t v = (load(p) & ~255u) | s;
                memcpy(p, &v, 4);
            };
            if (stencil) {
                if (!(d.c.reg(0x0290) & 1)) fail("stencil without CONTROL0's switch for writing it");
                /* the console culls these pixels before the test sees them, by RXDK's Direct3D */
                if (nv.at(0x0370) != 0x1E00) fail("a stencil that changes where its own test fails");
                const uint32_t m = nv.at(0x036C);
                if (!compare(nv.at(0x0364), nv.at(0x0368) & m, s & m)) return;
            }
            if (nv.at(0x030C) && !compare(nv.at(0x0354), mine, have >> 8)) {
                if (stencil) change(nv.at(0x0374));
                return;
            }
            if (nv.at(0x030C) && nv.at(0x035C)) {
                const uint32_t v = mine << 8 | (have & 255);
                memcpy(p, &v, 4);
            }
            if (stencil) change(nv.at(0x0378));
        }
        if (d.c.counting) d.c.counted++;
        if (nv.at(0x0358)) written++;
        uint8_t* const p = memory(d.c, d.at(x, y), bytes_of(d.color));
        const uint32_t have = get(d.color, p), mask = nv.at(0x0358);
        const int dst[4] = {(int)(have >> 16 & 255), (int)(have >> 8 & 255), (int)(have & 255), (int)(have >> 24)};
        int res[4];
        for (int i = 0; i < 4; i++) {
            double v = out[i];
            if (nv.at(0x0304)) {
                const double s = out[i] / 255, e = dst[i] / 255.0, sa = out[3] / 255, da = dst[3] / 255.0;
                const double a = s * constant(nv, nv.at(0x0344), s, e, sa, da), b = e * constant(nv, nv.at(0x0348), s, e, sa, da);
                const uint32_t eq = nv.at(0x0350);
                if (eq != 0x8006 && eq != 0x800B) fail("a blend equation the model doesn't know", eq);
                v = (eq == 0x8006 ? a + b : b - a) * 255;
            }
            res[i] = (int)(std::min(std::max(v, 0.0), 255.0) + 0.5);
        }
        uint32_t v = (uint32_t)res[3] << 24 | (uint32_t)res[0] << 16 | (uint32_t)res[1] << 8 | (uint32_t)res[2];
        if (nv.at(0x17BC)) {
            const uint32_t s = v, e = have;
            const uint32_t all[16] = {0, s & e, s & ~e, s, ~s & e, e, s ^ e, s | e, ~(s | e), ~(s ^ e), ~e, s | ~e, ~s, ~s | e, ~(s & e), ~0u};
            v = all[nv.at(0x17C0) & 15];
        }
        const uint32_t keep = (mask >> 24 & 1 ? 0 : 0xFF000000u) | (mask >> 16 & 1 ? 0 : 0xFF0000u) | (mask >> 8 & 1 ? 0 : 0xFF00u) | (mask & 1 ? 0 : 0xFFu);
        put(d.color, p, (v & ~keep) | (have & keep));
    }
    /* What is behind the eye goes, with the plane a little in front of it. The programs divide by w, the chip takes that back */
    void triangle(const Draw& d, const Vertex& a, const Vertex& b, const Vertex& c) {
        const Vertex* const v[3] = {&a, &b, &c};
        const double eye = 1e-3;
        if (a.w >= eye && b.w >= eye && c.w >= eye) return inside(d, a, b, c);
        std::vector<Vertex> out;
        for (int i = 0; i < 3; i++) {
            const Vertex &p = *v[i], &q = *v[(i + 1) % 3];
            if (p.w >= eye) out.push_back(p);
            if ((p.w >= eye) == (q.w >= eye)) continue;
            const double t = (eye - p.w) / (q.w - p.w), w = p.w + (q.w - p.w) * t;
            const auto between = [&](double x, double y) { return (x * p.w + (y * q.w - x * p.w) * t) / w; };
            Vertex m;
            m.x = between(p.x, q.x), m.y = between(p.y, q.y), m.z = between(p.z, q.z), m.w = w;
            for (int n = 0; n < 8; n++) for (int k = 0; k < 4; k++) m.at[n][k] = p.at[n][k] + (q.at[n][k] - p.at[n][k]) * t;
            out.push_back(m);
        }
        for (size_t i = 1; i + 1 < out.size(); i++) inside(d, out[0], out[i], out[i + 1]);
    }
    void inside(const Draw& d, Vertex a, Vertex b, Vertex c) {
        if (sixteenths)
            for (Vertex* v : {&a, &b, &c}) v->x = std::floor(v->x * 16 + 0.5) / 16, v->y = std::floor(v->y * 16 + 0.5) / 16;
        const double area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (area == 0 || std::isnan(area)) return;
        const Nv& nv = d.nv;
        if (nv.at(0x0308) && !both_sides) {
            /* y points down, so a positive area turns clockwise on the screen */
            const bool front = (area > 0) == (nv.at(0x03A0) == 0x900);
            const uint32_t cull = nv.at(0x039C);
            if (cull == 0x408 || cull == (front ? 0x404u : 0x405u)) return;
        }
        const Vertex* v[3] = {&a, &b, &c};
        const double sign = area > 0 ? 1 : -1;
        const int x0 = std::max(d.l, (int)std::floor(std::max(-1e6, std::min({a.x, b.x, c.x})))), x1 = std::min(d.r, (int)std::ceil(std::min(1e6, std::max({a.x, b.x, c.x}))) + 1);
        const int y0 = std::max(d.t, (int)std::floor(std::max(-1e6, std::min({a.y, b.y, c.y})))), y1 = std::min(d.b, (int)std::ceil(std::min(1e6, std::max({a.y, b.y, c.y}))) + 1);
        const auto weights = [&](double px, double py, double e[3]) {
            for (int i = 0; i < 3; i++) {
                const Vertex &p = *v[(i + 1) % 3], &q = *v[(i + 2) % 3];
                e[i] = ((q.x - p.x) * (py - p.y) - (q.y - p.y) * (px - p.x)) * sign;
            }
        };
        const auto values = [&](double px, double py, double to[8][4]) {
            double e[3], w = 0, k[3];
            weights(px, py, e);
            for (int i = 0; i < 3; i++) k[i] = e[i] / (area * sign) / v[i]->w, w += k[i];
            for (int n = 0; n < 7; n++)
                for (int j = 0; j < 4; j++) to[n][j] = (k[0] * v[0]->at[n][j] + k[1] * v[1]->at[n][j] + k[2] * v[2]->at[n][j]) / w;
        };
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                double e[3];
                weights(x + 0.5, y + 0.5, e);
                bool in = true;
                for (int i = 0; i < 3 && in; i++) {
                    const Vertex &p = *v[(i + 1) % 3], &q = *v[(i + 2) % 3];
                    const double ex = (q.x - p.x) * sign, ey = (q.y - p.y) * sign;
                    in = e[i] > 0 || (e[i] == 0 && (ey < 0 || (ey == 0 && ex > 0)));      /* top and left edges are inside */
                }
                if (!in) continue;
                double here[8][4], right[8][4], below[8][4];
                values(x + 0.5, y + 0.5, here), values(x + 1.5, y + 0.5, right), values(x + 0.5, y + 1.5, below);
                const double z = (e[0] * v[0]->z + e[1] * v[1]->z + e[2] * v[2]->z) / (area * sign);
                pixel(d, x, y, z, here, right, below);
            }
    }

    /* ---- vertices ---- */
    static Vertex shade(const Nv& nv, const float in[16][4]) {
        float out[16][4];
        if (const char* bad = vp_run(nv.insn, nv.start, nv.c, in, out)) {
            printf("vertex program: %s\n", bad);
            fail("a vertex program did something wrong");
        }
        Vertex v;
        v.x = out[0][0], v.y = out[0][1], v.z = out[0][2], v.w = out[0][3];
        static const int from[7] = {3, 4, 5, 9, 10, 11, 12};
        for (int n = 0; n < 7; n++)
            for (int k = 0; k < 4; k++) v.at[n][k] = std::isnan(out[from[n]][k]) ? (k == 3) : out[from[n]][k];
        return v;
    }
    static Vertex fetch(Chip& c, const Nv& nv, uint32_t index) {
        float in[16][4];
        for (uint32_t s = 0; s < 16; s++) {
            in[s][0] = in[s][1] = in[s][2] = 0, in[s][3] = 1;
            const uint32_t f = nv.at(0x1760 + s * 4), type = f & 15, n = f >> 4 & 15;
            if (!n) continue;
            const uint32_t bytes = type == 6 ? 4 : n * (type == 2 ? 4 : type == 4 ? 1 : 2);
            const uint8_t* p = c.m.vertex(nv.at(0x1720 + s * 4) + index * (f >> 8), bytes);
            if (type == 6) {
                const uint32_t v = load(p);
                in[s][0] = (float)((int32_t)(v << 21) >> 21) / 1023, in[s][1] = (float)((int32_t)(v << 10) >> 21) / 1023, in[s][2] = (float)((int32_t)v >> 22) / 511;
                continue;
            }
            for (uint32_t i = 0; i < n; i++) {
                int16_t s16;
                if (type == 2) memcpy(&in[s][i], p + i * 4, 4);
                else if (type == 4) in[s][i] = p[i] / 255.0f;
                else if (type == 5) memcpy(&s16, p + i * 2, 2), in[s][i] = s16;
                else fail("a vertex format the model doesn't know", type);
            }
        }
        return shade(nv, in);
    }
    void primitives(const Draw& d, uint32_t prim, const std::vector<Vertex>& v) {
        const size_t n = v.size();
        if (prim == 5) for (size_t i = 0; i + 2 < n; i += 3) triangle(d, v[i], v[i + 1], v[i + 2]);
        else if (prim == 6) for (size_t i = 0; i + 2 < n; i++) i & 1 ? triangle(d, v[i + 1], v[i], v[i + 2]) : triangle(d, v[i], v[i + 1], v[i + 2]);
        else if (prim == 7) for (size_t i = 1; i + 1 < n; i++) triangle(d, v[0], v[i], v[i + 1]);
        else if (prim == 8) for (size_t i = 0; i + 3 < n; i += 4) triangle(d, v[i], v[i + 1], v[i + 2]), triangle(d, v[i], v[i + 2], v[i + 3]);
        else if (prim == 1) for (size_t i = 0; i < n; i++) {      /* a square as large as the register says, in eighths */
            Vertex c[4] = {v[i], v[i], v[i], v[i]};
            const double half = std::max(d.nv.at(0x043C) / 16.0, 0.5);
            for (int k = 0; k < 4; k++) c[k].x += k == 1 || k == 2 ? half : -half, c[k].y += k > 1 ? half : -half;
            triangle(d, c[0], c[1], c[2]), triangle(d, c[0], c[2], c[3]);
        }
        else fail("a primitive the model doesn't know", prim);
    }
    void draw(Chip& c, const Nv& nv, const rec::DrawCall& call) {
        std::vector<Vertex> v;
        std::map<uint32_t, Vertex> seen;
        for (uint32_t i : call.index) {
            auto it = seen.find(i);
            if (it == seen.end()) it = seen.emplace(i, fetch(c, nv, i)).first;
            v.push_back(it->second);
        }
        passes++;
        primitives(setup(c, nv), call.prim, v);
    }
    void quad(Chip& c) {
        std::vector<Vertex> v;
        passes++;
        for (const auto& i : c.immediate) v.push_back(shade(c.m.nv, (const float(*)[4])i.data()));
        primitives(setup(c, c.m.nv), 6, v);
    }
    void clear(Chip& c, const Nv& nv) {
        const uint32_t what = nv.at(0x1D94), h = nv.at(0x1D98), v = nv.at(0x1D9C);
        const uint32_t keep = (what & 0x80 ? 0 : 0xFF000000u) | (what & 0x10 ? 0 : 0xFF0000u) | (what & 0x20 ? 0 : 0xFF00u) | (what & 0x40 ? 0 : 0xFFu);
        const uint32_t zkeep = (what & 1 ? 0 : 0xFFFFFF00u) | (what & 2 ? 0 : 0xFFu);
        for (uint32_t y = v & 0xFFFF; y <= v >> 16; y++)
            for (uint32_t x = h & 0xFFFF; x <= h >> 16; x++) {
                uint8_t* p = memory(c, c.reg(0x0210) + y * (c.reg(0x020C) & 0xFFFF) + x * 4, 4);
                uint32_t to = (load(p) & keep) | (keep == ~0u ? 0 : nv.at(0x1D90) & ~keep);
                memcpy(p, &to, 4);
                p = memory(c, c.reg(0x0214) + y * (c.reg(0x020C) >> 16) + x * 4, 4);
                to = (load(p) & zkeep) | (zkeep == ~0u ? 0 : nv.at(0x1D8C) & ~zkeep);
                memcpy(p, &to, 4);
            }
    }

    Rgba8 look(uint32_t surface, int x, int y) const {
        const uint32_t v = load(&color[surface - chip::COLOR_A + (uint32_t)(y * 640 + x) * 4]);
        return {(int)(v >> 16 & 255), (int)(v >> 8 & 255), (int)(v & 255), (int)(v >> 24)};
    }
    void save(uint32_t surface, const std::string& path) const {
        FILE* f = fopen(path.c_str(), "wb");
        if (!f) fail("can't write the picture");
        fprintf(f, "P6 640 480 255\n");
        for (int y = 0; y < 480; y++)
            for (int x = 0; x < 640; x++) {
                const Rgba8 c = look(surface, x, y);
                fputc(c.r, f), fputc(c.g, f), fputc(c.b, f);
            }
        fclose(f);
    }
};

} /* namespace picture */
#endif

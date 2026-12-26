/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Screen copies on the model of the chip: at random against a slow reference, and the game's own effects. run.py builds and
 * runs this; tests can be named on the command line. */
#include <algorithm>
#include <functional>
#include <random>
#include <set>

#include "../nv2a/chip.h"
#include "../nv2a/picture.h"
#include "bridge.h"
#include "gxb/gpu.h"
#include "sdk/gx/gx_calls.h"

extern "C" void gxb_log_stub(const char* text) { printf("without a driver: %s\n", text); }
extern "C" int gxb_frame_last_steps(void) { return 1; }

using namespace gxb;
using rec::fail;

namespace {

uint32_t seed = 1, count_ = 1;
std::string pictures;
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

struct Machine {
    chip::Chip c{1024 * 1024 / 4, 256 * 1024};
    picture::Screen screen;
    std::vector<uint8_t> pool = std::vector<uint8_t>(POOL, 0xEE);
    alignas(32) uint8_t fifo[gx::kFifoUsed + 64];
    explicit Machine() {
        c.check_twice = false;
        screen.attach(c);
        gx::gx_stats = gx::Stats{};
        nv2a::start(chip::config(c, pool.data(), POOL));
        GXInit(fifo, sizeof fifo);
        gx::gx_set_target(gx::Target{0, TOP, 1, 1, 640, 480, 16777215.0f, 0});
        GXSetViewport(0, 0, W, H, 0, 1), GXSetScissor(0, 0, W, H);
        GXSetPixelFmt(GX_PF_RGBA6_Z24, GX_ZC_LINEAR);
    }
    ~Machine() { gx::gx_set_driver(nullptr); }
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
    void show() {
        GXSetDispCopySrc(0, 0, W, H), GXSetDispCopyDst(W, H);
        GXCopyDisp(fifo, GX_FALSE);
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
};

/* ---- plain drawing, in pixels of the picture ---- */
void setup(bool texture) {
    const f32 ortho[4][4] = {{2.0f / W, 0, 0, -1}, {0, -2.0f / H, 0, 1}, {0, 0, -1, -1}, {0, 0, 0, 1}};
    static const f32 same[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    GXSetProjection(ortho, GX_ORTHOGRAPHIC);
    GXSetViewport(0, 0, W, H, 0, 1), GXSetScissor(0, 0, W, H);
    GXLoadPosMtxImm(same, GX_PNMTX0), GXSetCurrentMtx(GX_PNMTX0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT), GXSetVtxDesc(texture ? GX_VA_TEX0 : GX_VA_CLR0, GX_DIRECT);
    GXSetNumTevStages(1), GXSetNumTexGens(texture), GXSetNumChans(!texture), GXSetNumIndStages(0);
    GXSetTevDirect(GX_TEVSTAGE0);
    GXSetTevOrder(GX_TEVSTAGE0, texture ? (int)GX_TEXCOORD0 : (int)GX_TEXCOORD_NULL, texture ? (int)GX_TEXMAP0 : (int)GX_TEXMAP_NULL,
                  texture ? (int)GX_COLOR_NULL : (int)GX_COLOR0A0);
    GXSetTevOp(GX_TEVSTAGE0, texture ? (int)GX_REPLACE : (int)GX_PASSCLR);
    GXSetTevSwapMode(GX_TEVSTAGE0, GX_TEV_SWAP0, GX_TEV_SWAP0);
    GXSetChanCtrl(GX_COLOR0A0, GX_FALSE, GX_SRC_REG, GX_SRC_VTX, 0, GX_DF_NONE, GX_AF_NONE);
    GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY, GX_FALSE, GX_PTIDENTITY);
    GXSetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_COPY);
    GXSetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0);
    GXSetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    GXSetColorUpdate(GX_TRUE), GXSetAlphaUpdate(GX_TRUE), GXSetDstAlpha(GX_FALSE, 0);
    GXSetCullMode(GX_CULL_NONE);
    GXSetFog(GX_FOG_NONE, 0, 1, 1, 100, GXColor{0, 0, 0, 0});
}
void box(int x, int y, int w, int h, uint32_t rgba) {
    setup(false);
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    for (int i = 0; i < 4; i++) {
        GXPosition3f32((float)(i == 1 || i == 2 ? x + w : x), (float)(i > 1 ? y + h : y), 0);
        GXColor4u8((u8)(rgba >> 24), (u8)(rgba >> 16), (u8)(rgba >> 8), (u8)rgba);
    }
}
void show_copy(const void* name, int tw, int th, int x, int y, int w, int h) {       /* its first w x h texels at x, y */
    GXTexObj o;
    GXInitTexObj(&o, const_cast<void*>(name), (u16)tw, (u16)th, GX_TF_RGBA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GXInitTexObjLOD(&o, GX_NEAR, GX_NEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
    GXLoadTexObj(&o, GX_TEXMAP0);
    setup(true);
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    for (int i = 0; i < 4; i++) {
        const bool r = i == 1 || i == 2, b = i > 1;
        GXPosition3f32((float)(r ? x + w : x), (float)(b ? y + h : y), 0);
        GXTexCoord2f32(r ? (float)w / (float)tw : 0, b ? (float)h / (float)th : 0);
    }
}

/* ---- what a copy should hold ---- */
double to_bits(double v, int n) { return (double)((((int)(v + 0.5)) * n + 127) / 255) * 255 / n; }
bool whole(int format, int w, int h) { return format == GX_TF_RGBA8 && w * h * 4 > POOL / 2; }       /* kept in 16 bits */
Image reference(const Image& screen, int x0, int y0, int w, int h, int format, bool half) {
    const int step = half ? 2 : 1;
    Image out(w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            Color c = {};
            for (int k = 0; k < step * step; k++) {
                const int sx = x0 + x * step + k % step, sy = y0 + y * step + k / step;
                const Color& p = screen(std::min(sx, W - 1), std::min(sy, H - 1));
                for (int i = 0; i < 4; i++) c.v[i] += p.v[i] / (step * step);
            }
            const double bright = (66 * c.v[0] + 129 * c.v[1] + 25 * c.v[2]) / 256 + 16, a = c.v[3];
            const auto all = [&](double v) { c = {{v, v, v, v}}; };
            switch (format) {
            case GX_TF_I8: all(bright); break;
            case GX_TF_IA8: all(bright), c.v[3] = a; break;
            case GX_CTF_A8: all(a); break;
            case GX_CTF_R8: all(c.v[0]); break;
            case GX_CTF_G8: all(c.v[1]); break;
            case GX_CTF_B8: all(c.v[2]); break;
            case GX_TF_RGB565: c = {{to_bits(c.v[0], 31), to_bits(c.v[1], 63), to_bits(c.v[2], 31), 255}}; break;
            default:
                if (whole(format, w, h)) c = {{to_bits(c.v[0], 31), to_bits(c.v[1], 63), to_bits(c.v[2], 31), 255}};
            }
            out(x, y) = c;
        }
    return out;
}
/* A whole screen that is made to be bent has 512 columns, and 512 lines of which the last repeat the edge */
Image to_bend(const Image& screen) {
    Image out(512, 512);
    for (int y = 0; y < 512; y++)
        for (int x = 0; x < 512; x++) {
            const Color c = screen.sample((x + 0.5) / 512, (std::min(y, H - 1) + 0.5) / H);
            out(x, y) = {{to_bits(c.v[0], 31), to_bits(c.v[1], 63), to_bits(c.v[2], 31), 255}};
        }
    return out;
}
double bytes_each(int format, int w, int h) { return format == GX_TF_RGBA8 ? (whole(format, w, h) ? 2 : 4) : format == GX_TF_RGB565 || format == GX_TF_IA8 ? 2 : 1; }

/* The texture the driver would bind */
Image contents(Machine& m, const GxbTexture& r) {
    GXFlush(), m.c.finish();
    picture::Screen::Unit u = {&m.c, r.rt_gpu_address, r.nv_format, 0x0303, 0, r.nv_control1, 0, r.nv_image_rect};
    const bool linear = r.flags & GXB_TEX_LINEAR;
    Image out(linear ? r.width : 1 << (r.nv_format >> 20 & 15), linear ? r.height : 1 << (r.nv_format >> 24 & 15));
    for (int y = 0; y < out.h; y++)
        for (int x = 0; x < out.w; x++) {
            const picture::Texel t = u.texel(0, x, y);
            for (int i = 0; i < 4; i++) out(x, y).v[i] = t.c[i] * 255;
        }
    return out;
}
const GxbTexture* find(const void* image) {
    gx::TexQuery q = {};
    q.image = image;
    return nv2a::copy_find(q);
}

void same(const Image& got, const Image& want, double allowed, const char* what, bool alpha = true, int may_differ = 0) {
    if (got.w != want.w || got.h != want.h) fail(what, got.w, want.w);
    int wrong = 0;
    double worst = 0;
    int at = 0;
    for (size_t i = 0; i < got.at.size(); i++) {
        double off = 0;
        for (int k = 0; k < (alpha ? 4 : 3); k++) off = std::max(off, std::fabs(got.at[i].v[k] - want.at[i].v[k]));
        if (off > allowed && !wrong++) at = (int)i;
        worst = std::max(worst, off);
    }
    if (wrong <= may_differ) return;
    const Color &g = got.at[(size_t)at], &w = want.at[(size_t)at];
    printf("  %s: %d pixels wrong, by up to %g, the first at %d %d: %g %g %g %g, wanted %g %g %g %g\n", what, wrong, worst, at % got.w, at / got.w, g.v[0], g.v[1],
           g.v[2], g.v[3], w.v[0], w.v[1], w.v[2], w.v[3]);
    fail("a picture is wrong");
}

/* Copies, what is drawn with them, and what covers them, in any order. Checked twice: once after every step against the
 * reference, and once with everything still on its way to a slow GPU, which must give the same pictures. */
Image random_run(uint32_t s, bool checked, double speed, unsigned* copies, unsigned* lost) {
    enum { NAMES = 40, FRAMES = 14 };
    static char names[NAMES][32];
    static const int formats[] = {GX_TF_RGB565, GX_TF_RGB565, GX_TF_RGB565, GX_TF_RGBA8, GX_TF_I8, GX_TF_IA8, GX_CTF_A8, GX_CTF_R8, GX_CTF_G8, GX_CTF_B8};
    struct Known { int w = 0, h = 0; uint32_t frame = 0; bool read = false; double bytes = 0; Image image; } known[NAMES];
    Machine m;
    m.c.speed = speed;
    std::mt19937 rng(s);
    const auto r = [&](int n) { return (int)(rng() % (unsigned)n); };
    for (uint32_t frame = 1; frame <= FRAMES; frame++) {
        box(0, 0, W, H, rng());
        for (int op = 0; op < 26; op++) {
            const int kind = r(10);
            if (kind < 4) {
                const int w = 8 + r(300), h = 8 + r(200);
                box(r(W - w), r(H - h), w, h, rng());
            } else if (kind < 7) {
                const int n = r(NAMES), format = formats[r(10)];
                const bool half = r(3) == 0, all = r(24) == 0;
                int w = all ? W : 8 + r(150), h = all ? H : 8 + r(110);
                if (half) w /= 2, h /= 2;
                const int step = half ? 2 : 1, x = all ? 0 : r(W - w * step), y = all ? 0 : r(H - h * step);
                Image before;
                if (checked) before = m.look();
                GXSetTexCopySrc((u16)x, (u16)y, (u16)(w * step), (u16)(h * step));
                GXSetTexCopyDst((u16)w, (u16)h, format, half);
                GXCopyTex(names[n], GX_FALSE);
                ++*copies;
                Known& k = known[n];
                k.w = w, k.h = h, k.frame = frame, k.read = false;
                k.bytes = ((int)(w * bytes_each(format, w, h)) + 63 & ~63) * h;
                /* what this picture has yet to read must fit, unless it is more than the pool can be asked for */
                double waiting = 0;
                for (const Known& o : known) waiting += o.frame == frame && !o.read ? o.bytes : 0;
                const GxbTexture* const t = find(names[n]);      /* the driver counts this as reading it, and so do we */
                k.read = true;
                if (!t && waiting < POOL / 2) fail("a copy was dropped though there was room", (long)waiting, (long)k.bytes);
                if (!t) { k.w = 0, ++*lost; continue; }
                if (t->rt_gpu_address < chip::COPIES || t->rt_gpu_address + t->pixel_size > chip::COPIES + POOL || t->rt_gpu_address & 63) fail("a copy outside the pool");
                if (!checked) continue;
                m.c.finish();
                k.image = contents(m, *t);
                same(k.image, reference(before, x, y, w, h, format, half), format == GX_TF_RGB565 || whole(format, w, h) ? 8.4 : 1.7, "a copy");
            } else if (kind < 9) {
                const int n = r(NAMES), px = r(W), py = r(H);
                Known& k = known[n];
                if (!k.w || !find(names[n])) continue;           /* evicted */
                k.read = true;
                const int w = std::min(k.w, 200), h = std::min(k.h, 150), x = px % (W - w), y = py % (H - h);
                Image before;
                if (checked) before = m.look();
                show_copy(names[n], k.w, k.h, x, y, w, h);
                if (!checked) continue;
                for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) before(x + i, y + j) = k.image(i, j);
                same(m.look(), before, 0.6, "a copy drawn");
            } else {
                const int n = r(NAMES);
                if (r(2)) gxb_copy_done(names[n]), known[n].w = 0;
            }
        }
        if (frame == FRAMES) break;
        m.show();
    }
    if (nv2a::most.copies_bytes > POOL) fail("the pool holds more than it has", (long)nv2a::most.copies_bytes);
    if (gx::gx_note_count("tex_unknown")) fail("a texture was missing");
    return m.look();
}
void random_copies() {
    unsigned copies = 0, lost = 0;
    for (uint32_t i = 0; i < 4 * count_; i++) {
        const uint32_t s = seed * 1000 + i;
        const Image a = random_run(s, true, 2000, &copies, &lost);
        same(random_run(s, false, i & 1 ? 0.3 : 5, &copies, &lost), a, 0, "on a slow GPU");
    }
    printf("  %u copies, %u of them more than the pool could hold at once\n", copies, lost);
    CHECK(copies > 400);
}

/* Who goes when the pool is full */
void eviction() {
    Machine m;
    static char names[16][32];
    const auto copy = [&](int n, int w, int h, int format) {
        GXSetTexCopySrc(0, 0, (u16)w, (u16)h), GXSetTexCopyDst((u16)w, (u16)h, format, GX_FALSE);
        GXCopyTex(names[n], GX_FALSE);
    };
    const auto here = [&](int n) {                               /* without touching it: gx asks, nv2a::copy_find counts as a use */
        for (const auto& e : {n}) if (!find(names[e])) return false;
        return true;
    };
    box(0, 0, W, H, 0x8040C0FF);
    copy(0, W, H, GX_TF_RGB565), copy(1, W, H, GX_TF_RGB565), copy(2, W, H, GX_TF_RGB565);     /* 583,680 each: 3 of 1,781,760 */
    copy(3, 160, 114, GX_TF_I8);
    CHECK(nv2a::most.copies_bytes == 3 * 583680 + 192 * 114);
    copy(4, W, H, GX_TF_RGB565);                                 /* nobody has read the others yet: this one is dropped */
    CHECK(m.logged("out of memory") == 1 && !here(4) && here(0) && here(1) && here(2) && here(3));
    /* all are read now, 0 first: it goes, though this picture has used it, and that is counted */
    copy(4, W, H, GX_TF_RGB565);
    CHECK(nv2a::most.copies_early == 1 && !here(0) && here(4));
    /* the next picture uses 2 and 3; 1 is the oldest, then 4 */
    m.show();
    CHECK(here(2) && here(3));
    copy(5, W, H, GX_TF_RGB565);
    CHECK(nv2a::most.copies_early == 1 && !here(1) && here(4) && here(5));
    /* one that was given back makes room at once */
    gxb_copy_done(names[4]);
    copy(6, W, H, GX_TF_RGB565);
    CHECK(nv2a::most.copies_early == 1 && here(2) && here(3) && here(5) && here(6) && !here(4));
    /* a texture that stays bound without being loaded again is asked for in each picture, so it isn't taken for unused */
    show_copy(names[3], 160, 114, 0, 0, 160, 114);
    for (int i = 0; i < 5; i++) {
        m.show();
        GXBegin(GX_QUADS, GX_VTXFMT0, 4);
        for (int k = 0; k < 4; k++) GXPosition3f32((float)(k == 1 || k == 2 ? 9 : 1), (float)(k > 1 ? 9 : 1), 0), GXTexCoord2f32(0, 0);
        copy(7 + i, W, H, GX_TF_RGB565);
    }
    CHECK(here(3) && gx::gx_note_count("tex_unknown") == 0);
    /* and one that is gone is reported when it is drawn with, not drawn with whatever lies there now */
    const uint64_t before = gx::gx_note_count("tex_unknown");
    gxb_copy_done(names[3]);
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    for (int k = 0; k < 4; k++) GXPosition3f32((float)(k == 1 || k == 2 ? 9 : 1), (float)(k > 1 ? 9 : 1), 0), GXTexCoord2f32(0, 0);
    m.look();
    CHECK(gx::gx_note_count("tex_unknown") == before + 1);
    /* old bytes at the copy's address that look like a converted texture must not win over the copy */
    alignas(8) static GxbTexture old;
    old.magic = GXB_TEX_MAGIC, old.version = GXB_TEX_VERSION, old.rt_gpu_address = 0x100;
    box(0, 0, 32, 32, 0x20FF60FF);
    GXSetTexCopySrc(0, 0, 32, 32), GXSetTexCopyDst(32, 32, GX_TF_RGBA8, GX_FALSE), GXCopyTex(&old, GX_FALSE);
    show_copy(&old, 32, 32, 100, 100, 32, 32);
    const Image now = m.look();
    CHECK(now(110, 110).v[0] == 0x20 && now(110, 110).v[1] == 0xFF && now(110, 110).v[2] == 0x60);
}

/* ---- the game's effects ---- */
struct Game : Machine {
    std::mt19937 rng{seed};
    Game() {
        const unsigned bytes = g_scene();
        printf("  the game's objects for copies take %u bytes of its heaps\n", bytes);
        CHECK(bytes < 40000);                                    /* 4.6 MB when each has its texels */
    }
    /* something to look at: soft and hard edges, bright spots, alpha */
    void scene(int step = 0) {
        box(0, 0, W, H, 0x30405000);
        for (int i = 0; i < 40; i++) box((i * 97 + step * 3) % 600, (i * 53) % 420, 20 + i * 7 % 90, 14 + i * 5 % 70, (uint32_t)(i * 0x9E3779B1u) | 0x00000000u | (i % 4 ? 0 : 200));
        for (int i = 0; i < 6; i++) box(60 + i * 90, 80 + i * 50, 24, 18, 0xFFF8E8FF);
    }
};

/* The pause: one picture is kept and drawn in place of the scene for as long as it lasts */
void pause() {
    Game g;
    g.scene();
    const Image seen = g.look();
    g_capture("Indirect");
    g_pause(1);
    g_pause_capture();                                           /* after the picture, before it is shown */
    g.show();
    const auto draw = g.c.m.on_draw;
    const auto quad = g.c.on_immediate;
    const uint32_t place = find(g_image("screen"))->rt_gpu_address;
    for (int i = 0; i < 300; i++) {
        /* a whole screen takes the model long, so only every 50th picture and the copies just before it are really drawn. The
         * driver doesn't know: its commands are read and checked all the same, and the place is looked at each time */
        const bool real = i % 50 > 47;
        g.c.finish();
        g.c.m.on_draw = real ? draw : [](const rec::Nv&, const rec::DrawCall&) {};
        g.c.on_immediate = real ? quad : [](chip::Chip&) {};
        const GxbTexture* const held = find(g_image("screen"));
        if (!held || held->rt_gpu_address != place) fail("the held picture lost its place", i);
        box(0, 0, W, H, 0xFF00FFFF);
        g_capture("Indirect");                                   /* has no say while the pause holds the picture */
        g_pause_draw();
        /* things in front of it that copy too: the pause menu's own effects must not cost it its place */
        if (i % 50 == 49) {
            const Image now = g.look();
            same(now, reference(seen, 0, 0, W, H, GX_TF_RGB565, false), 1.1, "the held picture", false);
            g.save("pause");
        }
        for (int k = 0; k < 3; k++) {
            static char other[8][32];
            GXSetTexCopySrc(0, 0, W, H), GXSetTexCopyDst(W, H, k & 1 ? GX_CTF_A8 : GX_TF_RGB565, GX_FALSE);
            GXCopyTex(other[(i * 3 + k) % 8], GX_FALSE);
            find(other[(i * 3 + k) % 8]);
        }
        g_pause_capture();
        g.show();
    }
    g.c.finish();
    g.c.m.on_draw = draw, g.c.on_immediate = quad;
    /* and it ends */
    g_pause(0);
    g.scene(9);
    const Image after = g.look();
    g_capture("Indirect");
    /* where a mean lies between two of the 32 or 64 steps, either is right */
    same(contents(g, *find(g_image("screen"))), to_bend(after), 8.4, "the first copy afterwards", false);
    CHECK(gx::gx_note_count("tex_unknown") == 0 && !g.logged("out of memory"));
}

/* The blur of CenterScreenBlur and of Mario's effects: the picture enlarged a little over itself, and the one before that, small */
void blur() {
    Game g;
    Image old;
    for (int frame = 0; frame < 5; frame++) {
        g.scene(frame);
        const Image before = g.look(), soft = to_bend(before);
        Image tex(512, H);
        std::copy_n(soft.at.begin(), tex.at.size(), tex.at.begin());
        g_capture("Indirect");
        const float a = 12, b = 30;
        const int now = 120, was = frame ? 90 : 0;
        if (!frame) gxb_copy_again(g_image("screen"), const_cast<void*>(g_image("blur")), 128, 64, GX_TF_RGB565);     /* or the first would find nothing */
        g_blur(a, b, (uint8_t)now, (uint8_t)was);
        Image want = before;
        if (frame) {
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    const auto over = [&](const Image& t, double by, int alpha) {
                        const double lx = (x + 0.5) * 608 / 640, ly = y + 0.5;
                        const Color c = t.sample((lx + by) / (608 + 2 * by), (ly + by) / (456 + 2 * by));
                        for (int i = 0; i < 3; i++) want(x, y).v[i] += (c.v[i] - want(x, y).v[i]) * alpha / 255;
                    };
                    over(tex, a, now), over(old, b, was);
                }
            same(g.look(), want, 6, "the blurred picture", false);
            g.save("blur");
        }
        old = Image(128, 64);
        for (int y = 0; y < 64; y++) for (int x = 0; x < 128; x++) old(x, y) = tex.sample((x + 0.5) / 128, (y + 0.5) / 64);
        same(contents(g, *find(g_image("blur"))), old, 9.5, "the small copy for the next picture", false);
        g.show();
    }
    CHECK(gx::gx_note_count("tex_unknown") == 0);
}

/* BloomEffectSimple: five copies, three of which are given back within the picture */
void bloom() {
    Game g;
    g.scene();
    const Image before = g.look();
    const float intensity = 0.3f;
    g_bloom(intensity);
    /* the same with plain loops */
    const Image quarter = reference(before, 0, 0, 160, 114, GX_TF_RGB565, false), half = reference(before, 0, 0, 320, 228, GX_TF_RGB565, true);
    Image corner = before;
    for (int y = 0; y < 114; y++) for (int x = 0; x < 160; x++) corner(x, y) = half.sample((x + 0.5) / 160, (y + 0.5) / 114);
    const Image mask = reference(corner, 0, 0, 160, 114, GX_TF_I8, false);
    for (int y = 0; y < 114; y++) for (int x = 0; x < 160; x++) if (std::floor(mask(x, y).v[0] + 0.5) <= 205) corner(x, y) = {};
    const Image small = reference(corner, 0, 0, 80, 57, GX_TF_RGB565, true);
    Image sum(80, 57);
    for (int y = 0; y < 57; y++)
        for (int x = 0; x < 80; x++)
            for (int i = 0; i < 8; i++) {
                const Color c = small.sample((x + 0.5) / 80 + 0.009 * cos(i * M_PI / 4), (y + 0.5) / 57 + 0.009 * sin(i * M_PI / 4));
                for (int k = 0; k < 3; k++) sum(x, y).v[k] = std::min(255.0, sum(x, y).v[k] + c.v[k] * 31 / 255);
            }
    Image want = before;
    for (int y = 0; y < 114; y++) for (int x = 0; x < 160; x++) want(x, y) = quarter(x, y);
    double most = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const Color c = sum.sample((x + 0.5) / W, (y + 0.5) / H);
            for (int k = 0; k < 3; k++) most = std::max(most, c.v[k]), want(x, y).v[k] = std::min(255.0, want(x, y).v[k] + c.v[k] * std::floor(255 * intensity) / 255);
        }
    CHECK(most > 100);                                           /* so that there is something to compare */
    same(g.look(), want, 7, "the bloom", false);
    g.save("bloom");
    CHECK(gx::gx_note_count("tex_unknown") == 0);
}

/* fillSilhouetteColor: half as bright where the shadows are. They are in the stencil (tests/fx has all about them), so no copy of the
 * screen is made to find them */
void silhouette() {
    Game g;
    g.scene();
    Image want = g.look();
    setup(false);
    GXSetColorUpdate(GX_FALSE), GXSetAlphaUpdate(GX_TRUE);
    gxb_stencil(GXB_STENCIL_MARK);
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    for (int i = 0; i < 4; i++) GXPosition3f32(i == 1 || i == 2 ? 400 : 100, i > 1 ? 260 : 60, 0), GXColor4u8(255, 255, 255, 255);
    gxb_stencil(GXB_STENCIL_OFF);
    GXSetColorUpdate(GX_TRUE);
    const uint32_t copies = nv2a::most.copies_bytes;
    g_silhouette();
    for (int y = 60; y < 260; y++)
        for (int x = 100; x < 400; x++)
            for (int i = 0; i < 3; i++) want(x, y).v[i] *= 1 - 128 / 255.0;
    same(g.look(), want, 1.1, "the silhouettes", false);
    g.save("silhouette");
    CHECK(!find(g_image("alpha")) && nv2a::most.copies_bytes == copies);
}

/* Everything the game could show in one picture, for a while: what the pool holds, and that nothing has to go early */
void budget() {
    Game g;
    uint32_t pixels = 0;
    for (int frame = 0; frame < 6; frame++) {
        g.scene(frame);
        g_silhouette();
        g_big_bloom_before();
        box(200, 200, 60, 60, 0xFFFFFFFF);
        g_big_bloom_after();
        g_capture("Indirect");
        g_blur(4, 4, 30, 15);
        g_bloom(0.3f);
        g_screen_blur();
        setup(false);
        g.show();
        g.c.finish();
        pixels = std::max(pixels, nv2a::last.copy_pixels);
        if (gx::gx_stats.dropped) fail("draws were dropped");
    }
    printf("  all effects at once: %u bytes of %u held, %u copies and %u pixels a picture, %u went early\n", (unsigned)nv2a::most.copies_bytes, (unsigned)POOL,
           (unsigned)nv2a::last.copies, (unsigned)pixels, (unsigned)nv2a::most.copies_early);
    CHECK(!g.logged("out of memory") && nv2a::most.copies_early == 0);
    /* and the camera under water, whose copy is a third whole screen */
    for (int frame = 0; frame < 3; frame++) {
        g.scene(frame);
        g_silhouette();
        g_capture("Indirect");
        g_water();
        g.show();
    }
    CHECK(!g.logged("out of memory") && nv2a::most.copies_early == 0 && nv2a::most.copies_bytes <= POOL);
    printf("  with the water filter: at most %u bytes\n", (unsigned)nv2a::most.copies_bytes);
}

const struct { const char* name; void (*f)(); } kTests[] = {
    {"random", random_copies}, {"eviction", eviction}, {"pause", pause}, {"blur", blur}, {"bloom", bloom}, {"silhouette", silhouette}, {"budget", budget}};

} /* namespace */

int main(int argc, char** argv) {
    std::vector<std::string> only;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--seed" && i + 1 < argc) seed = (uint32_t)atoi(argv[++i]);
        else if (a == "--count" && i + 1 < argc) count_ = (uint32_t)atoi(argv[++i]);
        else if (a == "--pictures" && i + 1 < argc) pictures = argv[++i];
        else if (a == "--list") {
            for (const auto& t : kTests) printf("%s\n", t.name);
            return 0;
        } else {
            only.push_back(a);
        }
    }
    for (const std::string& o : only)
        if (std::none_of(std::begin(kTests), std::end(kTests), [&](const auto& t) { return o == t.name; })) return printf("no test %s\n", o.c_str()), 1;
    nv2a::bend_copy = nv2a::BEND_565;                            /* what is wanted once a console has shown it: nv2a.h */
    for (const auto& t : kTests) {
        if (!only.empty() && std::find(only.begin(), only.end(), t.name) == only.end()) continue;
        printf("%s\n", t.name);
        fflush(stdout);
        t.f();
    }
    return 0;
}

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Bloom, screen blur and depth of field against what the game's own GX calls would draw, worked out with loops. */
#include "scene.h"

#include <algorithm>

using namespace fx;

namespace {

/* Depth runs from near to far over the ground, in steps over the boxes; a bright sky; small lights */
void scene(int step = 0, bool wide = false) {
    camera(wide);
    GXSetAlphaUpdate(GX_TRUE), GXSetDstAlpha(GX_FALSE, 0);
    plain_quad({-400000, 200000, -400000}, {400000, 200000, -400000}, {400000, -200000, -400000}, {-400000, -200000, -400000}, 0x5070B000);
    GXBegin(GX_QUADS, GX_VTXFMT0, 40 * 4);
    double z = 120;
    for (int i = 0; i < 40; i++) {
        const double next = z * 1.18;
        const uint32_t c = i & 1 ? 0x4A7A3000 : 0x2F552000;
        vertex({-z, -90, -z}, c), vertex({z, -90, -z}, c ^ 0x10204000), vertex({next, -90, -next}, c ^ 0x10204000), vertex({-next, -90, -next}, c);
        z = next;
    }
    static const double far[] = {260, 900, 1500, 1590, 1640, 1720, 2600, 3500, 3720, 4300, 5200, 6200, 6800, 9000, 9900, 10300, 14000, 40000};
    for (int i = 0; i < 18; i++) {
        const double d = far[i], size = d * 0.07, x = (((i * 7 + step) % 18) / 17.0 - 0.5) * d * 0.9, y = ((i * 5 % 18) / 17.0 - 0.45) * d * 0.7;
        const uint32_t c = (uint32_t)(i * 0x9E3779B1u) & 0x7F7F7F00;
        plain_quad({x - size, y + size, -d}, {x + size, y + size, -d}, {x + size, y - size, -d}, {x - size, y - size, -d}, c + 0x20202000);
        const double k = size * 0.3;
        plain_quad({x - k, y + k, -d + 1}, {x + k, y + k, -d + 1}, {x + k, y - k, -d + 1}, {x - k, y - k, -d + 1}, i & 1 ? 0xFFF4D000 : 0xF8FFFF00);
    }
}

/* ---- GX's steps ---- */
double round_to(double v, int n) { return std::floor(v / 255 * n + 0.5) * 255 / n; }
Image rgb565(Image m) {
    for (Color& c : m.at) c.v[0] = round_to(c.v[0], 31), c.v[1] = round_to(c.v[1], 63), c.v[2] = round_to(c.v[2], 31);
    return m;
}
Image to_size(const Image& from, int w, int h) {
    Image out(w, h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) out(x, y) = from.sample((x + 0.5) / w, (y + 0.5) / h);
    return rgb565(out);
}
Image over_threshold(const Image& m, int threshold, int filter = 0) {
    Image out = m;
    for (Color& c : out.at) {
        const double v = filter ? c.v[filter - 1] : std::floor((66 * c.v[0] + 129 * c.v[1] + 25 * c.v[2]) / 256 + 16.5);
        if (v <= threshold) c = {};
    }
    return out;
}
void add_ring(Image& to, const Image& from, int n, double s, double t, double turn, int weight) {
    for (int y = 0; y < to.h; y++)
        for (int x = 0; x < to.w; x++)
            for (int i = 0; i < n; i++) {
                const double a = turn + i * 2 * M_PI / n;
                const Color c = from.sample((x + 0.5) / to.w + s * std::cos(a), (y + 0.5) / to.h + t * std::sin(a));
                for (int k = 0; k < 3; k++) to(x, y).v[k] = std::min(255.0, to(x, y).v[k] + c.v[k] * weight / 255);
            }
}
Image added(const Image& base, const Image& glow, int strength) {
    Image out = base;
    for (int y = 0; y < base.h; y++)
        for (int x = 0; x < base.w; x++) {
            const Color c = glow.sample((x + 0.5) / base.w, (y + 0.5) / base.h);
            for (int k = 0; k < 3; k++) out(x, y).v[k] = std::min(255.0, out(x, y).v[k] + c.v[k] * strength / 255);
        }
    return out;
}
double brightest(const Image& a, const Image& b) {              /* so that there is something to compare */
    double most = 0;
    for (size_t i = 0; i < a.at.size(); i++) for (int k = 0; k < 3; k++) most = std::max(most, std::fabs(a.at[i].v[k] - b.at[i].v[k]));
    return most;
}
void under_budget(const char* what, const Cost& c, double ms) {
    c.print(what);
    if (c.ms >= ms) fail("an effect costs more than its share");
}

/* ---- */
void simple() {
    for (int run = 0; run < 3; run++) {
        const bool wide = run == 1;
        const int filter = run == 2 ? 2 : 0, threshold = run == 2 ? 180 : 205;
        Machine m(wide);
        m.show(), scene(0, wide);
        const Image before = m.look();
        g_simple_set(filter, (uint8_t)threshold, 0.6f), g_effect('s', 15);
        const Cost from = m.so_far();
        g_simple();
        under_budget("BloomEffectSimple", m.so_far() - from, 4);
        const Image half = to_size(before, 320, 228), small = to_size(over_threshold(to_size(half, 160, 114), threshold, filter), 80, 57);
        Image ring(80, 57);
        add_ring(ring, small, 8, 0.009, wide ? 0.009 * 1.333 : 0.009, 0, 31);
        const Image want = added(before, rgb565(ring), (int)(255 * 0.6f));
        CHECK(brightest(want, before) > 60);
        m.save(wide ? "simple_wide" : filter ? "simple_green" : "simple");
        same(m.look(), want, 9, 1.2, wide ? "at 16:9" : filter ? "by green" : "at 4:3", 300);
        CHECK(gx::gx_note_count("tex_unknown") == 0 && !nv2a::most.copies_early);
    }
}

void bloom() {
    for (int wide = 0; wide < 2; wide++) {
        Machine m(wide);
        m.show(), scene(0, wide);
        const Image before = m.look();
        g_bloom_set(128, 255, 1 / 6.0f, 1 / 12.0f), g_effect('b', 15);
        const Cost from = m.so_far();
        g_bloom_before();
        /* the bright models: some lights, one behind a box */
        camera(wide);
        GXSetZMode(GX_TRUE, GX_LEQUAL, GX_FALSE);
        for (int i = 0; i < 5; i++) {
            const double d = 1200 + i * 900, x = (i - 2) * d * 0.17, y = d * 0.1 * (i & 1), k = d * 0.03;
            plain_quad({x - k, y + k, -d}, {x + k, y + k, -d}, {x + k, y - k, -d}, {x - k, y - k, -d}, i & 1 ? 0xFFE0A000 : 0xA0D0FF00);
        }
        const Image lights = m.look();
        g_bloom_after();
        under_budget("BloomEffect", m.so_far() - from, 4);
        const Image bright = over_threshold(to_size(to_size(lights, 320, 228), 160, 114), 128);
        const double s = wide ? 9 / 16.0 : 3 / 4.0;
        Image small(160, 114), large(80, 57), both(160, 114);
        add_ring(small, bright, 6, -0.01 * s, -0.01, 0, 42), add_ring(small, bright, 6, -0.02 * s, -0.02, 0.52, 42);
        small = rgb565(small);
        const Image low = to_size(small, 80, 57);
        for (double r : {0.04, 0.07, 0.09}) add_ring(large, low, 12, -r * s, -r, 0, 21);
        both = added(added(both, small, 255), rgb565(large), 255);
        const Image kept = rgb565(before), want = added(kept, rgb565(both), 255);
        CHECK(brightest(want, kept) > 100);
        m.save(wide ? "bloom_wide" : "bloom");
        same(m.look(), want, 12, 3.0, wide ? "at 16:9" : "at 4:3", 1500);
        CHECK(gx::gx_note_count("tex_unknown") == 0 && !nv2a::most.copies_early);
    }
}

/* What the indirect texture looks up for a depth: see post.cpp, but from the texels */
double ramp(int z8, int sharp, int soft) {
    double line[128];
    for (int i = 0; i < 128; i++) {
        const double x = i + 0.5, a = sharp / 2.0, b = soft / 2.0;
        line[i] = std::clamp((x - a) / (b - a), 0.0, 1.0);
    }
    const double s = std::max(z8 - 128, 0) - 0.5;
    const int i = (int)std::floor(s);
    return (line[std::clamp(i, 0, 127)] + line[std::clamp(i + 1, 0, 127)]) / 2;
}
void depth_of_field() {
    const struct { int sharp, soft; float strength; bool wide; const char* name; double most, mean; } runs[] = {
        {-1, -1, 1, false, "dof", 13, 1.0}, {-1, -1, 0.5f, true, "dof_wide", 9, 0.8}, {252, 236, 1, false, "dof_near", 14, 1.6}, {130, 250, 1, false, "dof_long", 14, 1.6}};
    for (const auto& r : runs) {
        Machine m(r.wide);
        m.show(), scene(0, r.wide);
        const Image before = m.look();
        const std::vector<uint32_t> z = m.zs();
        g_dof_set(r.strength, r.sharp, r.soft), g_effect('d', 15);
        const Cost from = m.so_far();
        g_dof();
        under_budget("DepthOfFieldBlur", m.so_far() - from, 4);
        const Image small = to_size(to_size(before, 320, 228), 160, 114);
        Image blurred(160, 114);
        const double radius = r.strength * 0.005;
        add_ring(blurred, small, 4, radius, r.wide ? radius * 1.333 : radius, 0, 63);
        blurred = rgb565(blurred);
        Image want = before;
        double most = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const double a = ramp((int)(z[(size_t)(y * W + x)] >> 24), r.sharp < 0 ? 242 : r.sharp, r.soft < 0 ? 248 : r.soft) * std::floor(r.strength * 255) / 255;
                const Color c = blurred.sample((x + 0.5) / W, (y + 0.5) / H);
                for (int k = 0; k < 3; k++) want(x, y).v[k] += (c.v[k] - want(x, y).v[k]) * a, most = std::max(most, a);
            }
        CHECK(most > 0.4 && brightest(want, before) > 40);
        m.save(r.name);
        same(m.look(), want, r.most, r.mean, r.name, 3000);
        CHECK(gx::gx_note_count("tex_unknown") == 0 && !nv2a::most.copies_early);
        CHECK(!m.logged("depth reads as near"));
    }
}

/* Pictures in a row, each after one or two steps of the game */
void trail() {
    for (int steps = 1; steps <= 2; steps++) {
        Machine m;
        g_steps = steps;
        g_effect('m', 0);
        Image kept;
        std::vector<uint32_t> far;
        for (int picture = 0; picture < 4; picture++) {
            if (!picture) g_effect('m', 1), g_effect('m', 15);
            m.show(), scene(picture * 2);
            const Image before = m.look();
            const std::vector<uint32_t> z = m.zs();
            if (picture) for (int i = 0; i < steps; i++) g_step();
            const Cost from = m.so_far();
            g_trail();
            if (picture) under_budget("ScreenBlurEffect", m.so_far() - from, 4);
            Image want = before;
            if (picture) {
                const double a = std::pow(220 / 255.0, steps);
                const uint32_t quad = (uint32_t)((double)FAR_Z / (FAR_Z - NEAR_Z) * (1 - NEAR_Z / 10000.0) * 16777215);
                int shown = 0, hidden = 0;
                for (int y = 0; y < H; y++)
                    for (int x = 0; x < W; x++) {
                        if (z[(size_t)(y * W + x)] >> 8 < quad) continue;
                        /* the old depth at half size: near if one of the four pixels is */
                        bool all = true;
                        for (int k = 0; k < 4; k++) all &= far[(size_t)(((y & ~1) + (k >> 1)) * W + (x & ~1) + (k & 1))] >> 24 > 240;
                        if (!all) { hidden++; continue; }
                        shown++;
                        for (int k = 0; k < 3; k++) want(x, y).v[k] += (kept(x, y).v[k] - want(x, y).v[k]) * a;
                    }
                CHECK(shown > 20000 && hidden > 50);
            }
            const Image now = m.look();
            m.save("trail" + std::to_string(steps) + std::to_string(picture));
            if (picture) same(now, want, 5, 1.0, steps == 1 ? "a step a picture" : "two steps a picture", 1500);
            kept = rgb565(now), far = z;
        }
        CHECK(gx::gx_note_count("tex_unknown") == 0 && !nv2a::most.copies_early);
    }
    g_steps = 1;
    CHECK(gxb_fx_trail(255) == 255 && gxb_fx_trail(0) == 0);
}

/* Nothing is drawn, copied or held while an effect is off */
void off() {
    Machine m;
    m.show(), scene();
    m.so_far();
    const uint64_t words = m.c.put;
    g_bloom_before(), g_bloom_after(), g_simple(), g_dof(), g_trail();
    GXFlush();
    CHECK(m.c.put == words && nv2a::most.copies_bytes == 0);
    printf("  no words for the GPU, no memory\n");
}

/* The setting. What the game does with it is a line in SceneFunction::executeDrawImageEffect, which this test can't run */
void setting() {
    Machine m;
    m.show(), scene();
    const Image before = m.look();
    g_effect('s', 15), g_effect('b', 15);
    const uint64_t words = m.c.put;
    gxb_bloom = 2;
    g_simple(), g_bloom_before();
    GXFlush();
    CHECK(m.c.put == words && nv2a::most.copies_bytes == 0);
    gxb_bloom = 1;
    Cost from = m.so_far();
    g_bloom_before();
    CHECK(m.so_far().passes == from.passes);
    g_bloom_after();
    under_budget("BloomEffect, simple", m.so_far() - from, 1.5);
    gxb_bloom = 0;
    CHECK(brightest(m.look(), before) > 30);
}

/* All at once, twice over: the pool has room, and gives nothing back early */
void budget() {
    Machine m;
    for (const char* e = "bsdm"; *e; e++) g_effect(*e, 15);
    Cost most;
    for (int picture = 0; picture < 5; picture++) {
        m.show(), scene(picture);
        g_step();
        const Cost from = m.so_far();
        g_bloom_before(), g_bloom_after(), g_simple(), g_dof(), g_trail();
        most = m.so_far() - from;
        CHECK(!gx::gx_stats.dropped);
    }
    m.show();
    m.c.finish();
    most.print("all four");
    printf("  %u bytes of %u held at most\n", (unsigned)nv2a::most.copies_bytes, (unsigned)POOL);
    CHECK(!m.logged("out of memory") && nv2a::most.copies_early == 0 && nv2a::most.copies_bytes <= POOL);
}

} /* namespace */

const FxTest kPostTests[] = {{"simple", simple}, {"bloom", bloom}, {"depth_of_field", depth_of_field}, {"trail", trail}, {"off", off}, {"setting", setting}, {"post_budget", budget}, {nullptr, nullptr}};

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The game's shadow volumes over made-up scenes. What must be dark is worked out for each pixel from the depth that is there: the
 * point seen, and whether it is in one of the volumes. And GXSetDstAlpha against GX's rules in loops. */
#include "scene.h"

#include <algorithm>
#include <random>

using namespace fx;

namespace {

struct Volume {
    enum { BOX, CYLINDER, SPHERE } kind;
    V3 pos, dir, side, up, front, half;                        /* half sizes, or the radius in x */
    double length;
    /* How far inside: the least distance to a face, negative outside */
    double depth(V3 p) const {
        const V3 r = p - pos;
        if (kind == SPHERE) return half.x - std::sqrt(dot(r, r));
        const double along = dot(r, dir);
        if (kind == CYLINDER) {
            const V3 off = r - dir * along;
            return std::min({half.x - std::sqrt(dot(off, off)), along, length - along});
        }
        /* a box pulled along dir: inside if a step back along dir ends in the box, for some step from 0 to length */
        double from = 0, to = length;
        const V3 axis[3] = {side, up, front};
        const double h[3] = {half.x, half.y, half.z};
        for (int i = 0; i < 3; i++) {
            const double d = dot(dir, axis[i]), x = dot(r, axis[i]);
            if (std::fabs(d) < 1e-9) {
                if (std::fabs(x) > h[i]) return h[i] - std::fabs(x);
                from = std::max(from, 0.0), edge = std::min(edge, h[i] - std::fabs(x));
                continue;
            }
            const double a = (x - h[i]) / d, b = (x + h[i]) / d;
            from = std::max(from, std::min(a, b)), to = std::min(to, std::max(a, b));
        }
        const double e = edge;
        edge = 1e30;
        return std::min(to - from, e);
    }
    mutable double edge = 1e30;
};
std::vector<Volume> volumes;

void f3(float* out, V3 v) { out[0] = (float)v.x, out[1] = (float)v.y, out[2] = (float)v.z; }
void none() { volumes.clear(), g_shadow_none(); }
void box(V3 pos, V3 dir, V3 size, double length, double turn = 0) {
    const V3 side = {std::cos(turn), 0, std::sin(turn)}, up = {0, 1, 0}, front = {-std::sin(turn), 0, std::cos(turn)};
    float a[9], p[3], d[3], s[3];
    f3(a, side), f3(a + 3, up), f3(a + 6, front), f3(p, pos), f3(d, dir), f3(s, size);
    g_shadow_box(a, p, d, s, (float)length);
    volumes.push_back({Volume::BOX, pos, dir, side, up, front, size * 0.5, length});
}
void cylinder(V3 pos, V3 dir, double radius, double length) {
    float p[3], d[3];
    f3(p, pos), f3(d, dir);
    g_shadow_cylinder(p, d, (float)radius, (float)length);
    volumes.push_back({Volume::CYLINDER, pos, dir, {}, {}, {}, {radius, 0, 0}, length});
}
void sphere(V3 pos, double radius) {
    float p[3];
    f3(p, pos);
    g_shadow_sphere(p, (float)radius);
    volumes.push_back({Volume::SPHERE, pos, {}, {}, {}, {}, {radius, 0, 0}, 0});
}

V3 seen(int x, int y, uint32_t z) {                             /* the point a pixel shows */
    const double k = (z >> 8) / 16777215.0, n = NEAR_Z, f = FAR_Z, d = n * f / (f - k * (f - n)), up = kTan * d;
    return {((x + 0.5) / W * 2 - 1) * up * 4 / 3, (1 - (y + 0.5) / H * 2) * up, -d};
}

/* As the scenes are drawn: solid things leave 0 in alpha */
void solid() { camera(), GXSetAlphaUpdate(GX_TRUE), GXSetDstAlpha(GX_TRUE, 0); }
void ball(V3 c, double r, uint32_t rgba, int rings = 48) {
    GXSetCullMode(GX_CULL_NONE);
    const auto at = [&](int i, int k) {
        const double b = i * M_PI / rings, a = k * M_PI / rings;
        return c + V3{std::sin(b) * std::cos(a), std::cos(b), std::sin(b) * std::sin(a)} * r;
    };
    for (int i = 0; i < rings; i++) {
        GXBegin(GX_QUADS, GX_VTXFMT0, (u16)(rings * 2 * 4));
        for (int k = 0; k < rings * 2; k++) {
            const uint32_t color = (i + k) & 1 ? rgba : rgba - 0x18181800;
            vertex(at(i, k), color), vertex(at(i, k + 1), color), vertex(at(i + 1, k + 1), color), vertex(at(i + 1, k), color);
        }
    }
}
void wavy(double y, uint32_t rgba) {                            /* hills from the camera's feet to far away */
    const auto at = [&](int i, int k) {
        const double z = 60 + i * i * 2.2, x = (k - 20) * (40 + z * 0.06);
        return V3{x, y + 45 * std::sin(x / 130) * std::cos(z / 170) + z * 0.02, -z};
    };
    for (int i = 0; i < 44; i++) {
        GXBegin(GX_QUADS, GX_VTXFMT0, 40 * 4);
        for (int k = 0; k < 40; k++) {
            const uint32_t color = (i + k) & 1 ? rgba : rgba + 0x20101000;
            vertex(at(i, k), color), vertex(at(i, k + 1), color), vertex(at(i + 1, k + 1), color), vertex(at(i + 1, k), color);
        }
    }
}

/* Draws the shadows and compares. `slack`: how near a face nobody says which side it is, in units */
void judge(Machine& m, const char* name, double slack, int least, const std::function<void()>& later = {}, const std::function<bool(int, int)>& never = {}) {
    const Image before = m.look();
    const Cost from = m.so_far();
    g_shadows();
    if (later) later();
    const Image unshaded = later ? m.look() : before;
    const std::vector<uint32_t> z = m.zs();
    const Cost drawn = m.so_far();
    g_fill();
    const Cost end = m.so_far();
    (drawn - from).print((std::string(name) + ": volumes").c_str());
    (end - drawn).print("  filled in");
    m.save(std::string("shadow_") + name);
    const Image got = m.look();
    int dark = 0, close = 0, wrong = 0, wx = 0, wy = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const V3 p = seen(x, y, z[(size_t)(y * W + x)]);
            double in = -1e30;
            for (const Volume& v : volumes) in = std::max(in, v.depth(p));
            const double loose = slack + -p.z * 0.002;            /* a pixel is that wide, and slopes are steeper */
            if (std::fabs(in) < loose) { close++; continue; }
            const bool want = in > 0 && !(never && never(x, y));
            const Color &g = got(x, y), &b = unshaded(x, y);
            bool ok = true;
            for (int k = 0; k < 3; k++) ok &= std::fabs(g.v[k] - (want ? b.v[k] * (1 - 128 / 255.0) : b.v[k])) <= 1.5;
            dark += want;
            if (!ok && !wrong++) wx = x, wy = y;
        }
    printf("  %s: %d pixels in shadow, %d too near an edge to say, %d wrong\n", name, dark, close, wrong);
    if (wrong) printf("  the first at %d, %d: got %.0f of %.0f\n", wx, wy, got(wx, wy).v[0], unshaded(wx, wy).v[0]), fail(name);
    CHECK(dark >= least && close < dark * 3 / 2);
    /* nothing stays behind, neither marks nor alpha */
    const std::vector<uint32_t> after = m.zs();
    CHECK(std::none_of(after.begin(), after.end(), [](uint32_t v) { return v & 0xFF; }));
    CHECK(std::all_of(got.at.begin(), got.at.end(), [](const Color& c) { return c.v[3] == 0; }));
    CHECK(nv2a::most.copies_bytes == 0 && !gx::gx_note_count("dst_alpha"));
}

const V3 kDown = {0, -1, 0};

void ground() {
    Machine m;
    m.show(), solid();
    plain_quad({-3000, -200, -100}, {3000, -200, -100}, {3000, -200, -6000}, {-3000, -200, -6000}, 0x80A06000);
    none();
    box({-250, -60, -900}, kDown, {160, 60, 120}, 500, 0.4), cylinder({120, -40, -800}, kDown, 70, 400), sphere({300, -200, -1400}, 120);
    box({0, -40, -1800}, unit({0.4, -1, 0.2}), {200, 80, 200}, 500);
    judge(m, "flat", 0.8, 4500);
}
void curved() {
    {
        Machine m;
        m.show(), solid();
        ball({0, -700, -1500}, 600, 0x70B05000), ball({500, 200, -2200}, 260, 0xB0806000);
        none();
        cylinder({-150, -60, -1300}, unit({0.2, -1, 0}), 90, 500), cylinder({200, -60, -1250}, unit({-0.3, -1, 0}), 60, 500);
        sphere({0, -260, -1080}, 90), box({500, 420, -2000}, kDown, {180, 60, 180}, 700, 0.7);
        judge(m, "planet", 2.5, 8000);
    }
    {
        Machine m;
        m.show(), solid();
        wavy(-200, 0x60904000);
        none();
        for (int i = 0; i < 9; i++) cylinder({(i - 4) * 150.0, 0, -600 - 170.0 * (i % 4)}, kDown, 45 + i * 5, 500);
        sphere({-200, -190, -500}, 60), box({250, 40, -480}, unit({-0.5, -1, 0.1}), {110, 50, 90}, 600, 0.3);
        judge(m, "hills", 1.5, 12000);
    }
}
void inside() {                                                /* the camera in a volume, and volumes over the near plane */
    const struct { const char* name; std::function<void()> f; } runs[] = {
        {"camera inside", [] { cylinder({0, 200, -100}, kDown, 400, 800); }},
        {"over the near plane", [] { box({60, -20, -400}, kDown, {120, 60, 1100}, 500, 0.1), cylinder({260, 100, -550}, unit({-0.3, -1, 0.3}), 90, 900), sphere({-160, -190, -480}, 410); }},
        {"behind the camera", [] { box({0, 0, 300}, unit({0, -0.35, -1}), {240, 100, 100}, 1500), cylinder({-300, 300, 200}, unit({0.1, -0.5, -0.8}), 60, 1500); }}};
    for (int turned = 0; turned < 2; turned++)                 /* counted where the depth test passes, and where it fails */
        for (const auto& r : runs) {
            Machine m;
            gx::gx_stencil_on_fail = turned;
            m.show(), solid();
            wavy(-200, 0x60904000);
            none();
            r.f();
            judge(m, r.name, 1.5, 3000);
        }
    gx::gx_stencil_on_fail = false;
}
void many() {
    std::mt19937 rng(5);
    for (int run = 0; run < 2; run++) {
        Machine m;
        m.show(), solid();
        wavy(-200, 0x60904000);
        none();
        if (!run) {                                            /* all over each other: more than GX's six bits count */
            for (int i = 0; i < 90; i++) cylinder({-60 + (i % 10) * 12.0, 0, -700 - (i / 10) * 12.0}, kDown, 150, 500);
        } else {
            for (int i = 0; i < 160; i++) {
                const double z = -400 - (double)(rng() % 2600), x = ((int)(rng() % 1000) - 500) / 500.0 * -z * 0.6;
                if (i & 1) cylinder({x, 60, z}, kDown, 25 + rng() % 40, 600);
                else box({x, 60, z}, kDown, {40.0 + rng() % 60, 40, 40.0 + rng() % 60}, 600, i * 0.1);
            }
        }
        judge(m, run ? "160 shadows" : "90 on one spot", run ? 0.8 : 1.5, 20000);
    }
}

/* After the volumes the game draws what no shadow may fall on, and Mario where something hides Mario */
void cleared() {
    Machine m;
    m.show(), solid();
    wavy(-200, 0x60904000);
    none();
    cylinder({0, 100, -600}, kDown, 200, 700);
    plain_quad({150, 200, -500}, {330, 200, -500}, {330, -200, -500}, {150, -200, -500}, 0xA0A0A000);      /* a wall */
    const auto on = [](int x, int y, V3 a, V3 b) {             /* the pixels of an upright quad at a depth */
        const double k = 0.5 / (kTan * -a.z), px = (x + 0.5 - W / 2.0) / (W * 0.75 * k), py = -(y + 0.5 - H / 2.0) / (H * k);
        return px > a.x && px < b.x && py > b.y && py < a.y;
    };
    judge(m, "not on these", 1.5, 3000, [] {
        solid();
        plain_quad({-60, -60, -450}, {60, -60, -450}, {60, -140, -450}, {-60, -140, -450}, 0xE0C0B000);
    }, [&](int x, int y) { return on(x, y, {-60, -60, -450}, {60, -140, -450}); });

    /* the silhouette, as J3DModelX's list 3 and MarioActor::drawSilhouette leave the switches */
    m.show(), solid();
    wavy(-200, 0x60904000);
    plain_quad({50, 200, -500}, {330, 200, -500}, {330, -200, -500}, {50, -200, -500}, 0xA0A0A000);
    const Image before = m.look();
    none();
    GXSetZMode(GX_TRUE, GX_GEQUAL, GX_FALSE), GXSetColorUpdate(GX_FALSE), GXSetDstAlpha(GX_TRUE, 0x90);
    gxb_stencil(GXB_STENCIL_MARK);
    plain_quad({0, 60, -700}, {200, 60, -700}, {200, -60, -700}, {0, -60, -700}, 0xFFFFFFFF);
    gxb_stencil(GXB_STENCIL_OFF);
    GXSetColorUpdate(GX_TRUE), GXSetDstAlpha(GX_TRUE, 0);
    g_fill();
    const Image got = m.look();
    int wrong = 0, dark = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const bool want = on(x, y, {0, 60, -700}, {200, -60, -700}) && on(x, y, {50, 200, -500}, {330, -200, -500});
            dark += want;
            for (int k = 0; k < 3; k++) wrong += std::fabs(got(x, y).v[k] - before(x, y).v[k] * (want ? 1 - 128 / 255.0 : 1)) > 1.5;
        }
    printf("  behind a wall: %d pixels dark, %d wrong\n", dark, wrong);
    CHECK(!wrong && dark > 5000);
}

/* VolumeModelDrawer: the light where the scene is inside, once, though the ball's two sides lie over each other */
void light() {
    Machine m;
    m.show(), solid();
    wavy(-200, 0x60904000);
    const Image before = m.look();
    const Cost from = m.so_far();
    const V3 at = {40, -190, -560};
    float p[3];
    f3(p, at);
    g_light(p, 150);
    (m.so_far() - from).print("VolumeModelDrawer");
    m.save("light");
    const Image got = m.look();
    const std::vector<uint32_t> z = m.zs();
    int lit = 0, wrong = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const V3 r = seen(x, y, z[(size_t)(y * W + x)]) - at;
            const double in = 150 - std::sqrt(dot(r, r));
            if (std::fabs(in) < 3) continue;
            lit += in > 0;
            const double add[3] = {0x60, 0x40, 0x10};
            for (int k = 0; k < 3; k++) wrong += std::fabs(got(x, y).v[k] - std::min(255.0, before(x, y).v[k] + (in > 0 ? add[k] : 0))) > 1.5;
            wrong += got(x, y).v[3] != 0 || z[(size_t)(y * W + x)] & 0xFF;
        }
    printf("  %d pixels lit, %d wrong\n", lit, wrong);
    CHECK(lit > 5000 && !wrong && !gx::gx_note_count("dst_alpha"));
}

/* No shadow, no cost */
void nothing() {
    Machine m;
    m.show(), solid();
    wavy(-200, 0x60904000);
    none();
    const Cost from = m.so_far();
    g_shadows(), g_fill();
    const Cost c = m.so_far() - from;
    CHECK(!c.passes && !c.pixels);
    /* and solid things with GXSetDstAlpha(1, 0) are drawn once */
    gx::gx_stats = gx::Stats{};
    solid(), wavy(-200, 0x60904000);
    GXFlush();
    CHECK(gx::gx_stats.alpha_draws == 0);
}

void pixels() {                                                /* coordinates are pixels, z from 0 to -1 is depth from 0 to 1 */
    static const f32 ortho[4][4] = {{2.0f / W, 0, 0, -1}, {0, -2.0f / H, 0, 1}, {0, 0, -1, -1}, {0, 0, 0, 1}};
    GXSetProjection(ortho, GX_ORTHOGRAPHIC);
}

/* ---- GXSetDstAlpha, with every switch it goes with, against GX's rules ---- */
struct Px { int c[4]; uint32_t z; };
int six(int v) { return (v & 0xFC) | v >> 6; }
void dst_alpha() {
    std::mt19937 rng(11);
    const auto any = [&](int n) { return (int)(rng() % (unsigned)n); };
    int parts = 0, draws = 0;
    for (int run = 0; run < 60; run++) {
        Machine m;
        m.show(), camera();
        pixels();
        std::vector<Px> want(W * H, Px{{0, 0, 0, 0}, 0xFFFFFF});
        for (int n = 0; n < 40; n++, draws++) {
            static const int factors[] = {GX_BL_ZERO, GX_BL_ONE, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_BL_DSTALPHA, GX_BL_INVDSTALPHA};
            static const int compares[] = {GX_ALWAYS, GX_GREATER, GX_EQUAL, GX_NEQUAL}, depths[] = {GX_LEQUAL, GX_GEQUAL, GX_ALWAYS, GX_LESS, GX_EQUAL};
            const int mode = any(3) == 2 ? GX_BM_SUBTRACT : any(2) ? GX_BM_BLEND : GX_BM_NONE, sf = factors[any(6)], df = factors[any(6)];
            const int test = compares[any(3) ? 0 : any(4)], ref = any(2) ? 0 : any(256), zf = depths[any(5)];
            const bool color = any(4), alpha = any(5), constant = any(3), zt = any(3), zw = any(2);
            const int value = any(3) ? any(2) ? 0 : 255 : any(256);
            GXSetBlendMode(mode, sf, df, GX_LO_COPY), GXSetAlphaCompare(test, (u8)ref, GX_AOP_AND, GX_ALWAYS, 0);
            GXSetZMode(zt, zf, zw), GXSetColorUpdate(color), GXSetAlphaUpdate(alpha), GXSetDstAlpha(constant, (u8)value);
            const int quads = any(3) ? 1 : 3;
            GXBegin(GX_QUADS, GX_VTXFMT0, (u16)(quads * 4));
            for (int q = 0; q < quads; q++) {
                const int x0 = any(W - 40), y0 = any(H - 40), x1 = x0 + 8 + any(std::min(200, W - x0 - 8)), y1 = y0 + 8 + any(std::min(200, H - y0 - 8)), step = 1 + any(6);
                const double depth = step / 8.0;
                const int c[4] = {any(256), any(256), any(256), any(4) ? any(256) : any(2) * 255};
                const uint32_t rgba = (uint32_t)c[0] << 24 | (uint32_t)c[1] << 16 | (uint32_t)c[2] << 8 | (uint32_t)c[3];
                const V3 v[4] = {{(double)x0, (double)y0, -depth}, {(double)x1, (double)y0, -depth}, {(double)x1, (double)y1, -depth}, {(double)x0, (double)y1, -depth}};
                for (const V3& p : v) vertex(p, rgba);
                const uint32_t z = (uint32_t)(step * 0x200000);
                for (int y = y0; y < y1; y++)
                    for (int x = x0; x < x1; x++) {
                        Px& p = want[(size_t)(y * W + x)];
                        if (!(test == GX_ALWAYS || (test == GX_GREATER ? c[3] > ref : test == GX_EQUAL ? c[3] == ref : c[3] != ref))) continue;
                        const long d = (long)z - (long)p.z, near = std::labs(d) < 8 ? 0 : d;
                        if (zt && !(zf == GX_LEQUAL ? near <= 0 : zf == GX_GEQUAL ? near >= 0 : zf == GX_LESS ? near < 0 : zf == GX_EQUAL ? near == 0 : true)) continue;
                        const double sa = c[3] / 255.0, da = p.c[3] / 255.0;
                        const auto f = [&](int k) { return k == GX_BL_ZERO ? 0 : k == GX_BL_ONE ? 1 : k == GX_BL_SRCALPHA ? sa : k == GX_BL_INVSRCALPHA ? 1 - sa : k == GX_BL_DSTALPHA ? da : 1 - da; };
                        const auto out = [&](int s, int old) {
                            const double r = mode == GX_BM_SUBTRACT ? old - s : mode == GX_BM_BLEND ? s * f(sf) + old * f(df) : s;
                            return (int)std::clamp(std::floor(r + 0.5), 0.0, 255.0);
                        };
                        const int a = out(c[3], p.c[3]);
                        if (color) for (int k = 0; k < 3; k++) p.c[k] = out(c[k], p.c[k]);
                        if (alpha) p.c[3] = constant ? six(value) : a;
                        if (zt && zw) p.z = z;
                    }
            }
        }
        const Image got = m.look();
        int wrong = 0, worst = 0;
        for (int i = 0; i < W * H; i++)
            for (int k = 0; k < 4; k++) {
                const int d = (int)std::fabs(got.at[(size_t)i].v[k] - want[(size_t)i].c[k]);
                worst = std::max(worst, d), wrong += d > 8;     /* forty layers of rounding, each a little otherwise */
            }
        if (wrong) m.save("dst_alpha"), printf("  run %d: %d wrong, by up to %d\n", run, wrong, worst), fail("a constant alpha");
        parts += (int)gx::gx_stats.alpha_draws;
        gx::gx_stats = gx::Stats{};
        CHECK(!gx::gx_note_count("dst_alpha"));
    }
    printf("  %d draws with any switches, %d more for alpha\n", draws, parts);
}

/* ---- Mario's shadow on uneven ground: CollisionShadow with a picture of its own ---- */
void mario() {
    for (int mode : {0, 2}) {
        Machine m;
        m.show(), solid();
        const V3 at = {0, -100, -500};
        plain_quad({-600, -160, -100}, {600, -160, -100}, {600, -160, -1500}, {-600, -160, -1500}, 0x90B07000);
        const Image before = m.look();
        const float pos[3] = {0, -100, -500}, dir[3] = {0, -1, 0}, up[3] = {0, 0, 1}, half[2] = {60, 60};
        g_mario_shadow(mode, pos, dir, up, half, 100);
        /* two triangles of the ground under Mario, with the picture's coordinates */
        const double y0 = mode ? -159.5 : -160.5;               /* the game moves them down for one, up for the other */
        const V3 corner[4] = {{-60, y0, -560}, {60, y0, -560}, {60, y0, -440}, {-60, y0, -440}};
        const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        const int index[6] = {0, 1, 2, 0, 2, 3};
        float xyz[18], st[12];
        for (int i = 0; i < 6; i++) f3(xyz + i * 3, corner[index[i]]), st[i * 2] = uv[index[i]][0], st[i * 2 + 1] = uv[index[i]][1];
        g_mario_triangles(2, xyz, st);
        /* the picture: 0x80 in the middle, nothing around it */
        camera();
        pixels();
        GXSetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE), GXSetColorUpdate(GX_FALSE), GXSetAlphaUpdate(GX_TRUE), GXSetDstAlpha(GX_TRUE, 0);
        plain_quad({448, 0, -0.5}, {608, 0, -0.5}, {608, 160, -0.5}, {448, 160, -0.5}, 0xFF);
        GXSetDstAlpha(GX_FALSE, 0);
        plain_quad({488, 40, -0.5}, {568, 40, -0.5}, {568, 120, -0.5}, {488, 120, -0.5}, 0x80);
        g_mario_capture(), g_mario_clear();
        const Cost from = m.so_far();
        g_mario_draw();
        (m.so_far() - from).print(mode ? "CollisionShadow, uneven ground" : "CollisionShadow, flat ground");
        const Image got = m.look();
        m.save(mode ? "mario_uneven" : "mario_flat");
        const std::vector<uint32_t> z = m.zs();
        int wrong = 0, dark = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const V3 p = seen(x, y, z[(size_t)(y * W + x)]);
                if (z[(size_t)(y * W + x)] >> 8 > 0xFFFF00) continue;
                const double dx = std::fabs(p.x - at.x), dz = std::fabs(p.z - at.z);
                double r = std::max(dx, dz);
                /* on uneven ground the game empties what is around the picture 5 units higher, which cuts the near edge */
                const V3 lifted = p * ((-y0 - 5) / -p.y);
                if (mode) r = std::max({r, std::fabs(lifted.x - at.x), std::fabs(lifted.z - at.z)});
                if (std::fabs(r - 30) < 5) continue;                     /* a line of the screen is that deep */
                const bool in = r < 30;
                dark += in;
                if (!mode) {                                     /* only alpha is marked; the game never shows it */
                    wrong += got(x, y).v[3] != (in ? six(64) : 0);
                    continue;
                }
                /* and marks stay where the box goes on and the lifted triangles don't empty it, on GX too; nothing reads them after this */
                const double box = std::max(dx, dz), over = std::max(std::fabs(lifted.x - at.x), std::fabs(lifted.z - at.z));
                if (std::fabs(box - 60) > 5 && std::fabs(over - 60) > 5 && std::fabs(over - 30) > 5)
                    wrong += got(x, y).v[3] != (box < 60 && (over > 60 || (over < 30 && !in)) ? 255 : 0);
                const int was = wrong;
                for (int k = 0; k < 3; k++) wrong += std::fabs(got(x, y).v[k] - before(x, y).v[k] * (in ? 1 - 128 / 255.0 : 1)) > 2.5;
                if (wrong && !was) printf("  the first at %d, %d (%.0f, %.0f from the middle): got %.0f of %.0f\n", x, y, p.x - at.x, p.z - at.z, got(x, y).v[0], before(x, y).v[0]);
            }
        printf("  mode %d: %d pixels dark, %d wrong\n", mode, dark, wrong);
        CHECK(dark > 500 && !wrong);
        CHECK(!gx::gx_note_count("dst_alpha") && !gx::gx_note_count("tex_unknown"));
    }
}

} /* namespace */

const FxTest kShadowTests[] = {{"ground", ground}, {"curved", curved}, {"inside", inside}, {"many", many}, {"cleared", cleared}, {"light", light}, {"nothing", nothing},
                               {"dst_alpha", dst_alpha}, {"mario", mario}, {nullptr, nullptr}};

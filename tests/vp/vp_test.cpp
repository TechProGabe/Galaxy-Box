/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Checks src/gx/vp. Run by test_vp.py.
 *
 * Programs are run from their encoded words by an interpreter written from the
 * field table in xemu's pgraph/glsl/vsh-prog.c, sharing nothing with the
 * encoder, and compared with GX's formulas in double precision (Dolphin's
 * TransformUnit.cpp and PixelShaderGen.cpp describe them). Constants come from
 * vp_put_*, so those are checked too. Everything a program shouldn't read, and
 * every temporary before it is written, holds NaN. */
#include "../../src/gx/vp/vp_ops.h"
#include "gxb/mesh.h"

#include <chrono>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using namespace gxb;

static int failures;
#define CHECK(c, ...) \
    do { \
        if (!(c)) { \
            if (++failures <= 20) printf("FAIL %d: ", __LINE__), printf(__VA_ARGS__), printf("\n"); \
        } \
    } while (0)

/* ====================================================================== interpreter */

static uint32_t field(const uint32_t* w, int word, int bit, int n) { return w[word] >> bit & ((1u << n) - 1); }

struct Machine {
    float v[16][4], c[192][4];
    float o[16][4];
    uint8_t wrote[16];
    uint32_t reads[6];     /* constant rows read without A0 */
    int palette_reads;
    const char* bad;
};

static float mul0(float a, float b) { return a == 0.0f || b == 0.0f ? 0.0f : a * b; }   /* xemu's _MUL */

struct Operand {
    int mux, reg, neg, swz[4];
};

static void fetch(Machine& m, float r[16][4], int a0, const uint32_t* w, const Operand& p, float out[4]) {
    const float* src = nullptr;
    if (p.mux == 1) {
        if (p.reg > 11) m.bad = "temporary past r11";
        src = r[p.reg];
    } else if (p.mux == 2) {
        src = m.v[field(w, 1, 9, 4)];
    } else if (p.mux == 3) {
        int i = (int)field(w, 1, 13, 8);
        if (field(w, 3, 1, 1)) {
            m.palette_reads++;
            if (i < VPC_POS || i >= VPC_END) m.bad = "A0 outside the palettes";
            i += a0;
        } else {
            m.reads[i >> 5] |= 1u << (i & 31);
        }
        if (i < 0 || i >= 192 || i == 58 || i == 59) {
            m.bad = "constant row out of range";
            i = 0;
        }
        src = m.c[i];
    } else {
        m.bad = "operand without a source";
        return;
    }
    for (int k = 0; k < 4; k++) out[k] = p.neg ? -src[p.swz[k]] : src[p.swz[k]];
}

/* mac_first: older xemu ran the halves of a pair one after the other; the
 * hardware reads everything before it writes. Programs must work both ways. */
static void run(Machine& m, const VpProgram& p, bool mac_first) {
    float r[16][4];
    int a0 = -100000;
    for (auto& x : r)
        for (float& f : x) f = NAN;
    for (auto& x : m.o)
        for (float& f : x) f = NAN;
    memset(m.wrote, 0, sizeof m.wrote);
    memset(m.reads, 0, sizeof m.reads);
    m.palette_reads = 0;
    m.bad = nullptr;
    if (p.n < 1 || p.n > 136) {
        m.bad = "length";
        return;
    }
    for (int pc = 0; pc < p.n; pc++) {
        const uint32_t* w = &p.words[pc * 4];
        const int ilu = (int)field(w, 1, 25, 3), mac = (int)field(w, 1, 21, 4);
        const Operand A = {(int)field(w, 2, 26, 2), (int)field(w, 2, 28, 4), (int)field(w, 1, 8, 1),
                           {(int)field(w, 1, 6, 2), (int)field(w, 1, 4, 2), (int)field(w, 1, 2, 2), (int)field(w, 1, 0, 2)}};
        const Operand B = {(int)field(w, 2, 11, 2), (int)field(w, 2, 13, 4), (int)field(w, 2, 25, 1),
                           {(int)field(w, 2, 23, 2), (int)field(w, 2, 21, 2), (int)field(w, 2, 19, 2), (int)field(w, 2, 17, 2)}};
        const Operand Cc = {(int)field(w, 3, 28, 2), (int)(field(w, 2, 0, 2) << 2 | field(w, 3, 30, 2)), (int)field(w, 2, 10, 1),
                            {(int)field(w, 2, 8, 2), (int)field(w, 2, 6, 2), (int)field(w, 2, 4, 2), (int)field(w, 2, 2, 2)}};
        const uint32_t mac_mask = field(w, 3, 24, 4), ilu_mask = field(w, 3, 16, 4), out_mask = field(w, 3, 12, 4);
        const int out_r = (int)field(w, 3, 20, 4), out_o = (int)field(w, 3, 3, 8), out_ilu = (int)field(w, 3, 2, 1);
        float a[4] = {}, b[4] = {}, c[4] = {}, x[4] = {}, y[4] = {};
        const bool uses_a = mac != 0, uses_b = mac == 2 || (mac >= 4 && mac <= 12), uses_c = mac == 3 || mac == 4 || ilu;
        if (w[0]) m.bad = "first word";
        if (uses_a) fetch(m, r, a0, w, A, a);
        if (uses_b) fetch(m, r, a0, w, B, b);
        if (uses_c) fetch(m, r, a0, w, Cc, c);
        float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        switch (mac) {
        case 0: break;
        case 1: memcpy(x, a, 16); break;
        case 2: for (int k = 0; k < 4; k++) x[k] = mul0(a[k], b[k]); break;
        case 3: for (int k = 0; k < 4; k++) x[k] = a[k] + c[k]; break;
        case 4: for (int k = 0; k < 4; k++) x[k] = mul0(a[k], b[k]) + c[k]; break;
        case 5: x[0] = x[1] = x[2] = x[3] = dot; break;
        case 6: x[0] = x[1] = x[2] = x[3] = dot + b[3]; break;
        case 7: x[0] = x[1] = x[2] = x[3] = dot + a[3] * b[3]; break;
        /* a NaN operand must show, whatever min and max would do with it */
        case 9: for (int k = 0; k < 4; k++) x[k] = isnan(a[k] + b[k]) ? NAN : a[k] < b[k] ? a[k] : b[k]; break;
        case 10: for (int k = 0; k < 4; k++) x[k] = isnan(a[k] + b[k]) ? NAN : a[k] > b[k] ? a[k] : b[k]; break;
        case 11: for (int k = 0; k < 4; k++) x[k] = isnan(a[k] + b[k]) ? NAN : a[k] < b[k]; break;
        case 12: for (int k = 0; k < 4; k++) x[k] = isnan(a[k] + b[k]) ? NAN : a[k] >= b[k]; break;
        case 13:
            if (isnan(a[0])) m.bad = "A0 from nothing";
            else a0 = (int)floorf(a[0]);
            break;
        default: m.bad = "unknown MAC operation";
        }
        auto write_mac = [&] {
            if (mac_mask && mac == 0) m.bad = "MAC mask without an operation";
            if (mac_mask && out_r > 11) m.bad = "write past r11";
            for (int k = 0; k < 4; k++)
                if (mac_mask >> (3 - k) & 1) r[out_r][k] = x[k];
        };
        if (mac_first) {
            write_mac();
            if (ilu) fetch(m, r, a0, w, Cc, c);
        }
        switch (ilu) {
        case 0: break;
        case 1: memcpy(y, c, 16); break;
        case 2: y[0] = y[1] = y[2] = y[3] = 1.0f / c[0]; break;
        case 3: {
            const float lo = ldexpf(1, -64), hi = ldexpf(1, 64);
            float t = 1.0f / c[0];
            if (!isnan(t)) t = copysignf(fminf(fmaxf(fabsf(t), lo), hi), t);
            y[0] = y[1] = y[2] = y[3] = t;
            break;
        }
        case 4: y[0] = y[1] = y[2] = y[3] = 1.0f / sqrtf(fabsf(c[0])); break;
        case 5: {
            y[0] = exp2f(floorf(c[0]));
            y[1] = c[0] - floorf(c[0]);
            /* Direct3D promises 10 bits for this lane, so give it no more */
            int e;
            const float f = frexpf(exp2f(c[0]), &e);
            y[2] = ldexpf(floorf(f * 1024) / 1024, e);
            y[3] = 1;
            break;
        }
        default: m.bad = "unexpected ILU operation";
        }
        if (!mac_first) write_mac();
        if (ilu_mask) {
            const int to = mac ? 1 : out_r;   /* beside a MAC operation: always r1 */
            if (!ilu) m.bad = "ILU mask without an operation";
            if (mac_mask && out_r == 1 && mac) m.bad = "both units write r1";
            if (to > 11) m.bad = "write past r11";
            for (int k = 0; k < 4; k++)
                if (ilu_mask >> (3 - k) & 1) r[to][k] = y[k];
        }
        if (out_mask) {
            if (!field(w, 3, 11, 1)) m.bad = "writes a constant";
            if (out_o > 12 || (out_o > 6 && out_o < 9)) m.bad = "unexpected output";
            else
                for (int k = 0; k < 4; k++)
                    if (out_mask >> (3 - k) & 1) {
                        if (m.wrote[out_o] >> k & 1) m.bad = "output written twice";
                        m.o[out_o][k] = out_ilu ? y[k] : x[k];
                        m.wrote[out_o] |= (uint8_t)(1u << k);
                    }
        }
        if ((w[3] & 1) != (uint32_t)(pc == p.n - 1)) m.bad = "FINAL in the wrong place";
    }
}

/* ====================================================================== random numbers */

static uint32_t rng = 1;
static uint32_t rnd() {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
static int below(int n) { return (int)(rnd() % (uint32_t)n); }
static float rf(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() >> 8) / 16777216.0f; }
static void unit3(float v[3]) {
    float n;
    do {
        for (int i = 0; i < 3; i++) v[i] = rf(-1, 1);
        n = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    } while (n < 0.2f);
    for (int i = 0; i < 3; i++) v[i] /= n;
}

/* ====================================================================== a GX draw */

struct Scene {
    VpState s;
    int mtx_count, pos_frac, tex_frac[8];
    float shell_length;
    float pos_mtx[16][3][4], nrm_mtx[16][3][3];
    float tex_mtx[8][3][4], post_mtx[8][3][4];
    float proj[4][4], view[6];
    VpLight light[8];
    uint8_t mat[2][4], amb[2][4];
    float fog[4], znear, zfar, point_size;
};
struct Vertex {
    float pos[3], nrm[3], bin[3], tan[3];   /* pos and tex as stored: before 2^-frac */
    uint8_t col[2][4];
    float tex[8][2];
    int mtx;
    float shell[4];                         /* fur: a way in s16, and whether it is gone by 1 instead of the length */
};

static const float ZMAX = 16777215.0f;

static void rand_mtx(float m[3][4], float scale, float move) {
    float x[3], y[3], z[3];
    unit3(x);
    do {
        unit3(y);
        const float d = x[0] * y[0] + x[1] * y[1] + x[2] * y[2];
        for (int i = 0; i < 3; i++) y[i] -= d * x[i];
    } while (y[0] * y[0] + y[1] * y[1] + y[2] * y[2] < 0.05f);
    const float n = sqrtf(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
    for (int i = 0; i < 3; i++) y[i] /= n;
    z[0] = x[1] * y[2] - x[2] * y[1], z[1] = x[2] * y[0] - x[0] * y[2], z[2] = x[0] * y[1] - x[1] * y[0];
    /* uneven scale: the reason GX has separate normal matrices */
    const float sx = scale * rf(0.5f, 2), sy = scale * rf(0.5f, 2), sz = scale * rf(0.5f, 2);
    for (int i = 0; i < 3; i++) m[i][0] = x[i] * sx, m[i][1] = y[i] * sy, m[i][2] = z[i] * sz, m[i][3] = rf(-move, move);
}
/* inverse transpose of the 3x3 part */
static void normal_mtx(const float m[3][4], float n[3][3]) {
    double det = 0;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            const int i1 = (i + 1) % 3, i2 = (i + 2) % 3, j1 = (j + 1) % 3, j2 = (j + 2) % 3;
            n[i][j] = m[i1][j1] * m[i2][j2] - m[i1][j2] * m[i2][j1];
        }
        det += i == 0 ? m[0][0] * n[0][0] + m[0][1] * n[0][1] + m[0][2] * n[0][2] : 0;
    }
    for (int i = 0; i < 9; i++) n[i / 3][i % 3] = (float)(n[i / 3][i % 3] / det);
}

static void rand_light(VpLight& l, bool spec, int style) {
    float d[3];
    unit3(d);
    for (int i = 0; i < 4; i++) l.color[i] = (uint8_t)below(256);
    if (spec) {   /* GXInitSpecularDir and GXInitLightShininess */
        const float shiny = rf(2, 60);
        float h[3] = {-d[0], -d[1], 1 - d[2]};
        const float n = sqrtf(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]) + 1e-6f;
        for (int i = 0; i < 3; i++) l.dir[i] = h[i] / n, l.pos[i] = d[i] * -1e18f;
        l.a[0] = l.a[1] = 0, l.a[2] = 1;
        l.k[0] = shiny / 2, l.k[1] = 0, l.k[2] = 1 - shiny / 2;
        if (l.k[2] < -l.k[0] * 0.95f) l.k[2] = -l.k[0] * 0.95f;
        return;
    }
    const float far = style == 1 ? 1e6f : 3000;   /* parallel light, or a lamp in the scene */
    for (int i = 0; i < 3; i++) l.pos[i] = d[i] * far + (i == 2 ? -1500 : 0), l.dir[i] = 0;
    unit3(l.dir);
    l.a[0] = 1, l.a[1] = l.a[2] = 0, l.k[0] = 1, l.k[1] = l.k[2] = 0;
    if (style == 1) return;
    if (below(3)) {
        if (below(2)) {   /* GXInitLightSpot, GX_SP_COS and GX_SP_SHARP */
            const float cr = rf(0, 0.8f), dd = (1 - cr) * (1 - cr);
            if (below(2)) l.a[0] = -cr / (1 - cr), l.a[1] = 1 / (1 - cr), l.a[2] = 0;
            else l.a[0] = cr * (cr - 2) / dd, l.a[1] = 2 / dd, l.a[2] = -1 / dd;
        } else {
            for (float& a : l.a) a = rf(-1, 2);
        }
    }
    const int dist = below(4);   /* GXInitLightDistAttn: off, gentle, medium, steep */
    const float ref = rf(100, 3000), b = rf(0.1f, 0.9f), f = (1 - b) / b;
    if (dist == 1) l.k[1] = f / ref;
    if (dist == 2) l.k[1] = 0.5f * f / ref, l.k[2] = 0.5f * f / (ref * ref);
    if (dist == 3) l.k[2] = f / (ref * ref);
    if (dist == 0 && !below(4)) l.k[0] = 0;   /* never set */
}

static void projection(Scene& sc, bool ortho) {
    const float n = rf(5, 60), f = rf(20000, 200000), t = rf(0.3f, 0.7f), a = 1.333f;
    memset(sc.proj, 0, sizeof sc.proj);
    if (ortho) {
        sc.proj[0][0] = 2 / 640.0f, sc.proj[1][1] = 2 / 456.0f, sc.proj[2][2] = -1 / (f - n), sc.proj[2][3] = -f / (f - n);
        sc.proj[3][3] = 1;
    } else {
        sc.proj[0][0] = 1 / (t * a), sc.proj[1][1] = 1 / t, sc.proj[2][2] = -n / (f - n), sc.proj[2][3] = -f * n / (f - n);
        sc.proj[3][2] = -1;
    }
    const float view[6] = {rf(-10, 20), rf(-10, 20), 640, 456, below(3) ? 0 : rf(0, 0.2f), below(3) ? 1 : rf(0.8f, 1)};
    memcpy(sc.view, view, sizeof view);
    sc.znear = n, sc.zfar = f;
    /* fog that ends where the projection does, or somewhere else */
    sc.fog[0] = rf(100, 3000), sc.fog[1] = sc.fog[0] + rf(500, below(2) ? 3000 : 20000), sc.fog[2] = n, sc.fog[3] = f;
    if (!below(3)) sc.fog[2] = rf(1, 100), sc.fog[3] = rf(5000, 100000);
}

static void defaults(Scene& sc) {
    memset(&sc, 0, sizeof sc);
    VpState& s = sc.s;
    s.attrs = GXB_GX_POS;
    s.nchans = 1, s.colors = 1;
    for (auto& c : s.chan) c.attn_fn = VP_AF_NONE;
    for (int i = 0; i < 8; i++) s.gen[i].type = VP_TG_MTX2x4, s.gen[i].src = (uint8_t)(VP_TG_TEX0 + i), s.gen[i].identity = 1;
    sc.mtx_count = 16;
    sc.point_size = rf(1, 20);
    for (int i = 0; i < 16; i++) {
        rand_mtx(sc.pos_mtx[i], rf(0.3f, 3), 300);
        sc.pos_mtx[i][2][3] -= 2000;
        normal_mtx(sc.pos_mtx[i], sc.nrm_mtx[i]);
    }
    for (int i = 0; i < 8; i++) {
        rand_mtx(sc.tex_mtx[i], 1, 1), rand_mtx(sc.post_mtx[i], 0.5f, 1);
        rand_light(sc.light[i], false, i < 2);
    }
    for (int i = 0; i < 16; i++) sc.mat[i / 4 % 2][i % 4] = (uint8_t)below(256), sc.amb[i / 4 % 2][i % 4] = (uint8_t)below(100);
    projection(sc, false);
}

static void set_light_bits(Scene& sc) {
    static float scratch[192][4];
    sc.s.ang_one = sc.s.dist_one = 0;
    for (int i = 0; i < 8; i++) {
        const unsigned r = vp_put_light(scratch, i, sc.light[i]);
        sc.s.ang_one |= (uint8_t)((r & 1) << i), sc.s.dist_one |= (uint8_t)((r >> 1) << i);
    }
}

static void random_scene(Scene& sc) {
    static const uint8_t masks[] = {1, 2, 3, 3, 5, 6, 7, 7, 8, 0x0F, 0x0F, 0x10, 0x11, 0x3F, 0x81, 0xFF};
    defaults(sc);
    VpState& s = sc.s;
    s.xform = below(12) ? VPX_GX : VPX_DIRECT;
    if (s.xform == VPX_GX && below(2)) s.attrs |= GXB_GX_PNMTXIDX;
    if (below(10)) s.attrs |= GXB_GX_NRM;
    if (!below(12)) s.attrs |= GXB_GX_NBT;
    if (below(2)) s.attrs |= GXB_GX_CLR(0);
    if (!below(5)) s.attrs |= GXB_GX_CLR(1);
    for (int i = 0; i < 8; i++)
        if (below(3)) s.attrs |= GXB_GX_TEX(i);
    s.pos_scaled = (uint8_t)below(2);
    sc.pos_frac = s.pos_scaled ? 1 + below(8) : 0;
    s.shell = !below(6), sc.shell_length = rf(0, 30);
    for (int& f : sc.tex_frac) f = below(2) ? 8 + below(8) : 0;
    s.nchans = (uint8_t)below(3);
    s.colors = (uint8_t)(rnd() & 3);
    const uint8_t mask = masks[below(16)];
    bool spec_light[8] = {};
    for (int c = 0; c < 4; c++) {
        VpChanState& ch = s.chan[c];
        ch = {(uint8_t)(below(3) != 0), (uint8_t)!below(3), (uint8_t)below(2), below(3) ? mask : masks[below(16)],
              (uint8_t)(below(4) ? 2 : below(3)), (uint8_t)(below(3) ? 1 + below(2) : 0)};
        if (c >= 2 && below(2)) ch = s.chan[c - 2];   /* GX_COLOR0A0 */
    }
    for (int i = 0; i < 8; i++) {
        /* a light is set up for highlights or for the rest */
        for (auto& ch : s.chan)
            if (ch.attn_fn == VP_AF_SPEC && ch.light_mask >> i & 1 && below(2)) spec_light[i] = true;
        rand_light(sc.light[i], spec_light[i], below(3));
    }
    set_light_bits(sc);
    for (int i = 0; i < 8; i++) {
        VpGenState& g = s.gen[i];
        g.type = (uint8_t)(below(8) ? below(2) : VP_TG_SRTG);
        g.src = (uint8_t)(g.type == VP_TG_SRTG ? VP_TG_COLOR0 + below(2) : below(3) ? VP_TG_TEX0 + below(8) : below(4));
        g.normalize = !below(4);
        g.has_post = !below(3);
        g.identity = (uint8_t)below(2);
        g.per_vertex = g.src < VP_TG_TEX0 && s.attrs & GXB_GX_PNMTXIDX && below(2);
        if (g.type == VP_TG_MTX3x4 || g.has_post) {
            /* q away from 0, as in any sane projected map */
            for (int j = 0; j < 3; j++) sc.tex_mtx[i][2][j] *= 0.05f, sc.post_mtx[i][2][j] *= 0.05f;
            sc.tex_mtx[i][2][3] = rf(1.5f, 3), sc.post_mtx[i][2][3] = rf(1.5f, 3);
            const int row = below(3);
            const float fixed[2][4] = {{0, 0, 1, 0}, {0, 0, 0, 1}};
            if (row) memcpy(sc.post_mtx[i][2], fixed[row - 1], 16);
        }
        if (g.src == VP_TG_POS)   /* positions are large */
            for (int j = 0; j < 9; j++) sc.tex_mtx[i][j / 3][j % 3] *= 0.002f;
        g.post_q = vp_post_q(sc.post_mtx[i]);
    }
    s.ncoords = (uint8_t)below(5);
    for (auto& c : s.coord) c = (uint8_t)below(8);
    s.divide = below(4) ? 0 : (uint8_t)(rnd() & 15);
    static const uint8_t fogs[] = {0, 0, 0, 2, 2, 4, 5, 6, 7};
    s.fog_type = fogs[below(9)];
    const bool ortho = !below(8);
    if (ortho) s.fog_type |= s.fog_type ? 8 : 0;
    projection(sc, ortho);
    s.point = (uint8_t)(below(6) ? 0 : 1 + below(2));
}

static void random_vertex(const Scene& sc, Vertex& v) {
    memset(&v, 0, sizeof v);
    const bool direct = sc.s.xform == VPX_DIRECT;
    for (int i = 0; i < 3; i++) {
        float p = rf(-300, 300);
        if (direct && i == 2) p -= 1000;
        v.pos[i] = sc.s.pos_scaled ? floorf(ldexpf(p, sc.pos_frac)) : p;
        if (sc.s.pos_scaled) v.pos[i] = fminf(fmaxf(v.pos[i], -32768), 32767);
    }
    unit3(v.nrm), unit3(v.bin), unit3(v.tan);
    for (int i = 0; i < 3; i++) v.nrm[i] = floorf(v.nrm[i] * (i < 2 ? 1023 : 511) + 0.5f) / (i < 2 ? 1023.0f : 511.0f);
    for (int i = 0; i < 8; i++) v.col[i / 4][i % 4] = (uint8_t)below(256);
    for (int i = 0; i < 16; i++) {
        const float t = rf(-1, 2);
        v.tex[i / 2][i % 2] = sc.tex_frac[i / 2] ? floorf(ldexpf(t * 0.4f, sc.tex_frac[i / 2])) : t;
    }
    v.mtx = sc.s.attrs & GXB_GX_PNMTXIDX ? below(sc.mtx_count) : 0;
    if (sc.s.shell) {
        unit3(v.shell);
        for (int i = 0; i < 3; i++) v.shell[i] = floorf(v.shell[i] * 32767);
        v.shell[3] = below(3) == 0;
    }
}

/* ====================================================================== GX's formulas, in double */

struct Expect {
    double x, y, z, w;
    double col[2][4];      /* 0..1 */
    int col8[2][4];        /* GX's integer steps */
    double tex[8][3];
    double fog;
    bool near_edge;        /* a highlight switching on or off right here */
};

typedef double D3[3];
static double dot3(const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static double clamp01(double x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

static void expect_colors(const Scene& sc, const Vertex& v, const D3 P, const D3 N, uint8_t keep, Expect& e) {
    const uint32_t attrs = sc.s.attrs;
    const bool c0 = attrs & GXB_GX_CLR(0), c1 = attrs & GXB_GX_CLR(1);
    for (int ch = 0; ch < 2; ch++) {
        uint8_t vtx[4] = {255, 255, 255, 255};
        if (ch == 0 && (c0 || c1)) memcpy(vtx, v.col[c0 ? 0 : 1], 4);
        if (ch == 1 && c0 && c1) memcpy(vtx, v.col[1], 4);
        for (int k = 0; k < 4; k++) {
            const VpChanState& s = sc.s.chan[ch + (k == 3 ? 2 : 0)];
            const int mat = s.mat_vtx ? vtx[k] : sc.mat[ch][k];
            if (!s.enable) {
                e.col[ch][k] = mat / 255.0, e.col8[ch][k] = mat;
                continue;
            }
            const int amb = s.amb_vtx ? vtx[k] : sc.amb[ch][k];
            double sum = amb;
            int isum = amb;
            for (int i = 0; i < 8; i++) {
                if (!((s.light_mask & keep) >> i & 1)) continue;
                const VpLight& l = sc.light[i];
                const D3 pos = {l.pos[0], l.pos[1], l.pos[2]}, dir = {l.dir[0], l.dir[1], l.dir[2]};
                D3 L = {pos[0] - P[0], pos[1] - P[1], pos[2] - P[2]};
                const double d2 = dot3(L, L), d = sqrt(d2);
                for (double& x : L) x /= d;
                const double ndl = dot3(N, L);
                double attn = 1;
                if (s.attn_fn != VP_AF_NONE) {
                    const bool spec = s.attn_fn == VP_AF_SPEC;
                    if (spec && fabs(ndl) < 1e-4) e.near_edge = true;
                    const double c = spec ? (ndl >= 0 ? fmax(0, dot3(N, dir)) : 0) : fmax(0, dot3(L, dir));
                    const double t = spec ? c : d;
                    const double top = fmax(0, l.a[0] + l.a[1] * c + l.a[2] * c * c);
                    const double bottom = l.k[0] + l.k[1] * t + l.k[2] * t * t;
                    attn = bottom == 0 ? (top > 0 ? 1 : 0) : top / bottom;
                    if (l.k[0] == 0 && l.k[1] == 0 && l.k[2] == 0) attn = top;   /* vp_put_light's rule */
                }
                double diff = 1;
                if (s.attn_fn != VP_AF_SPEC && s.diff_fn == VP_DF_SIGN) diff = ndl;
                if (s.attn_fn != VP_AF_SPEC && s.diff_fn == VP_DF_CLAMP) diff = fmax(0, ndl);
                sum += attn * diff * l.color[k];
                isum += (int)lround(fmin(fmax(attn * diff * l.color[k], -1e6), 1e6));
            }
            isum = isum < 0 ? 0 : isum > 255 ? 255 : isum;
            e.col[ch][k] = clamp01(sum / 255.0) * mat / 255.0;
            e.col8[ch][k] = mat * (isum + (isum >> 7)) >> 8;
        }
    }
}

static void expect_coord(const Scene& sc, const Vertex& v, int n, const D3 P, const D3 raw_n, const Expect& e, double out[3]) {
    const VpGenState* g = &sc.s.gen[n];
    if (g->type >= VP_TG_BUMP0 && g->type <= VP_TG_BUMP7) n = g->src - VP_TG_TEXCOORD0, g = &sc.s.gen[n];
    if (g->type == VP_TG_SRTG) {
        out[0] = e.col[g->src - VP_TG_COLOR0][0], out[1] = e.col[g->src - VP_TG_COLOR0][1], out[2] = 1;
        return;
    }
    double s[4] = {0, 0, 1, 1}, r[3];
    const uint32_t has = sc.s.attrs;
    const float scale = ldexpf(1, -sc.pos_frac);
    if (g->src == VP_TG_POS) for (int i = 0; i < 3; i++) s[i] = v.pos[i] * scale;
    else if (g->src == VP_TG_NRM && has & (GXB_GX_NRM | GXB_GX_NBT)) for (int i = 0; i < 3; i++) s[i] = v.nrm[i];
    else if (g->src == VP_TG_BINRM && has & GXB_GX_NBT) for (int i = 0; i < 3; i++) s[i] = v.bin[i];
    else if (g->src == VP_TG_TANGENT && has & GXB_GX_NBT) for (int i = 0; i < 3; i++) s[i] = v.tan[i];
    else if (g->src >= VP_TG_TEX0 && has & GXB_GX_TEX(g->src - 4))
        for (int i = 0; i < 2; i++) s[i] = ldexp(v.tex[g->src - 4][i], -sc.tex_frac[g->src - 4]);
    if (g->per_vertex && g->src == VP_TG_POS) memcpy(r, P, sizeof r);
    else if (g->per_vertex && g->src == VP_TG_NRM && has & (GXB_GX_NRM | GXB_GX_NBT)) memcpy(r, raw_n, sizeof r);
    else if (g->per_vertex && has & GXB_GX_NBT)
        for (int i = 0; i < 3; i++) {
            r[i] = 0;
            for (int j = 0; j < 3; j++) r[i] += sc.nrm_mtx[v.mtx][i][j] * s[j];
        }
    else
        for (int i = 0; i < 3; i++) {
            r[i] = 0;
            for (int j = 0; j < 4; j++) r[i] += (g->identity ? (i == j) : sc.tex_mtx[n][i][j]) * s[j];
        }
    if (g->type == VP_TG_MTX2x4) r[2] = 1;
    if (g->normalize) {
        const double len = sqrt(dot3(r, r));
        for (double& x : r) x /= len;
    }
    for (int i = 0; i < 3; i++)
        out[i] = g->has_post ? sc.post_mtx[n][i][0] * r[0] + sc.post_mtx[n][i][1] * r[1] + sc.post_mtx[n][i][2] * r[2] +
                                   sc.post_mtx[n][i][3]
                             : r[i];
}

/* a fog register: a float with 11 bits after the leading one */
static double reg11(double x) {
    int e;
    const double m = frexp(x, &e);
    return ldexp(trunc(m * 4096) / 4096, e);
}
/* GXSetFog's registers and the per-pixel integer steps, at the vertex's depth */
static double expect_fog(const Scene& sc, double depth) {
    const float s = sc.fog[0], e = sc.fog[1], n = sc.fog[2], f = sc.fog[3];
    const int kind = sc.s.fog_type & 7;
    double ze, C;
    if (sc.s.fog_type & 8) {
        ze = reg11((f - n) / (e - s)) * depth, C = reg11((s - n) / (e - s));
    } else {
        double B = f / (double)(f - n);
        const double A = f * (double)n / ((f - n) * (double)(e - s));
        int shift = 1;
        while (B > 1) B /= 2, shift++;
        while (B < 0.5) B *= 2, shift--;
        const double mag = floor(B * 8388638.0), zs = floor(depth * 16777215.0);
        ze = reg11(A / ldexp(1, shift)) * 16777216.0 / (mag - floor(ldexp(zs, -shift)));
        C = reg11(s / (double)(e - s));
    }
    double x = clamp01(ze - C);
    if (kind >= 6) x = 1 - x;
    if (kind == 5 || kind == 7) x *= x;
    return kind < 4 ? x : kind < 6 ? 1 - exp2(-8 * x) : exp2(-8 * x);
}

static void expect(const Scene& sc, const Vertex& v, uint8_t keep, Expect& e) {
    memset(&e, 0, sizeof e);
    const double scale = ldexp(1, -sc.pos_frac);
    D3 P = {}, raw = {}, N, at;
    for (int i = 0; i < 3; i++) at[i] = v.pos[i] * scale + (sc.s.shell ? v.shell[i] / 32767.0 * (v.shell[3] ? 1 : sc.shell_length) : 0);
    const bool direct = sc.s.xform == VPX_DIRECT;
    for (int i = 0; i < 3; i++) {
        P[i] = direct ? at[i] : sc.pos_mtx[v.mtx][i][3];
        raw[i] = direct ? v.nrm[i] : 0;
        for (int j = 0; j < 3 && !direct; j++)
            P[i] += sc.pos_mtx[v.mtx][i][j] * at[j], raw[i] += sc.nrm_mtx[v.mtx][i][j] * (double)v.nrm[j];
    }
    const double len = sqrt(dot3(raw, raw));
    for (int i = 0; i < 3; i++) N[i] = raw[i] / len;
    if (!(sc.s.attrs & (GXB_GX_NRM | GXB_GX_NBT))) N[0] = N[1] = 0, N[2] = 1;
    double clip[4];
    for (int i = 0; i < 4; i++) clip[i] = sc.proj[i][0] * P[0] + sc.proj[i][1] * P[1] + sc.proj[i][2] * P[2] + sc.proj[i][3];
    e.w = clip[3];
    e.x = sc.view[0] + sc.view[2] * 0.5 * (1 + clip[0] / e.w);
    e.y = sc.view[1] + sc.view[3] * 0.5 * (1 - clip[1] / e.w);
    e.z = sc.view[5] + ((double)sc.view[5] - sc.view[4]) * clip[2] / e.w;
    expect_colors(sc, v, P, N, keep, e);
    if (sc.s.fog_type & 7) e.fog = expect_fog(sc, e.z);
    for (int u = 0; u < sc.s.ncoords; u++) expect_coord(sc, v, sc.s.coord[u], P, raw, e, e.tex[u]);
}

/* ====================================================================== one state, some vertices */

struct Stats {
    long states, vertices, lit, dropped, over, approx, insns, longest, edges, clipped, flat_fog, fogged;
    double xy, z, z_used, col, tex, lin, exp, w;
    long col8[4];   /* outputs 0, 1, 2 and more than 2 steps of 255 from GX's integer result */
};

static VpWork work;

static void load_constants(Machine& m, Scene& sc, const VpKey& k, const VpUnits& un) {
    for (auto& r : m.c)
        for (float& f : r) f = NAN;
    vp_put_proj(m.c, sc.proj, sc.view[0], sc.view[1], sc.view[2], sc.view[3], sc.view[4], sc.view[5], ZMAX);
    vp_put_k(m.c, sc.pos_frac, sc.point_size);
    if (sc.s.shell) vp_put_shell(m.c, sc.shell_length);
    if (k.even) vp_put_size(m.c, 3, 5);
    for (int i = 0; i < 2; i++) vp_put_color(m.c, VPC_CHAN + i * 2, sc.mat[i]), vp_put_color(m.c, VPC_CHAN + i * 2 + 1, sc.amb[i]);
    for (int i = 0; i < 8; i++) vp_put_light(m.c, i, sc.light[i]);
    if (sc.s.fog_type & 7)
        vp_put_fog(m.c, sc.s.fog_type, sc.fog[0], sc.fog[1], sc.fog[2], sc.fog[3], ZMAX, sc.zfar);
    for (int u = 0; u < k.nunits; u++) {
        const int n = un.gen[u];
        const VpGenState& g = sc.s.gen[n];
        static const float unity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
        float mtx[3][4];
        memcpy(mtx, g.identity ? unity : sc.tex_mtx[n], sizeof mtx);
        if (g.type == VP_TG_MTX2x4) mtx[2][0] = mtx[2][1] = mtx[2][2] = 0, mtx[2][3] = 1;
        const bool tex = g.src >= VP_TG_TEX0 && g.src <= VP_TG_TEX7;
        vp_put_unit(m.c, u, k.unit[u], mtx, g.has_post ? sc.post_mtx[n] : nullptr,
                    ldexpf(1, tex ? -sc.tex_frac[g.src - 4] : g.src == VP_TG_POS ? -sc.pos_frac : 0));
    }
    for (int i = 0; i < sc.mtx_count; i++) {
        memcpy(m.c[VPC_POS + i * 3], sc.pos_mtx[i], 48);
        for (int r = 0; r < 3; r++) memcpy(m.c[VPC_NRM + i * 3 + r], sc.nrm_mtx[i][r], 12);
    }
}

static void load_vertex(Machine& m, const Scene& sc, const Vertex& v) {
    for (auto& r : m.v)
        for (float& f : r) f = NAN;
    const uint32_t has = sc.s.attrs;
    memcpy(m.v[GXB_SLOT_POS], v.pos, 12);
    m.v[GXB_SLOT_POS][3] = has & GXB_GX_PNMTXIDX ? (float)(v.mtx * 3) : sc.s.pos_scaled ? 0.0f : 1.0f;
    if (sc.s.shell) memcpy(m.v[GXB_SLOT_SHELL], v.shell, 16);
    auto three = [&](int slot, const float* p) { memcpy(m.v[slot], p, 12), m.v[slot][3] = 1; };
    if (has & (GXB_GX_NRM | GXB_GX_NBT)) three(GXB_SLOT_NRM, v.nrm);
    if (has & GXB_GX_NBT) three(GXB_SLOT_BINRM, v.bin), three(GXB_SLOT_TAN, v.tan);
    for (int i = 0; i < 2; i++)
        if (has & GXB_GX_CLR(i))
            for (int k = 0; k < 4; k++) m.v[GXB_SLOT_COL0 + i][k] = v.col[i][k] / 255.0f;
    for (int i = 0; i < 8; i++)
        if (has & GXB_GX_TEX(i)) m.v[GXB_SLOT_TEX(i)][0] = v.tex[i][0], m.v[GXB_SLOT_TEX(i)][1] = v.tex[i][1],
                                 m.v[GXB_SLOT_TEX(i)][2] = 0, m.v[GXB_SLOT_TEX(i)][3] = 1;
}

/* error limits, in the units printed at the end */
static const double MAX_XY = 1.0 / 64, MAX_Z = 1e-6, MAX_Z_VIEW = 1e-3,
                    MAX_COL = 0.05 / 255, MAX_TEX = 1.0 / 16384, MAX_LIN = 0.5 / 255, MAX_EXP = 1.0 / 255;

static void note(double& worst, double e) {
    if (!(e <= worst)) worst = e;
}

static int check_scene(Scene& sc, int vertices, Stats& st, const char* what) {
    static VpProgram p;
    static Machine m;
    VpKey k;
    VpUnits un;
    set_light_bits(sc);
    if (sc.s.fog_type & 7) {
        static float c[192][4];
        vp_put_proj(c, sc.proj, sc.view[0], sc.view[1], sc.view[2], sc.view[3], sc.view[4], sc.view[5], ZMAX);
        sc.s.fog_flat = (uint8_t)vp_put_fog(c, sc.s.fog_type, sc.fog[0], sc.fog[1], sc.fog[2], sc.fog[3], ZMAX, sc.zfar);
        st.fogged++, st.flat_fog += sc.s.fog_flat;
    }
    const VpError e1 = vp_resolve(sc.s, &k, &un), e2 = vp_generate(k, &p, &work);
    CHECK(!e1 && !e2, "%s: errors %d %d", what, e1, e2);
    st.states++, st.insns += p.n, st.dropped += p.lights_dropped != 0, st.approx += un.approx != 0;
    if (p.n > st.longest) st.longest = p.n;
    if (p.n > 136) st.over++;
    load_constants(m, sc, k, un);
    for (int i = 0; i < vertices; i++) {
        Vertex v;
        Expect e;
        random_vertex(sc, v);
        load_vertex(m, sc, v);
        expect(sc, v, (uint8_t)~p.lights_dropped, e);
        float first[16][4];
        for (int order = 0; order < 2; order++) {
            run(m, p, order);
            CHECK(!m.bad, "%s, state %ld: %s", what, st.states, m.bad);
            if (order) CHECK(!memcmp(first, m.o, sizeof first), "%s, state %ld: pairs depend on their order", what, st.states);
            memcpy(first, m.o, sizeof first);
        }
        for (int r = 0; r < 6; r++) {
            uint32_t reported = p.reads[r], palette = 0;
            for (int b = 0; b < 32; b++)
                if (k.xform == VPM_PALETTE && r * 32 + b >= VPC_POS) palette |= 1u << b;
            CHECK((reported & ~palette) == m.reads[r], "%s, state %ld: reads[%d] %x, really %x", what, st.states, r, reported, m.reads[r]);
        }
        st.vertices++;
        uint32_t want = 1;
        for (int c = 0; c < 2; c++) want |= (sc.s.colors >> c & 1u) << (3 + c);
        if (sc.s.fog_type & 7) want |= 1 << 5;
        if (sc.s.point) want |= 1 << 6;
        for (int u = 0; u < sc.s.ncoords; u++) want |= 1u << (9 + u);
        uint32_t got = 0;
        for (int o = 0; o < 16; o++) {
            got |= (uint32_t)(m.wrote[o] != 0) << o;
            CHECK(!m.wrote[o] || m.wrote[o] == (o == 5 || o == 6 ? 1 : 15), "%s: part of output %d", what, o);
            for (int c = 0; c < 4; c++)
                CHECK(!(m.wrote[o] >> c & 1) || isfinite(m.o[o][c]), "%s, state %ld: output %d.%d is %g", what, st.states, o, c, m.o[o][c]);
        }
        CHECK(got == want, "%s: outputs %x, wanted %x", what, got, want);

        /* In front of the near plane, where the divide magnifies any rounding,
         * nothing is drawn. Far off the screen the error may grow with the distance */
        if (sc.proj[3][2] != 0 && e.w < sc.znear) {
            st.clipped++;
            continue;
        }
        /* The unit whose s / q has to be even on the screen takes w along */
        double by = 1;
        bool behind = false;
        if (k.even) {
            const double q = e.tex[k.even - 1][2];
            if (fabs(q) < 0.02) continue;
            by = fabs(q), behind = q < 0;
        }
        const double off = fmax(1, fmax(fabs(e.x), fabs(e.y)) / 1024);
        const double ex = fmax(fabs(m.o[0][0] - e.x), fabs(m.o[0][1] - e.y)) / off, ez = fabs(m.o[0][2] / ZMAX - e.z);
        /* Close to the near plane a depth step is a tiny distance, less than a float
         * can hold for a position thousands of units from its origin. So the limit is
         * a depth, plus what a view distance off by MAX_Z_VIEW units does to it */
        const double lim_z = MAX_Z + (sc.proj[3][2] != 0 ? MAX_Z_VIEW * sc.znear / (e.w * e.w) : 0);
        note(st.xy, ex), note(st.z, ez), note(st.z_used, ez / lim_z), note(st.w, fabs(m.o[0][3] * by / e.w - 1));
        CHECK(ex <= MAX_XY && ez <= lim_z && fabs(m.o[0][3] * by / e.w - 1) < 1e-5, "%s, state %ld: position off by %g px, %g depth", what,
              st.states, ex, ez);
        if (sc.s.point) {
            const double size = sc.s.point == VPP_WORLD ? sc.point_size / e.w : sc.point_size;
            CHECK(fabs(m.o[6][0] - size) <= 1e-5 * fabs(size), "%s: point size", what);
        }
        if (e.near_edge) {
            st.edges++;
            continue;
        }
        for (int c = 0; c < 2; c++) {
            if (!(sc.s.colors >> c & 1)) continue;
            for (int j = 0; j < 4; j++) {
                const double want_c = c < sc.s.nchans ? e.col[c][j] : 0, out = clamp01(m.o[3 + c][j]);
                note(st.col, fabs(out - want_c));
                CHECK(fabs(out - want_c) <= MAX_COL, "%s, state %ld: color %d.%d is %g, wanted %g", what, st.states, c, j, out, want_c);
                const long steps = labs(lround(out * 255) - (c < sc.s.nchans ? e.col8[c][j] : 0));
                st.col8[steps > 3 ? 3 : steps]++;
            }
        }
        if (sc.s.fog_type & 7) {
            const double ef = fabs(clamp01(m.o[5][0]) - e.fog);
            const bool curve = (sc.s.fog_type & 7) >= 4;
            note(curve ? st.exp : st.lin, ef);
            CHECK(ef <= (curve ? MAX_EXP : MAX_LIN), "%s, state %ld: fog type %d flat %d is %g, wanted %g", what, st.states, sc.s.fog_type, sc.s.fog_flat, m.o[5][0], e.fog);
        }
        for (int u = 0; u < sc.s.ncoords; u++) {
            const float* o = m.o[9 + u];
            const double q = e.tex[u][2];
            if (fabs(q) < 0.02) continue;   /* nothing sensible to sample */
            for (int j = 0; j < 2; j++) {
                const double want_t = behind && u + 1 == k.even ? e.tex[u][j] / -q + (j ? 5 : 3) : e.tex[u][j] / q, err = fabs(o[j] / (double)o[3] - want_t) / fmax(1, fabs(want_t));
                note(st.tex, err);
                CHECK(err <= MAX_TEX, "%s, state %ld: unit %d is %g, wanted %g", what, st.states, u, o[j] / o[3], want_t);
            }
            if (sc.s.divide >> u & 1) CHECK(o[3] == 1.0f, "%s: divided, but q is %g", what, o[3]);
        }
    }
    return p.n;
}

/* ====================================================================== */

static void test_encoder() {
    /* the words Prime-X's encoder gives for these instructions; its own test
     * holds that encoder to nv2a-vsh, bit for bit */
    static const uint32_t gold[][3] = {
#include "golden.inc"
    };
    using namespace vp;
    Src rel = C(96);
    rel.rel = 1;
    const Src n = {};
    const Insn in[] = {
        {MAC_ARL, 0, {V(1).s(XXXX), n, n}, 0, 0, 0, 0, 0, 0},
        {MAC_DP4, 0, {V(0), rel, n}, 0, MX, 0, 0, 0, 0},
        {MAC_DP4, 0, {R(3), C(4), n}, 0, 0, 0, O_POS, MXYZW, 0},
        {MAC_MOV, 0, {-R(2).s(swz(2, 1, 0, 3)), n, n}, 5, MXYZ, 0, 0, 0, 0},
        {MAC_MUL, 0, {R(1), R(3).s(XXXX), n}, 1, MXYZ, 0, 0, 0, 0},
        {MAC_ADD, 0, {C(70), n, -R(0)}, 4, MXYZ, 0, 0, 0, 0},
        {MAC_MAD, 0, {R(5).s(ZZZZ), C(72), R(6)}, 6, MXYZW, 0, 0, 0, 0},
        {0, ILU_RSQ, {n, n, R(5).s(XXXX)}, 5, MY, 0, 0, 0, 0},
        {0, ILU_RCP, {n, n, R(2).s(WWWW)}, 3, MX, 0, 0, 0, 0},
        {MAC_MAX, 0, {R(5), C(4).s(XXXX), n}, 5, MZ, 0, 0, 0, 0},
        {MAC_MIN, 0, {R(6), C(4).s(YYYY), n}, 0, 0, 0, O_D0, MXYZW, 0},
        {MAC_SGE, 0, {R(5).s(ZZZZ), C(4).s(XXXX), n}, 5, MW, 0, 0, 0, 0},
        {MAC_DP3, 0, {V(10), C(111), n}, 0, 0, 0, O_T0 + 1, MX, 0},
        {MAC_MOV, 0, {C(4).s(swz(0, 0, 0, 1)), n, n}, 0, 0, 0, O_T0 + 2, MZW, 0},
        {0, ILU_RCP, {n, n, R(11).s(YYYY)}, 0, 0, 0, O_FOG, MX, 1},
        {0, ILU_EXP, {n, n, R(3).s(YYYY)}, 3, MZ, 0, 0, 0, 0},
        {MAC_MAD, 0, {R(3).s(ZZZZ), C(136).s(ZZZZ), C(136).s(YYYY)}, 0, 0, 0, O_FOG, MX, 0},
        {MAC_MUL, ILU_RSQ, {R(0), C(4).s(XXXX), R(3).s(XXXX)}, 2, MXYZ, MY, 0, 0, 0},
        {MAC_DP4, ILU_RCP, {R(0), C(3), R(2).s(WWWW)}, 0, 0, MX, O_POS, MW, 0},
        {MAC_MOV, ILU_RCP, {R(3), n, R(2).s(WWWW)}, 5, MX, 0, O_FOG, MX, 1},
        {MAC_DP4, 0, {R(0), C(3), n}, 2, MW, 0, O_POS, MW, 0},
        {MAC_MUL, ILU_MOV, {R(0), C(4).s(XXXX), C(4).s(XXXX)}, 2, MXYZ, MY, 0, 0, 0},
        {MAC_DP3, ILU_MOV, {R(1), R(1), C(4).s(swz(0, 0, 0, 1))}, 3, MX, 0, O_T0, MZW, 1},
    };
    static_assert(sizeof in / sizeof *in == sizeof gold / sizeof *gold, "golden words");
    for (size_t i = 0; i < sizeof in / sizeof *in; i++) {
        uint32_t w[4];
        encode(in[i], w);
        CHECK(!w[0] && !memcmp(w + 1, gold[i], 12), "encoder, instruction %d: %08X %08X %08X", (int)i, w[1], w[2], w[3]);
    }
    printf("ok    encoder: %d instructions against known words\n", (int)(sizeof in / sizeof *in));
}

static VpChanState lit(uint8_t mask, uint8_t attn, uint8_t diff = VP_DF_CLAMP) { return {1, 0, 0, mask, diff, attn}; }

struct Common {
    const char* name;
    int limit;   /* the count now; more is a regression */
    void (*set)(Scene&);
};

static void skinned(Scene& sc) {
    sc.s.attrs |= GXB_GX_PNMTXIDX | GXB_GX_NRM | GXB_GX_TEX(0) | GXB_GX_TEX(1);
    sc.s.pos_scaled = 1, sc.pos_frac = 6, sc.tex_frac[0] = sc.tex_frac[1] = 12;
}
static void lights(Scene& sc, uint8_t mask, uint8_t attn, bool alpha_too) {
    sc.s.chan[0] = lit(mask, attn);
    if (alpha_too) sc.s.chan[2] = lit(mask, attn);
    if (attn == VP_AF_SPOT)   /* every curve in use */
        for (int i = 0; i < 8; i++) {
            VpLight& l = sc.light[i];
            for (int j = 0; j < 3; j++) l.pos[j] = rf(-500, 500) - (j == 2 ? 1500 : 0);
            const float a[3] = {-0.3f, 0.9f, 0.4f}, k[3] = {1, 0.001f, 0.00001f};
            memcpy(l.a, a, 12), memcpy(l.k, k, 12);
        }
}
static void coords(Scene& sc, int n) {
    sc.s.ncoords = (uint8_t)n;
    for (int i = 0; i < n; i++) sc.s.coord[i] = (uint8_t)i;
}
static void env_map(Scene& sc, int gen) {   /* J3D: the normal matrix per vertex, then the effect matrix */
    VpGenState& g = sc.s.gen[gen];
    g = {VP_TG_MTX3x4, VP_TG_NRM, 0, 1, 0, 1, VPQ_ONE, 0};
    const float m[3][4] = {{0.5f, 0, 0, 0.5f}, {0, -0.5f, 0, 0.5f}, {0, 0, 0, 1}};
    memcpy(sc.post_mtx[gen], m, sizeof m);
}

static void camera_fog(Scene& sc) {   /* fog with the camera's own near and far, as games set it */
    const float n = 100, f = 100000, fog[4] = {1000, 8000, n, f};
    sc.proj[2][2] = -n / (f - n), sc.proj[2][3] = -f * n / (f - n), sc.znear = n, sc.zfar = f;
    memcpy(sc.fog, fog, sizeof fog);
    sc.view[4] = 0, sc.view[5] = 1;
}

static const Common common[] = {
    {"unlit, 1 texture, one matrix, float position", 9, [](Scene& sc) {
        sc.s.attrs |= GXB_GX_TEX(0) | GXB_GX_CLR(0), sc.s.chan[0].mat_vtx = sc.s.chan[2].mat_vtx = 1, coords(sc, 1); }},
    {"unlit, 1 texture, skinned s16", 11, [](Scene& sc) {
        skinned(sc), sc.s.attrs |= GXB_GX_CLR(0), sc.s.chan[0].mat_vtx = sc.s.chan[2].mat_vtx = 1, coords(sc, 1); }},
    {"  same with a texture matrix", 12, [](Scene& sc) {
        skinned(sc), sc.s.attrs |= GXB_GX_CLR(0), sc.s.chan[0].mat_vtx = sc.s.chan[2].mat_vtx = 1, coords(sc, 1);
        sc.s.gen[0].identity = 0; }},
    {"  same with linear fog", 13, [](Scene& sc) {
        skinned(sc), sc.s.attrs |= GXB_GX_CLR(0), sc.s.chan[0].mat_vtx = sc.s.chan[2].mat_vtx = 1, coords(sc, 1);
        sc.s.gen[0].identity = 0, sc.s.fog_type = 2, camera_fog(sc); }},
    {"1 light, 1 texture, skinned s16", 25, [](Scene& sc) { skinned(sc), lights(sc, 1, VP_AF_NONE, false), coords(sc, 1); }},
    {"2 lights, 1 texture, skinned s16", 29, [](Scene& sc) { skinned(sc), lights(sc, 3, VP_AF_NONE, false), coords(sc, 1); }},
    {"3 lights, 2 textures, skinned s16", 34, [](Scene& sc) { skinned(sc), lights(sc, 7, VP_AF_NONE, false), coords(sc, 2); }},
    {"3 spot lights, 2 textures, skinned s16", 52, [](Scene& sc) { skinned(sc), lights(sc, 7, VP_AF_SPOT, false), coords(sc, 2); }},
    {"environment map, 2 lights, 2 textures", 31, [](Scene& sc) {
        skinned(sc), lights(sc, 3, VP_AF_NONE, false), env_map(sc, 1), coords(sc, 2); }},
    {"2 lights and a highlight on channel 1, 1 texture", 47, [](Scene& sc) {
        skinned(sc), lights(sc, 3, VP_AF_NONE, false), sc.s.nchans = 2, sc.s.colors = 3, coords(sc, 1);
        sc.s.chan[1] = lit(4, VP_AF_SPEC), rand_light(sc.light[2], true, 0); }},
    {"8 lights without curves, 4 texture matrices", 62, [](Scene& sc) {
        skinned(sc), sc.s.attrs |= GXB_GX_TEX(2) | GXB_GX_TEX(3), lights(sc, 0xFF, VP_AF_NONE, true), coords(sc, 4);
        for (auto& g : sc.s.gen) g.identity = 0; }},
    {"8 spot lights, 4 texture matrices, exp fog", 100, [](Scene& sc) {
        skinned(sc), sc.s.attrs |= GXB_GX_TEX(2) | GXB_GX_TEX(3), lights(sc, 0xFF, VP_AF_SPOT, true), coords(sc, 4);
        for (auto& g : sc.s.gen) g.identity = 0;
        sc.s.fog_type = 4, camera_fog(sc); }},
    {"8 spot lights and 8 highlights, 1 texture", 136, [](Scene& sc) {
        skinned(sc), lights(sc, 0xFF, VP_AF_SPOT, true), sc.s.nchans = 2, sc.s.colors = 3, coords(sc, 1);
        sc.s.chan[1] = sc.s.chan[3] = lit(0xFF, VP_AF_SPEC); }},
};

static void test_common() {
    printf("      instructions of common states:\n");
    for (const Common& c : common) {
        static Scene sc;
        Stats st = {};
        rng = 12345;
        defaults(sc);
        c.set(sc);
        const int n = check_scene(sc, 200, st, c.name);
        printf("      %4d  %s%s\n", n, c.name, st.dropped ? "  (lights dropped)" : "");
        CHECK(!c.limit || n <= c.limit, "%s: %d instructions, was %d", c.name, n, c.limit);
    }
}

static void test_random(int states) {
    static Scene sc;
    Stats st = {};
    rng = 0x47303447;
    for (int i = 0; i < states; i++) random_scene(sc), check_scene(sc, 4, st, "random");
    printf("%s  random: %ld states, %ld vertices, average %.1f instructions, longest %ld, over 136: %ld\n", failures ? "FAIL" : "ok  ",
           st.states, st.vertices, (double)st.insns / (double)st.states, st.longest, st.over);
    printf("      lights dropped to fit: %ld states; other approximations flagged: %ld; vertices not compared: %ld in front of the near "
           "plane, %ld on a highlight's edge\n", st.dropped, st.approx, st.clipped, st.edges);
    printf("      worst errors (limits): %.1e px (%.1e), depth %.1e (%.0f%% of limit), color %.1e (%.1e), texture %.1e (%.1e), linear fog %.1e (%.1e), "
           "curved fog %.1e (%.1e)\n", st.xy, MAX_XY, st.z, 100 * st.z_used, st.col, MAX_COL, st.tex, MAX_TEX, st.lin, MAX_LIN, st.exp, MAX_EXP);
    printf("      fog as one linear step: %ld of %ld\n", st.flat_fog, st.fogged);
    const double all = (double)(st.col8[0] + st.col8[1] + st.col8[2] + st.col8[3]);
    printf("      against GX's 8-bit steps: %.2f%% equal, %.2f%% off by 1, %.2f%% by 2, %.3f%% more\n", 100 * (double)st.col8[0] / all,
           100 * (double)st.col8[1] / all, 100 * (double)st.col8[2] / all, 100 * (double)st.col8[3] / all);
}

/* any bytes at all: an error or a sound program, never a crash or a silent
 * guess. Sound: right length, reads nothing unwritten, no wild rows */
static void test_garbage(int states) {
    static VpProgram p, again;
    static Machine m;
    long errors = 0, fine = 0;
    rng = 99;
    for (auto& r : m.c)
        for (float& f : r) f = rf(-2, 2);
    for (int i = 0; i < states; i++) {
        VpState s;
        VpKey k, k2;
        VpUnits un;
        for (size_t b = 0; b < sizeof s; b++) ((uint8_t*)&s)[b] = (uint8_t)rnd();
        if (i & 1) {   /* half of them near enough to get past the checks */
            s.attrs |= GXB_GX_POS, s.xform %= 3, s.nchans %= 3, s.fog_type &= 15, s.point %= 3, s.ncoords %= 5;
            for (auto& c : s.chan) c.attn_fn %= 3, c.diff_fn %= 3;
            for (auto& g : s.gen) g.type &= 1, g.src %= 12, g.post_q %= 3;
            for (auto& c : s.coord) c &= 7;
        }
        const VpError e = vp_resolve(s, &k, &un);
        (e ? errors : fine)++;
        CHECK(!(i & 1) || !e, "state refused: %d", e);
        CHECK(vp_key_ok(k), "garbage state %d: a key that a list of them would refuse", i);
        CHECK(vp_generate(k, &p, &work) == VP_OK, "generator failed");
        memset(&work, 0xA5, sizeof work);
        vp_resolve(s, &k2, &un);
        CHECK(!memcmp(&k, &k2, sizeof k) && vp_hash(k) == vp_hash(k2), "keys differ");
        vp_generate(k, &again, &work);
        CHECK(!memcmp(&p, &again, sizeof p), "programs differ");
        for (auto& r : m.v)
            for (float& f : r) f = rf(-2, 2);
        m.v[0][3] = (float)(below(16) * 3);
        run(m, p, false);
        CHECK(!m.bad, "garbage state %d: %s", i, m.bad);
        /* outputs may overflow with nonsense inputs, but NaN means an unwritten register */
        for (int o = 0; o < 16; o++)
            for (int c = 0; c < 4; c++) CHECK(!(m.wrote[o] >> c & 1) || !isnan(m.o[o][c]), "garbage state %d: NaN in output %d", i, o);
    }
    printf("%s  any bytes as state: %ld refused with an error, %ld made programs, all sound\n", failures ? "FAIL" : "ok  ", errors, fine);
}

/* keys from a damaged or old list: refused, or good for a program of some kind */
static void test_garbage_keys(int keys) {
    static VpProgram p;
    long passed = 0;
    rng = 41;
    for (int i = 0; i < keys; i++) {
        static Scene sc;
        VpKey k;
        VpUnits un;
        defaults(sc), coords(sc, below(5));
        if (i & 1) skinned(sc);
        lights(sc, (uint8_t)rnd(), (uint8_t)below(3), i & 2), sc.s.nchans = 2, sc.s.colors = 3;
        vp_resolve(sc.s, &k, &un);
        for (int n = 1 + below(4); n; n--) ((uint8_t*)&k)[below(sizeof k)] = (uint8_t)(i & 4 ? below(8) : rnd());
        if (!vp_key_ok(k)) continue;
        passed++;
        vp_generate(k, &p, &work);
        CHECK(p.n >= 1 && p.n <= VP_MAX_INSNS, "garbage key %d: %u instructions", i, (unsigned)p.n);
    }
    CHECK(passed > keys / 20, "only %ld keys passed", passed);
    printf("%s  damaged keys: %ld of %d made a program\n", failures ? "FAIL" : "ok  ", passed, keys);
}

static void test_keys() {
    static Scene a, b;
    VpKey ka, kb;
    VpUnits u;
    rng = 7;
    defaults(a), skinned(a), lights(a, 3, VP_AF_NONE, false), coords(a, 1), set_light_bits(a);
    b = a;
    vp_resolve(a.s, &ka, &u);
    auto same = [&](bool want, const char* what) {
        vp_resolve(b.s, &kb, &u);
        CHECK(!memcmp(&ka, &kb, sizeof ka) == want, "keys: %s", what);
        b = a;
    };
    b.s.chan[1] = lit(0xF, VP_AF_SPOT), same(true, "a channel that is off");
    b.s.gen[5].type = VP_TG_SRTG, same(true, "a coordinate this pass doesn't use");
    b.s.gen[3] = b.s.gen[0], b.s.coord[0] = 3, same(true, "the same work under another coordinate number");
    b.s.chan[0].attn_fn = VP_AF_SPOT, b.s.ang_one = b.s.dist_one = 3, same(true, "spot lights without curves");
    b.s.attrs |= GXB_GX_CLR(0), same(true, "a vertex color nobody reads");
    b.s.chan[0].light_mask = 1, same(false, "one light less");
    b.s.attrs &= ~GXB_GX_PNMTXIDX, same(false, "one matrix");
    b.s.pos_scaled = 0, same(false, "position scale");
    b.s.fog_type = 2, same(false, "fog");

    /* full-screen pass: position and coordinate as given */
    defaults(b);
    b.s.xform = VPX_SCREEN, b.s.attrs |= GXB_GX_TEX(0), b.s.nchans = 0, coords(b, 1);
    static VpProgram p;
    CHECK(!vp_resolve(b.s, &kb, &u) && !vp_generate(kb, &p, &work) && p.n <= 3, "screen pass: %d instructions", p.n);
    static Machine m;
    for (auto& r : m.v)
        for (float& f : r) f = NAN;
    for (int i = 0; i < 4; i++) m.v[0][i] = 10.0f + (float)i;
    m.v[9][0] = 3, m.v[9][1] = 5, m.v[9][2] = 0, m.v[9][3] = 1;
    vp_put_k(m.c, 0, 1), vp_put_unit(m.c, 0, kb.unit[0], nullptr, nullptr, 0.5f);
    run(m, p, false);
    CHECK(!m.bad && m.o[0][0] == 10 && m.o[0][3] == 13 && m.o[9][0] == 1.5f && m.o[9][1] == 2.5f && m.o[9][3] == 1, "screen pass");

    /* embossing falls back to the coordinate it shifts, and says so */
    defaults(b), skinned(b), coords(b, 1);
    b.s.coord[0] = 2, b.s.gen[2].type = VP_TG_BUMP0, b.s.gen[2].src = VP_TG_TEXCOORD0 + 1;
    CHECK(!vp_resolve(b.s, &kb, &u) && u.approx & VPA_EMBOSS && u.gen[0] == 1, "embossing");
    Stats st = {};
    check_scene(b, 50, st, "embossing");

    /* a vertex on the camera plane: finite, not NaN */
    defaults(b);
    VpState& s = b.s;
    s.xform = VPX_DIRECT;
    vp_resolve(s, &kb, &u), vp_generate(kb, &p, &work), load_constants(m, b, kb, u);
    Vertex v = {};
    v.pos[0] = v.pos[1] = 5;
    load_vertex(m, b, v), run(m, p, false);
    CHECK(!m.bad && isfinite(m.o[0][0]) && isfinite(m.o[0][1]) && isfinite(m.o[0][2]), "w = 0 gives %g %g %g", m.o[0][0], m.o[0][1], m.o[0][2]);
    printf("%s  keys, full-screen pass, embossing, w = 0\n", failures ? "FAIL" : "ok  ");
}

static void time_it() {
    static Scene sc;
    static VpProgram p;
    static VpKey keys[2000];
    VpUnits u;
    rng = 5;
    for (auto& k : keys) random_scene(sc), vp_resolve(sc.s, &k, &u);
    const auto t0 = std::chrono::steady_clock::now();
    for (const auto& k : keys) vp_generate(k, &p, &work);
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 2000;
    printf("      %.0f us a program on this machine (not a console figure)\n", us);
}

int main(int argc, char** argv) {
    const int scale = argc > 1 ? atoi(argv[1]) : 1;
    printf("      sizes: VpState %d, VpKey %d, VpProgram %d, VpWork %d (uses %d)\n", (int)sizeof(VpState), (int)sizeof(VpKey),
           (int)sizeof(VpProgram), (int)sizeof(VpWork), (int)sizeof(vp::Work));
    test_encoder();
    test_common();
    test_keys();
    test_random(50000 * scale);
    test_garbage(20000 * scale);
    test_garbage_keys(20000 * scale);
    time_it();
    if (failures) printf("FAIL: %d checks\n", failures);
    return failures != 0;
}

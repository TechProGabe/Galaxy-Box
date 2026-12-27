/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The reference: remembers what GX was asked for in GX's own terms, with no registers and no dirty bits, and works
 * out everything a draw needs from scratch. Slow and plain on purpose. It uses the TEV compiler (G01) and the vertex
 * program generator (G04), which have tests of their own; what is checked here is all that lies between the game's
 * calls and them, and between them and the push buffer. */
#ifndef GXB_TESTS_GX_REFERENCE_H
#define GXB_TESTS_GX_REFERENCE_H

#include <math.h>

#include "gx/tev/tev.h"
#include "gx/vp/vp.h"
#include "gxb/mesh.h"
#include "recorder.h"
#include "sdk/gx/gx_calls.h"

namespace ref {
using namespace gxb;
using gx::Target;
using gx::TexQuery;
using rec::DrawCall;
using rec::Nv;
using rec::fail;

struct Sampler { int ws = 0, wt = 0, min = 0, mag = 0; float lo = 0, hi = 0, bias = 0; };
struct Tex { const void* image = nullptr; int w = 1, h = 1; Sampler s; };
struct Env { int a = 15, b = 15, c = 15, d = 15, op = 0, bias = 0, scale = 0, clamp = 1, out = 0; };
struct StageRef { Env c, a; int coord = 255, map = 255, chan = 255, kc = 6, ka = 0, ras = 0, tex = 0; };
struct Gen { int type = 1, src = 4, mtx = 60, normalize = 0, post = 125; };
struct Attr { int mode = 0, cnt = 1, type = 4, frac = 0; };

struct State {
    StageRef st[16];
    int nstages = 1, swap[4][4] = {{0, 1, 2, 3}, {0, 0, 0, 3}, {1, 1, 1, 3}, {2, 2, 2, 3}};
    int16_t reg[4][4] = {};
    uint8_t konst[4][4] = {};
    int c0 = 7, r0 = 0, aop = 0, c1 = 7, r1 = 0;
    int bm = 0, bs = 4, bd = 5, lop = 0, color = 1, alpha = 1, dither = 1;
    int ztest = 1, zfunc = 3, zwrite = 1, pixel = 0;
    int fog = 0; float fs = 0, fe = 1, fn = 0.1f, ff = 1; GXColor fogc = {0, 0, 0, 0}; int range = 0;
    int cull = GX_CULL_BACK, sx = 0, sy = 0, sw = 640, sh = 480, box_x = 0, box_y = 0, line = 6, point = 6;
    float view[6] = {0, 0, 640, 480, 0, 1}, proj[4][4] = {}; int ortho = 1;
    int nchans = 0, ngens = 1;
    struct { int enable = 0, amb = 0, mat = 1, lights = 0, diff = 0, attn = 2; } chan[4];
    uint8_t mat[2][4] = {{255, 255, 255, 255}, {255, 255, 255, 255}}, amb[2][4] = {};
    VpLight light[8] = {};
    Gen gen[8];
    float pos[10][3][4] = {}, nrm[10][3][3] = {}, texm[10][3][4] = {}, post[20][3][4] = {};
    int cur = 0;
    Tex tex[8];
    int scale_on[8] = {}, scale_s[8] = {}, scale_t[8] = {};
    Attr attr[26];     /* by GXAttr; modes, and the one vertex format in use */
    int nbt = 0;       /* 0 none, 1 NRM, 2 NBT */
};

struct Vertex { float v[16][4]; bool on[16]; };
struct Tri { std::vector<Vertex> v; };

/* One draw: the state and the vertices as the game gave them */
struct Want {
    State s;
    Target target;
    int prim;
    uint32_t attrs, slots;
    std::vector<Vertex> v;
    bool list = false;      /* its fog went through GX's registers, which hold it less exactly */
};

inline const GxbTexture* record_of(const Tex& t) {
    const GxbTexture* r = (const GxbTexture*)t.image;
    if (r && r->magic == GXB_TEX_MAGIC) return r->rt_gpu_address ? r : nullptr;
    TexQuery q = {};
    q.image = t.image;
    return rec::machine->on_texture ? rec::machine->on_texture(q) : nullptr;
}

inline tev::State tev_state(const State& s) {
    tev::State t;
    memset(&t, 0, sizeof t);
    const bool alpha = s.pixel == GX_PF_RGBA6_Z24;
    t.nstages = (uint8_t)s.nstages;
    t.flags = (uint8_t)((s.fog & 7 ? tev::kFog : 0) | (s.ztest ? tev::kZTest : 0) | (s.zwrite ? tev::kZWrite : 0) |
                        (s.color ? tev::kColorWrite : 0) | (s.alpha && alpha ? tev::kAlphaWrite : 0));
    t.acomp = (uint8_t)(s.c0 | s.c1 << 4), t.alogic = (uint8_t)s.aop, t.aref0 = (uint8_t)s.r0, t.aref1 = (uint8_t)s.r1;
    int bs = s.bs, bd = s.bd;
    if (!alpha) {               /* the frame buffer's alpha reads as one */
        bs = bs == GX_BL_DSTALPHA ? GX_BL_ONE : bs == GX_BL_INVDSTALPHA ? GX_BL_ZERO : bs;
        bd = bd == GX_BL_DSTALPHA ? GX_BL_ONE : bd == GX_BL_INVDSTALPHA ? GX_BL_ZERO : bd;
    }
    t.blend = (uint8_t)s.bm, t.blend_fac = (uint8_t)(bs | bd << 4), t.zfunc = (uint8_t)s.zfunc, t.logic = (uint8_t)s.lop;
    for (int r = 0; r < 4; r++) {
        const auto cls = [&](int from, int to) {
            bool p = true, n = true;
            for (int i = from; i < to; i++) p = p && s.reg[r][i] >= 0 && s.reg[r][i] < 256, n = n && s.reg[r][i] <= 0 && s.reg[r][i] > -256;
            return p ? 0 : n ? 1 : 2;
        };
        t.reg[r] = (uint8_t)(cls(0, 3) | cls(3, 4) << 2);
    }
    for (int i = 0; i < s.nstages; i++) {
        const StageRef& a = s.st[i];
        tev::Stage& b = t.st[i];
        b.c_ab = (uint8_t)(a.c.a | a.c.b << 4), b.c_cd = (uint8_t)(a.c.c | a.c.d << 4);
        b.a_ab = (uint8_t)(a.a.a | a.a.b << 4), b.a_cd = (uint8_t)(a.a.c | a.a.d << 4);
        b.op = (uint8_t)(a.c.op | a.a.op << 4);
        const auto out = [](const Env& e) { return (uint8_t)((e.op < 8 ? e.bias | e.scale << 2 : 0) | e.clamp << 4 | e.out << 5); };
        b.c_out = out(a.c), b.a_out = out(a.a);
        b.kcsel = (uint8_t)a.kc, b.kasel = (uint8_t)a.ka;
        const auto pack = [&](int n) { return (uint8_t)(s.swap[n][0] | s.swap[n][1] << 2 | s.swap[n][2] << 4 | s.swap[n][3] << 6); };
        b.ras_swz = pack(a.ras), b.tex_swz = pack(a.tex);
        b.tex = tev::kNoTex;
        if (a.map < 8) {
            const GxbTexture* r = record_of(s.tex[a.map]);
            if (r) b.tex = (uint8_t)(a.map | (a.coord < 8 ? a.coord : 0) << 4);
            if (r && r->flags & GXB_TEX_ALPHA_FROM_BLUE) b.tex_swz = 0 | 1 << 2 | 2 << 4 | 2 << 6;
        }
        b.ras = (uint8_t)(a.chan >= 255 ? 6 : a.chan < 4 ? 4 + (a.chan & 1) : a.chan);
    }
    tev::canonicalize(&t);
    return t;
}

struct Scale { float s, t; };
inline Scale coord_scale(const State& s, int coord, int map) {
    const Tex& t = s.tex[map];
    Scale r = {1, 1};
    if (const GxbTexture* x = record_of(t)) {
        if (x->flags & GXB_TEX_LINEAR) r = {(float)x->src_width, (float)x->src_height};
        else if (x->flags & GXB_TEX_PADDED) r = {(float)x->src_width / x->width, (float)x->src_height / x->height};
    }
    if (s.scale_on[coord]) r.s *= (float)s.scale_s[coord] / t.w, r.t *= (float)s.scale_t[coord] / t.h;
    return r;
}

inline void near_enough(float want, float got, float scale, const char* what, long where, float most = 2e-4f) {
    if (want == got) return;
    if (!(fabsf(want - got) <= most * (scale > 1 ? scale : 1))) {
        printf("wanted %.9g, got %.9g\n", want, got);
        fail(what, where);
    }
}
inline void same_word(uint32_t want, uint32_t got, const char* what, long where) {
    if (want == got) return;
    printf("wanted %08x, got %08x\n", want, got);
    fail(what, where);
}

const uint8_t kTexRow[8] = {30, 33, 36, 39, 42, 45, 48, 51};

/* The whole of one pass: does the NV2A hold what this state needs? */
inline void check_pass(const Want& w, const tev::Program& prog, const tev::Pass& p, const Nv& nv, uint64_t* sum) {
    const State& s = w.s;
    const auto mix = [&](uint32_t v) { *sum = (*sum ^ v) * 0x100000001B3ull; };
    const auto want = [&](unsigned m, uint32_t v, const char* what) { same_word(v, nv.at(m), what, m), mix(v); };
#define WANT(m, v) want(m, v, #m)
    (void)prog;
    /* tests and blending */
    WANT(0x0300, p.afunc != 7);
    if (p.afunc != 7) WANT(0x033C, 0x200u + p.afunc), WANT(0x0340, p.aref);
    WANT(0x030C, !!(p.flags & tev::kZTest));
    if (p.flags & tev::kZTest) WANT(0x0354, 0x200u + p.zfunc);
    WANT(0x035C, !!(p.flags & tev::kZWrite));
    WANT(0x0358, (p.flags & tev::kColorWrite ? 0x10101u : 0) | (p.flags & tev::kAlphaWrite ? 1u << 24 : 0));
    const bool blend = p.blend == tev::kBlendBlend || p.blend == tev::kBlendSubtract;
    WANT(0x0304, blend);
    static const uint32_t sf[8] = {0, 1, 0x306, 0x307, 0x302, 0x303, 0x304, 0x305}, df[8] = {0, 1, 0x300, 0x301, 0x302, 0x303, 0x304, 0x305};
    if (p.blend == tev::kBlendBlend) WANT(0x0344, sf[p.blend_fac & 15]), WANT(0x0348, df[p.blend_fac >> 4]), WANT(0x0350, 0x8006);
    if (p.blend == tev::kBlendSubtract) WANT(0x0344, 1), WANT(0x0348, 1), WANT(0x0350, 0x800B);
    WANT(0x17BC, p.blend == tev::kBlendLogic);
    if (p.blend == tev::kBlendLogic) WANT(0x17C0, 0x1500u + (uint32_t)s.lop);
    /* fixed setup */
    WANT(0x0314, 0), WANT(0x03B8, 1), WANT(0x0294, 0x20001), WANT(0x029C, 0x2601), WANT(0x03A0, 0x900), WANT(0x1E94, 6);
    WANT(0x1D78, 0x10);
    /* rasterizer */
    WANT(0x0308, s.cull != GX_CULL_NONE);
    if (s.cull) WANT(0x039C, s.cull == GX_CULL_FRONT ? 0x404u : s.cull == GX_CULL_BACK ? 0x405u : 0x408u);
    const Target& t = w.target;
    const auto edge = [](float v, int most) { v = floorf(v + 0.5f); return v < 0 ? 0 : v > most ? most : (int)v; };
    const int l = edge(t.x + (s.sx - s.box_x) * t.sx, t.width), r = edge(t.x + (s.sx + s.sw - s.box_x) * t.sx, t.width);
    const int top = edge(t.y + (s.sy - s.box_y) * t.sy, t.height), bottom = edge(t.y + (s.sy + s.sh - s.box_y) * t.sy, t.height);
    for (unsigned i = 0; i < 8; i++) {
        WANT(0x02C0 + i * 4, (uint32_t)l | (uint32_t)(r - 1) << 16);
        WANT(0x02E0 + i * 4, (uint32_t)top | (uint32_t)(bottom - 1) << 16);
    }
    if (w.prim >= GX_LINES) WANT(0x0380, (uint32_t)((s.line * 8 + 3) / 6)), WANT(0x043C, (uint32_t)((s.point * 8 + 3) / 6));
    WANT(0x0310, (uint32_t)(t.dither && s.dither));
    /* combiners */
    for (unsigned i = 0; i < p.ncombiners; i++) {
        WANT(0x0260 + i * 4, p.alpha_icw[i]), WANT(0x0AC0 + i * 4, p.color_icw[i]);
        WANT(0x0AA0 + i * 4, p.alpha_ocw[i]), WANT(0x1E40 + i * 4, p.color_ocw[i]);
    }
    WANT(0x1E60, p.control);
    uint32_t cw0 = p.cw0, cw1 = p.cw1;
    const bool fog = s.fog & 7;
    if (fog) tev::fog_words(p, &cw0, &cw1);
    WANT(0x0288, cw0), WANT(0x028C, cw1), WANT(0x02A4, fog);
    if (fog) WANT(0x02A8, 0xFF000000u | (uint32_t)s.fogc.b << 16 | (uint32_t)s.fogc.g << 8 | s.fogc.r);
    const auto constant = [&](unsigned m, uint16_t rgb, uint16_t a) {
        if (!rgb && !a) return;
        uint8_t c[4] = {0, 0, 0, 0};
        if (rgb) tev::load_const(rgb, s.reg, s.konst, c);
        if (a) tev::load_const(a, s.reg, s.konst, c);
        WANT(m, (uint32_t)c[3] << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2]);
    };
    for (unsigned i = 0; i < p.ncombiners; i++) constant(0x0A60 + i * 4, p.cref[i][0], p.cref[i][1]), constant(0x0A80 + i * 4, p.cref[i][2], p.cref[i][3]);
    constant(0x1E20, p.fref[0], p.fref[1]), constant(0x1E24, p.fref[2], p.fref[3]);
    /* textures */
    uint32_t stages = 0;
    for (unsigned u = 0; u < 4; u++) {
        if (p.unit[u] == tev::kNoTex) { WANT(0x1B0C + u * 64, 0); continue; }
        const Tex& x = s.tex[p.unit[u] & 7];
        const GxbTexture* k = record_of(x);
        if (!k) fail("a pass uses a texture that isn't there", u);
        static const uint32_t wrap[3] = {3, 1, 2};
        const bool linear = k->flags & GXB_TEX_LINEAR, padded = k->flags & GXB_TEX_PADDED;
        const bool odd_s = linear || (padded && k->src_width != k->width), odd_t = linear || (padded && k->src_height != k->height);
        const int min = k->levels == 1 && x.s.min >= 2 ? (x.s.min & 1) + 1 : k->flags & GXB_TEX_MIPS_MADE ? 4 : x.s.min + 1;
        const auto lod = [&](float v) { const int n = (int)(v * 16) - k->dropped * 16; return (uint32_t)(n > 0 ? n : 0) * 16; };
        WANT(0x1B00 + u * 64, k->rt_gpu_address), WANT(0x1B04 + u * 64, k->nv_format);
        WANT(0x1B08 + u * 64, (odd_s ? 3 : wrap[x.s.ws]) | (odd_t ? 3 : wrap[x.s.wt]) << 8 | 3u << 16);
        WANT(0x1B0C + u * 64, 1u << 30 | lod(x.s.lo) << 18 | (k->flags & GXB_TEX_MIPS_MADE ? 0xFFFu : lod(x.s.hi)) << 6);
        WANT(0x1B14 + u * 64, ((uint32_t)((int)(x.s.bias * 32) * 8) & 0x1FFF) | 0x2000 | (uint32_t)min << 16 | (uint32_t)(x.s.mag + 1) << 24);
        /* its place depends on the ring's size, so it isn't in the sum */
        if (k->palette && nv.at(0x1B20 + u * 64) != rec::RING_GPU + (uint32_t)rec::machine->ring.size() - gx::kPaletteBytes + (k->palette - 1u) * 1024)
            fail("a font's palette", (long)u, (long)nv.at(0x1B20 + u * 64));
        if (k->flags & GXB_TEX_LINEAR) WANT(0x1B10 + u * 64, k->nv_control1), WANT(0x1B1C + u * 64, k->nv_image_rect);
        stages |= 1u << 5 * u;
    }
    WANT(0x1E70, stages);

    /* the vertex program */
    VpState vs = {};
    vs.attrs = w.attrs;
    vs.nchans = (uint8_t)s.nchans;
    vs.colors = p.ras_used & 3;
    for (int i = 0; i < 4; i++) {
        const auto& c = s.chan[i];
        vs.chan[i] = {(uint8_t)c.enable, (uint8_t)c.amb, (uint8_t)c.mat, (uint8_t)c.lights, (uint8_t)(c.attn == GX_AF_SPEC ? 0 : c.diff), (uint8_t)c.attn};
    }
    VpRow rows[192] = {};
    for (int i = 0; i < 8; i++) {
        const unsigned one = vp_put_light(rows, i, s.light[i]);
        vs.ang_one |= (uint8_t)((one & 1) << i), vs.dist_one |= (uint8_t)((one >> 1 & 1) << i);
    }
    static const float identity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    float m[8][3][4], q[8][3][4];
    for (int i = 0; i < 8; i++) {
        const Gen& g = s.gen[i];
        VpGenState& v = vs.gen[i];
        v.type = (uint8_t)g.type, v.src = (uint8_t)g.src, v.normalize = (uint8_t)g.normalize;
        v.identity = g.mtx == GX_IDENTITY, v.has_post = g.post != GX_PTIDENTITY;
        memcpy(m[i], g.mtx == GX_IDENTITY ? identity : g.mtx < 30 ? s.pos[g.mtx / 3] : s.texm[(g.mtx - 30) / 3], 48);
        memcpy(q[i], g.post == GX_PTIDENTITY ? identity : s.post[(g.post - 64) / 3], 48);
        if (g.type == GX_TG_MTX2x4) m[i][2][0] = m[i][2][1] = m[i][2][2] = 0, m[i][2][3] = 1;
        if (v.has_post) v.post_q = vp_post_q(q[i]);
        v.per_vertex = w.attrs >> (GX_VA_TEX0MTXIDX + i) & 1;
    }
    unsigned nunits = 0;
    Scale scale[4];
    for (unsigned u = 0; u < 4; u++) {
        if (p.unit[u] == tev::kNoTex) continue;
        nunits = u + 1;
        const int c = p.unit[u] >> 4 & 7;
        vs.coord[u] = (uint8_t)c;
        scale[u] = coord_scale(s, c, p.unit[u] & 7);
        if ((scale[u].s == 1 && scale[u].t == 1) || vs.gen[c].type == VP_TG_SRTG) { scale[u] = {1, 1}; continue; }
        if (vs.gen[c].has_post || vs.gen[c].normalize || vs.gen[c].per_vertex) vs.gen[c].has_post = 1;
        else vs.gen[c].identity = 0;
    }
    vs.ncoords = (uint8_t)nunits;
    const float zfar = s.proj[2][2] != 0 && s.proj[2][3] / s.proj[2][2] > 0 ? s.proj[2][3] / s.proj[2][2] : 1e30f;
    vp_put_proj(rows, s.proj, t.x + (s.view[0] - s.box_x) * t.sx, t.y + (s.view[1] - s.box_y) * t.sy, s.view[2] * t.sx, s.view[3] * t.sy,
                s.view[4], s.view[5], t.zmax);
    if (fog) vs.fog_type = (uint8_t)s.fog, vs.fog_flat = (uint8_t)vp_put_fog(rows, (unsigned)s.fog, s.fs, s.fe, s.fn, s.ff, t.zmax, zfar);
    vs.fog_range = fog && s.range;
    VpKey key;
    VpUnits units;
    vp_resolve(vs, &key, &units);
    static VpWork work;
    static VpProgram vp;
    vp_generate(key, &vp, &work);
    if (nv.start + vp.n > 136) fail("the program isn't in instruction memory", nv.start, vp.n);
    if (memcmp(nv.insn[nv.start], vp.words, vp.n * 16)) fail("another vertex program is in place", nv.start, vp.n);
    for (unsigned i = 0; i < vp.n * 4u; i++) mix(vp.words[i]);

    /* and every constant it reads */
    vp_put_k(rows, 0, 1);
    for (int c = 0; c < 2; c++) vp_put_color(rows, VPC_CHAN + c * 2, s.mat[c]), vp_put_color(rows, VPC_CHAN + c * 2 + 1, s.amb[c]);
    for (unsigned u = 0; u < nunits; u++) {
        if (p.unit[u] == tev::kNoTex) continue;
        const int c = units.gen[u];
        VpGenState g = vs.gen[c];
        float a[3][4], b[3][4];
        memcpy(a, m[c], 48), memcpy(b, q[c], 48);
        const bool own_post = s.gen[c].post != GX_PTIDENTITY, scaled = scale[u].s != 1 || scale[u].t != 1;
        const bool in_post = own_post || g.normalize || g.per_vertex;
        for (int i = 0; i < 4 && scaled; i++) (in_post ? b : a)[0][i] *= scale[u].s, (in_post ? b : a)[1][i] *= scale[u].t;
        vp_put_unit(rows, (int)u, key.unit[u], a, own_post || (scaled && in_post) ? b : nullptr, 1);
    }
    for (int i = 0; i < 10; i++)
        for (int j = 0; j < 3; j++) {
            const int from = w.attrs & 1 ? i : s.cur / 3;
            memcpy(rows[VPC_POS + i * 3 + j], s.pos[from][j], 16);
            memcpy(rows[VPC_NRM + i * 3 + j], s.nrm[from][j], 12);
            rows[VPC_NRM + i * 3 + j][3] = 0;
        }
    const auto row = [&](unsigned r) {
        float most = 0;
        for (int i = 0; i < 4; i++) most = fmaxf(most, fabsf(rows[r][i]));
        if (!nv.cset[r]) fail("constant was never sent", r);
        for (int i = 0; i < 4; i++) {
            near_enough(rows[r][i], nv.c[r][i], most, "constant", r * 10 + i, w.list && r >= VPC_FOG && r < VPC_FOG + 3 ? 0.02f : 2e-4f);
            uint32_t v;
            memcpy(&v, &nv.c[r][i], 4);
            mix(v);
        }
    };
    for (unsigned r = 0; r < 192; r++) {
        if (!(vp.reads[r / 32] >> (r & 31) & 1)) continue;
        const bool pos = r >= VPC_POS && r < VPC_POS + 3, nrm = r >= VPC_NRM && r < VPC_NRM + 3;
        if ((pos || nrm) && w.attrs & 1) {
            for (unsigned i = 0; i < 10; i++)
                if (w.slots >> i & 1) row(r + i * 3);
        } else {
            row(r);
        }
    }
#undef WANT
}

/* One vertex as the NV2A fetches it */
inline void check_vertex(const Vertex& v, const Nv& nv, uint32_t index, uint64_t* sum) {
    for (unsigned slot = 0; slot < 16; slot++) {
        const uint32_t f = nv.at(0x1760 + slot * 4), kind = f & 0xFF, stride = f >> 8;
        if ((kind != GXB_NV_OFF) != v.on[slot]) fail("vertex slot on or off", slot, kind);
        if (!v.on[slot]) continue;
        const unsigned n = kind >> 4;
        const uint8_t* const p = rec::machine->fetch(nv.at(0x1720 + slot * 4) + index * stride, n * ((kind & 15) == 4 ? 1 : 4));
        for (unsigned i = 0; i < n; i++) {
            float got;
            if (kind == GXB_NV_RGBA8) got = p[i];
            else if ((kind & 15) == 2) memcpy(&got, p + i * 4, 4);
            else { fail("vertex format", kind); return; }
            if (memcmp(&got, &v.v[slot][i], 4) && got != v.v[slot][i]) {
                printf("wanted %g, got %g\n", v.v[slot][i], got);
                fail("vertex data", slot, i);
            }
            uint32_t bits;
            memcpy(&bits, &got, 4);
            *sum = (*sum ^ bits) * 0x100000001B3ull;
        }
    }
}

/* Follows the machine's draws and ticks off the expected ones. */
struct Checker {
    std::deque<Want> want;
    std::vector<uint64_t> sums;      /* one per draw and pass: equal runs give equal lists */
    size_t pass = 0, prim = 0;       /* progress in the first */
    uint32_t checked = 0, joined = 0, passes = 0, by_one = 0;

    static int each(int gx) { return gx == GX_QUADS ? 4 : gx == GX_TRIANGLES ? 3 : gx == GX_LINES ? 2 : gx == GX_POINTS ? 1 : 0; }
    static int first(int gx) { return gx == GX_LINESTRIP ? 2 : each(gx) ? each(gx) : 3; }

    /* the vertices of primitive i, in GX's winding */
    static void corners(int gx, size_t i, std::vector<size_t>* out) {
        if (const int n = each(gx)) for (int k = 0; k < n; k++) out->push_back(i * n + k);
        else if (gx == GX_LINESTRIP) *out = {i, i + 1};
        else if (gx == GX_TRIANGLEFAN) *out = {0, i + 1, i + 2};
        else if (i & 1) *out = {i + 1, i, i + 2};
        else *out = {i, i + 1, i + 2};
    }
    static uint32_t nv_prim(int gx) {
        switch (gx) {
        case GX_QUADS: return 8;
        case GX_TRIANGLES: return 5;
        case GX_TRIANGLESTRIP: return 6;
        case GX_TRIANGLEFAN: return 7;
        case GX_LINES: return 2;
        case GX_LINESTRIP: return 4;
        }
        return 1;
    }

    void on_draw(const Nv& nv, const DrawCall& d) {
        size_t at = 0;
        bool more = false;
        while (at < d.index.size()) {
            if (want.empty()) fail("a draw nobody asked for", (long)d.prim, (long)d.index.size());
            const Want& w = want.front();
            const tev::State ts = tev_state(w.s);
            tev::Program prog;
            tev::compile(ts, &prog);
            const size_t n = each(w.prim) ? w.v.size() / each(w.prim) : w.v.size() - first(w.prim) + 1;
            const bool one = prog.npasses > 1 && prog.overlap && n > 1 && n <= 16;
            uint64_t sum = 0xCBF29CE484222325ull;
            check_pass(w, prog, prog.pass[pass], nv, &sum);
            if (one) {
                std::vector<size_t> c;
                corners(w.prim, prim, &c);
                const uint32_t kind = each(w.prim) ? nv_prim(w.prim) : w.prim == GX_LINESTRIP ? 2 : 5;
                if (d.prim != kind || d.index.size() != c.size()) fail("a single primitive", d.prim, (long)d.index.size());
                for (size_t k = 0; k < c.size(); k++) check_vertex(w.v[c[k]], nv, d.index[k], &sum);
                at = d.index.size();
            } else {
                if (d.prim != nv_prim(w.prim)) fail("primitive", d.prim, w.prim);
                const size_t count = each(w.prim) ? n * each(w.prim) : w.v.size();
                if (at + count > d.index.size()) fail("vertices are missing", (long)at, (long)count);
                for (size_t k = 0; k < count; k++) check_vertex(w.v[k], nv, d.index[at + k], &sum);
                at += count;
            }
            sums.push_back(sum);
            if (more) joined++;
            more = true;
            pass++, passes++;
            if (pass == prog.npasses) pass = 0, prim++;
            if (pass == 0 && (!one || prim == n)) prim = 0, checked++, want.pop_front();
            else if (at != d.index.size()) fail("draws of several passes were joined");
        }
    }
};

} /* namespace ref */
#endif

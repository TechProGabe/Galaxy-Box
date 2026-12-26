/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Random GX call sequences. Every step makes one call and tells the reference what it meant. */
#ifndef GXB_TESTS_GX_GENERATE_H
#define GXB_TESTS_GX_GENERATE_H

#include "reference.h"
#include "sdk/gx/hw.h"

namespace gen {
using namespace gxb;
using namespace gxb::gx;
using ref::State;
using ref::Vertex;
using ref::Want;

/* Memory as the game has it: one block, inside one 512 MB window as on the console */
struct Memory {
    std::vector<uint8_t> block;
    uint8_t *base, *at, *end;
    explicit Memory(size_t size) {
        for (;;) {
            block.assign(size + 4096, 0);
            base = (uint8_t*)(((uintptr_t)block.data() + 4095) & ~(uintptr_t)4095);
            end = block.data() + block.size();
            if ((uintptr_t)base >> 29 == (uintptr_t)(end - 1) >> 29) break;
            static std::vector<std::vector<uint8_t>> keep;     /* so the next one lands elsewhere */
            keep.push_back(std::move(block));
        }
        at = base;
    }
    void* take(size_t n) {
        void* const p = at;
        at += (n + 31) & ~(size_t)31;
        if (at > end) rec::fail("test memory is full");
        return p;
    }
};

struct Options {
    bool resend = false;       /* throw away everything known before every draw */
    bool simple_tev = false;   /* few different materials, so draws can join */
    bool flushes = true;       /* let the GPU go now and then */
};

struct Game {
    std::mt19937 rng;
    Memory& mem;
    ref::Checker& check;
    Options opt;
    State s;
    Target target = {0, 0, 1, 1, 640, 480, 16777215.0f, 0};
    std::vector<GxbTexture*> textures;
    std::vector<uint8_t*> plain;         /* images that aren't records */
    std::map<const void*, GxbTexture*> made;
    uint8_t* arrays[16];
    float (*matrices)[3][4];             /* for indexed loads */
    std::vector<Vertex> verts;
    bool in_list = false;
    std::vector<Want> listed;            /* draws recorded into the open list */

    unsigned r(unsigned n) { return n ? (unsigned)(rng() % n) : 0; }
    bool one_in(unsigned n) { return r(n) == 0; }
    float f(float lo, float hi) { return lo + (hi - lo) * (float)(rng() >> 8) * (1.0f / 16777216.0f); }
    GXColor color() { return GXColor{(u8)r(256), (u8)r(256), (u8)r(256), (u8)r(256)}; }

    Game(uint32_t seed, Memory& m, ref::Checker& c, Options o = {}) : rng(seed), mem(m), check(c), opt(o) {
        for (auto& a : arrays) a = (uint8_t*)mem.take(256 * 40);
        matrices = (float(*)[3][4])mem.take(16 * 64);
        for (int i = 0; i < 16; i++)
            for (int k = 0; k < 12; k++) matrices[i][k / 4][k % 4] = f(-2, 2);
        for (int i = 0; i < 24; i++) textures.push_back(texture(i));
        for (int i = 0; i < 6; i++) {
            plain.push_back((uint8_t*)mem.take(256));
            if (i) made[plain.back()] = textures[i];
        }
        rec::machine->on_texture = [this](const TexQuery& q) -> const GxbTexture* {
            const auto it = made.find(q.image);
            return it == made.end() ? nullptr : it->second;
        };
    }

    GxbTexture* texture(int i) {
        GxbTexture* t = (GxbTexture*)mem.take(64);
        *t = GxbTexture{};
        t->magic = GXB_TEX_MAGIC, t->version = GXB_TEX_VERSION;
        t->rt_gpu_address = 0x100000u + (uint32_t)i * 0x8000;
        t->levels = 1;
        t->src_width = t->width = (uint16_t)(8u << r(5)), t->src_height = t->height = (uint16_t)(8u << r(5));
        const unsigned kind = r(16);
        t->nv_format = 0x00010029u | kind << 8;
        if (kind == GXB_TEX_P8) t->palette = (uint8_t)(1 + i % 3);
        switch (i % 6) {
        case 1: t->levels = (uint8_t)(2 + r(3)), t->dropped = (uint8_t)r(2); break;
        case 2:
            t->flags = GXB_TEX_LINEAR, t->src_width = t->width = (uint16_t)(5 + r(200)), t->src_height = t->height = (uint16_t)(5 + r(200));
            t->nv_control1 = ((t->width * 4u + 63) & ~63u) << 16, t->nv_image_rect = (uint32_t)t->width << 16 | t->height;
            break;
        case 3: t->flags = GXB_TEX_PADDED, t->src_width = (uint16_t)(t->width - r(4)), t->src_height = (uint16_t)(t->height - r(4)); break;
        case 4: t->flags = GXB_TEX_ALPHA_FROM_BLUE; break;
        case 5: t->flags = GXB_TEX_MIPS_MADE, t->levels = 4; break;
        }
        return t;
    }

    /* ---- one state call ---- */

    void matrix(float m[3][4]) { for (int i = 0; i < 12; i++) m[i / 4][i % 4] = one_in(4) ? (float)r(3) - 1 : f(-3, 3); }

    void tev_env(int i, bool alpha) {
        ref::Env& e = alpha ? s.st[i].a : s.st[i].c;
        if (one_in(2)) {
            const int n = alpha ? 8 : 16;
            e.a = (int)r(n), e.b = (int)r(n), e.c = (int)r(n), e.d = (int)r(n);
            if (alpha) GXSetTevAlphaIn(i, e.a, e.b, e.c, e.d);
            else GXSetTevColorIn(i, e.a, e.b, e.c, e.d);
        } else {
            e.op = one_in(6) ? 8 + (int)r(8) : (int)r(2);
            e.bias = (int)r(3), e.scale = (int)r(4), e.clamp = !one_in(4), e.out = (int)r(4);
            if (alpha) GXSetTevAlphaOp(i, e.op, e.bias, e.scale, (GXBool)e.clamp, e.out);
            else GXSetTevColorOp(i, e.op, e.bias, e.scale, (GXBool)e.clamp, e.out);
        }
    }

    void tev_mode(int i, int mode) {
        GXSetTevOp(i, mode);
        const int c = i ? GX_CC_CPREV : GX_CC_RASC, a = i ? GX_CA_APREV : GX_CA_RASA, O = GX_CC_ZERO, o = GX_CA_ZERO;
        ref::Env& x = s.st[i].c;
        ref::Env& y = s.st[i].a;
        x = y = ref::Env{};
        const auto set = [](ref::Env& e, int p, int q, int u, int v) { e.a = p, e.b = q, e.c = u, e.d = v; };
        switch (mode) {
        case GX_MODULATE: set(x, O, GX_CC_TEXC, c, O), set(y, o, GX_CA_TEXA, a, o); break;
        case GX_DECAL: set(x, c, GX_CC_TEXC, GX_CC_TEXA, O), set(y, o, o, o, a); break;
        case GX_BLEND: set(x, c, GX_CC_ONE, GX_CC_TEXC, O), set(y, o, GX_CA_TEXA, a, o); break;
        case GX_REPLACE: set(x, O, O, O, GX_CC_TEXC), set(y, o, o, o, GX_CA_TEXA); break;
        case GX_PASSCLR: set(x, O, O, O, c), set(y, o, o, o, a); break;
        }
    }

    void tev_call() {
        const int i = (int)r((unsigned)s.nstages);
        ref::StageRef& t = s.st[i];
        switch (r(14)) {
        case 0: case 1: tev_env(i, false); break;
        case 2: case 3: tev_env(i, true); break;
        case 4: case 5: tev_mode(i, (int)r(5)); break;
        case 6: case 7:
            t.coord = one_in(5) ? 255 : (int)r(4);
            t.map = t.coord == 255 ? 255 : (int)r(4) + (one_in(8) ? GX_TEX_DISABLE : 0);
            t.chan = one_in(6) ? (one_in(2) ? GX_COLOR_ZERO : 255) : (int)r(6);
            GXSetTevOrder(i, t.coord, t.map, t.chan);
            break;
        case 8: s.nstages = one_in(3) ? 1 + (int)r(6) : 1 + (int)r(3), GXSetNumTevStages((u8)s.nstages); break;
        case 9: t.kc = one_in(2) ? (int)r(8) : 12 + (int)r(20), GXSetTevKColorSel(i, t.kc); break;
        case 10: t.ka = one_in(2) ? (int)r(8) : 16 + (int)r(16), GXSetTevKAlphaSel(i, t.ka); break;
        case 11: t.ras = (int)r(4), t.tex = (int)r(4), GXSetTevSwapMode(i, t.ras, t.tex); break;
        case 12: {
            const int n = 1 + (int)r(3);
            for (int& c : s.swap[n]) c = (int)r(4);
            GXSetTevSwapModeTable(n, s.swap[n][0], s.swap[n][1], s.swap[n][2], s.swap[n][3]);
            break;
        }
        case 13:
            s.c0 = (int)r(8), s.r0 = one_in(3) ? 0 : (int)r(256), s.aop = (int)r(4), s.c1 = (int)r(8), s.r1 = one_in(2) ? 255 : (int)r(256);
            if (one_in(2)) s.c0 = s.c1 = GX_ALWAYS, s.aop = 0;
            GXSetAlphaCompare(s.c0, (u8)s.r0, s.aop, s.c1, (u8)s.r1);
            break;
        }
    }

    void tev_colors() {
        const int n = (int)r(4);
        if (one_in(2)) {
            const GXColor c = color();
            const uint8_t v[4] = {c.r, c.g, c.b, c.a};
            memcpy(s.konst[n], v, 4);
            GXSetTevKColor(n, c);
        } else if (one_in(2)) {
            const GXColor c = color();
            s.reg[n][0] = c.r, s.reg[n][1] = c.g, s.reg[n][2] = c.b, s.reg[n][3] = c.a;
            GXSetTevColor(n, c);
        } else {
            for (int16_t& v : s.reg[n]) v = (int16_t)((int)r(2048) - 1024);
            GXSetTevColorS10(n, GXColorS10{s.reg[n][0], s.reg[n][1], s.reg[n][2], s.reg[n][3]});
        }
    }

    void texture_call() {
        const int n = (int)r(4);
        if (one_in(6)) {
            const int c = (int)r(4);
            /* the SDK keeps an enabled size until the coordinate's texture is next loaded, so always give one */
            s.scale_on[c] = 1, s.scale_s[c] = 1 + (int)r(512), s.scale_t[c] = 1 + (int)r(512);
            GXSetTexCoordScaleManually(c, 1, (u16)s.scale_s[c], (u16)s.scale_t[c]);
            return;
        }
        ref::Tex& t = s.tex[n];
        GXTexObj o;
        if (one_in(8)) {
            t.image = plain[r((unsigned)plain.size())];
            t.w = 1 + (int)r(64), t.h = 1 + (int)r(64);
        } else {
            GxbTexture* k = textures[r((unsigned)textures.size())];
            t.image = k, t.w = k->src_width, t.h = k->src_height;
        }
        t.s = ref::Sampler{};
        t.s.ws = (int)r(3), t.s.wt = (int)r(3);
        const bool mip = one_in(2);
        const bool ci = one_in(4);
        if (ci) GXInitTexObjCI(&o, (void*)t.image, (u16)t.w, (u16)t.h, GX_TF_C8, t.s.ws, t.s.wt, mip, r(16));
        else GXInitTexObj(&o, (void*)t.image, (u16)t.w, (u16)t.h, GX_TF_RGBA8, t.s.ws, t.s.wt, mip);
        t.s.mag = GX_LINEAR, t.s.min = !mip ? GX_LINEAR : ci ? GX_LIN_MIP_NEAR : GX_LIN_MIP_LIN;
        t.s.hi = mip ? floorf(log2f((float)(t.w > t.h ? t.w : t.h))) : 0;
        if (one_in(2)) {
            t.s.min = (int)r(6), t.s.mag = (int)r(2);
            t.s.lo = (float)r(16) / 8, t.s.hi = t.s.lo + (float)r(64) / 8, t.s.bias = (float)((int)r(256) - 128) / 32;
            GXInitTexObjLOD(&o, t.s.min, t.s.mag, t.s.lo, t.s.hi, t.s.bias, 0, 0, 0);
        }
        void* image;
        u16 w, h;
        GXTexFmt fmt;
        GXTexWrapMode ws, wt;
        GXBool m;
        GXGetTexObjAll(&o, &image, &w, &h, &fmt, &ws, &wt, &m);
        CHECK(image == t.image && w == t.w && h == t.h && ws == t.s.ws && wt == t.s.wt && m == mip);
        CHECK(fmt == (ci ? (int)GX_TF_C8 : (int)GX_TF_RGBA8));
        GXTexFilter min, mag;
        f32 lo, hi, bias;
        GXBool x, y;
        GXAnisotropy a;
        GXGetTexObjLODAll(&o, &min, &mag, &lo, &hi, &bias, &x, &y, &a);
        CHECK(min == t.s.min && mag == t.s.mag && lo == t.s.lo && hi == t.s.hi && bias == t.s.bias);
        GXLoadTexObj(&o, n);
        /* without a scale by hand the SDK gives the coordinate its texture's size */
    }

    void pixel_call() {
        switch (r(10)) {
        case 0: case 1: {
            s.bm = (int)r(4), s.bs = (int)r(8), s.bd = (int)r(8), s.lop = (int)r(16);
            GXSetBlendMode(s.bm, s.bs, s.bd, s.lop);
            break;
        }
        case 2: s.color = !one_in(4), GXSetColorUpdate((GXBool)s.color); break;
        case 3: s.alpha = !one_in(3), GXSetAlphaUpdate((GXBool)s.alpha); break;
        case 4: s.dither = (int)r(2), GXSetDither((GXBool)s.dither); break;
        case 5: s.ztest = !one_in(3), s.zfunc = (int)r(8), s.zwrite = (int)r(2), GXSetZMode((GXBool)s.ztest, s.zfunc, (GXBool)s.zwrite); break;
        case 6: s.pixel = (int)r(2), GXSetPixelFmt(s.pixel, 0); break;
        case 7: GXSetZCompLoc((GXBool)r(2)); break;
        case 8: {
            static const int types[] = {0, 0, 2, 4, 5, 6, 7, 10, 12, 13, 14, 15};
            s.fog = types[r(12)], s.fs = f(0, 500), s.fe = s.fs + f(1, 1000), s.fn = f(0.5f, 10), s.ff = s.fn + f(10, 5000), s.fogc = color();
            GXSetFog(s.fog, s.fs, s.fe, s.fn, s.ff, s.fogc);
            break;
        }
        case 9: {
            GXFogAdjTable table = {};
            s.range = one_in(3), GXSetFogRangeAdj((GXBool)s.range, 320, &table);
            break;
        }
        }
    }

    void raster_call() {
        switch (r(7)) {
        case 0: s.cull = (int)r(4), GXSetCullMode(s.cull); break;
        case 1:
            s.sx = (int)r(200), s.sy = (int)r(200), s.sw = 1 + (int)r(400), s.sh = 1 + (int)r(300);
            GXSetScissor((u32)s.sx, (u32)s.sy, (u32)s.sw, (u32)s.sh);
            break;
        case 2: s.box_x = 2 * ((int)r(20) - 10), s.box_y = 2 * ((int)r(20) - 10), GXSetScissorBoxOffset(s.box_x, s.box_y); break;
        case 3: s.line = (int)r(256), GXSetLineWidth((u8)s.line, 0); break;
        case 4: s.point = (int)r(256), GXSetPointSize((u8)s.point, 0); break;
        case 5: {
            const float v[6] = {(float)(int)r(100), (float)(int)r(100), f(16, 640), f(16, 480), 0, one_in(3) ? f(0.5f, 1) : 1};
            memcpy(s.view, v, sizeof v);
            GXSetViewport(v[0], v[1], v[2], v[3], v[4], v[5]);
            float back[6];
            GXGetViewportv(back);
            CHECK(!memcmp(v, back, sizeof v));
            break;
        }
        case 6: {
            memset(s.proj, 0, sizeof s.proj);
            s.ortho = one_in(3);
            const float n = f(1, 50), fa = n + f(100, 50000);
            s.proj[0][0] = f(0.5f, 2), s.proj[1][1] = f(0.5f, 2);
            if (s.ortho) s.proj[0][3] = f(-1, 1), s.proj[1][3] = f(-1, 1), s.proj[2][2] = -1 / (fa - n), s.proj[2][3] = -fa / (fa - n), s.proj[3][3] = 1;
            else s.proj[0][2] = f(-.1f, .1f), s.proj[1][2] = f(-.1f, .1f), s.proj[2][2] = -n / (fa - n), s.proj[2][3] = -(fa * n) / (fa - n), s.proj[3][2] = -1;
            GXSetProjection(s.proj, s.ortho ? GX_ORTHOGRAPHIC : GX_PERSPECTIVE);
            break;
        }
        }
    }

    void light_call() {
        switch (r(6)) {
        case 0: s.nchans = (int)r(3), GXSetNumChans((u8)s.nchans); break;
        case 1: case 2: {
            const int c = (int)r(6);
            const int on = (int)r(2), amb = (int)r(2), mat = (int)r(2), lights = (int)(r(256) & r(256)), diff = (int)r(3), attn = (int)r(3);
            GXSetChanCtrl(c, (GXBool)on, amb, mat, (u32)lights, diff, attn);
            for (int i = 0; i < 4; i++)
                if (c >= GX_COLOR0A0 ? (i & 1) == c - GX_COLOR0A0 : i == c)
                    s.chan[i].enable = on, s.chan[i].amb = amb, s.chan[i].mat = mat, s.chan[i].lights = lights, s.chan[i].diff = diff, s.chan[i].attn = attn;
            break;
        }
        case 3: {
            const int c = (int)r(6);
            const GXColor v = color();
            const bool mat = one_in(2);
            uint8_t* const to = (mat ? s.mat : s.amb)[c & 1];
            if (c < 2 || c >= 4) to[0] = v.r, to[1] = v.g, to[2] = v.b;
            if (c >= 2) to[3] = v.a;
            if (mat) GXSetChanMatColor(c, v);
            else GXSetChanAmbColor(c, v);
            break;
        }
        default: {
            const int n = (int)r(8);
            VpLight& l = s.light[n];
            GXLightObj o;
            memset(&o, 0xCC, sizeof o);
            for (float& v : l.pos) v = f(-500, 500);
            for (float& v : l.dir) v = f(-1, 1);
            for (int i = 0; i < 3; i++) l.a[i] = one_in(2) ? (float)(i == 0) : f(-1, 1), l.k[i] = one_in(2) ? (float)(i == 0) : f(0, 1);
            const GXColor c = color();
            const uint8_t v[4] = {c.r, c.g, c.b, c.a};
            memcpy(l.color, v, 4);
            GXInitLightPos(&o, l.pos[0], l.pos[1], l.pos[2]);
            GXInitLightDir(&o, -l.dir[0], -l.dir[1], -l.dir[2]);
            GXInitLightAttn(&o, l.a[0], l.a[1], l.a[2], l.k[0], l.k[1], l.k[2]);
            GXInitLightColor(&o, c);
            GXLoadLightObjImm(&o, 1 << n);
        }
        }
    }

    void matrix_call() {
        const int n = (int)r(10);
        switch (r(8)) {
        case 0: matrix(s.pos[n]), GXLoadPosMtxImm(s.pos[n], (u32)n * 3); break;
        case 1: {
            float m[3][4];
            matrix(m);
            for (int i = 0; i < 9; i++) s.nrm[n][i / 3][i % 3] = m[i / 3][i % 3];
            if (one_in(2)) GXLoadNrmMtxImm(m, (u32)n * 3);
            else GXLoadNrmMtxImm3x3(s.nrm[n], (u32)n * 3);
            break;
        }
        case 2: case 3: {
            float m[3][4];
            matrix(m);
            const int two = (int)r(2);
            memcpy(s.texm[n], m, two ? 32 : 48);
            GXLoadTexMtxImm(m, (u32)(GX_TEXMTX0 + n * 3), two ? GX_MTX2x4 : GX_MTX3x4);
            break;
        }
        case 4: {
            float m[3][4];
            const int p = (int)r(20);
            matrix(m);
            if (one_in(2)) m[2][0] = m[2][1] = m[2][3] = 0, m[2][2] = 1;
            memcpy(s.post[p], m, 48);
            GXLoadTexMtxImm(m, (u32)(GX_PTTEXMTX0 + p * 3), GX_MTX3x4);
            break;
        }
        case 5: s.cur = n * 3, GXSetCurrentMtx((u32)s.cur); break;
        case 6: {
            const int i = (int)r(16);
            GXSetArray(GX_POS_MTX_ARRAY, matrices, 48);
            memcpy(s.pos[n], matrices[i], 48);
            GXLoadPosMtxIndx((u16)i, (u32)n * 3);
            break;
        }
        case 7: {
            const int i = (int)r(16);
            GXSetArray(GX_TEX_MTX_ARRAY, matrices, 48);
            memcpy(s.texm[n], matrices[i], 48);
            GXLoadTexMtxIndx((u16)i, (u32)(GX_TEXMTX0 + n * 3), GX_MTX3x4);
            break;
        }
        }
    }

    void texgen_call() {
        const int n = (int)r(4);
        ref::Gen& g = s.gen[n];
        g.type = (int)r(2), g.normalize = one_in(3);
        g.src = one_in(3) ? (int)r(4) : GX_TG_TEX0 + (int)r(4);
        g.mtx = one_in(3) ? GX_IDENTITY : one_in(8) ? (int)r(10) * 3 : GX_TEXMTX0 + (int)r(10) * 3;
        g.post = one_in(2) ? GX_PTIDENTITY : GX_PTTEXMTX0 + (int)r(20) * 3;
        if (one_in(6)) g.type = GX_TG_SRTG, g.src = GX_TG_COLOR0 + (int)r(2);
        else if (n && one_in(8)) g.type = GX_TG_BUMP0 + (int)r(8), g.src = GX_TG_TEXCOORD0 + (int)r((unsigned)n);
        GXSetTexCoordGen2(n, g.type, g.src, (u32)g.mtx, (GXBool)g.normalize, (u32)g.post);
        if (one_in(4)) s.ngens = 1 + (int)r(4), GXSetNumTexGens((u8)s.ngens);
    }

    int used = 0;                        /* of a list's arrays, which are read only when it is called */

    void vertex_format() {
        if (in_list) for (auto& a : arrays) a = (uint8_t*)mem.take(256 * 40);
        used = 0;
        s.attr[GX_VA_POS] = {1 + (int)r(3), (int)r(2), (int)r(5), (int)r(12)};
        for (int i = GX_VA_PNMTXIDX; i <= GX_VA_TEX7MTXIDX; i++) s.attr[i] = {0, 0, 0, 0};
        if (one_in(4)) {
            s.attr[GX_VA_PNMTXIDX].mode = 1;
            for (int i = 0; i < 8; i++) s.attr[GX_VA_TEX0MTXIDX + i].mode = one_in(6);
        }
        s.nbt = one_in(2) ? 0 : one_in(3) ? 2 : 1;
        static const int normal[3] = {GX_S8, GX_S16, GX_F32};
        s.attr[GX_VA_NRM] = {s.nbt ? 1 + (int)r(3) : 0, s.nbt == 2 ? 1 + (int)r(2) : 0, normal[r(3)], 0};
        for (int i = 0; i < 2; i++) s.attr[GX_VA_CLR0 + i] = {one_in(2) ? 1 + (int)r(3) : 0, 1, (int)r(6), 0};
        for (int i = 0; i < 8; i++) s.attr[GX_VA_TEX0 + i] = {(i < 4 ? one_in(2) : one_in(8)) ? 1 + (int)r(3) : 0, (int)r(2), (int)r(5), (int)r(12)};
        GXClearVtxDesc();
        for (int i = 0; i <= GX_VA_TEX7; i++) {
            const ref::Attr& a = s.attr[i];
            const int name = i == GX_VA_NRM && s.nbt == 2 ? (int)GX_VA_NBT : i;
            if (a.mode) GXSetVtxDesc(name, a.mode);
            if (i >= GX_VA_POS && a.mode) GXSetVtxAttrFmt(3, name, a.cnt, a.type, (u8)a.frac);
            if (i >= GX_VA_POS && a.mode > 1) GXSetArray(name, arrays[i - GX_VA_POS], 40);
        }
    }

    /* ---- vertices ---- */

    static int size_of(int type) { return type < 2 ? 1 : type < 4 ? 2 : 4; }

    /* n random numbers of a type: their bytes, little- or big-endian, and what they are worth */
    void numbers(int n, int type, float scale, bool big, std::vector<uint8_t>* out, float* worth) {
        for (int i = 0; i < n; i++) {
            const int size = size_of(type);
            uint32_t v = (uint32_t)rng();
            float x = 0;
            switch (type) {
            case GX_U8: x = (float)(uint8_t)v; break;
            case GX_S8: x = (float)(int8_t)v; break;
            case GX_U16: x = (float)(uint16_t)v; break;
            case GX_S16: x = (float)(int16_t)v; break;
            default: x = f(-100, 100), memcpy(&v, &x, 4);
            }
            worth[i] = type == GX_F32 ? x : x * scale;
            for (int k = 0; k < size; k++) out->push_back((uint8_t)(v >> 8 * (big ? size - 1 - k : k)));
        }
    }
    void color_bytes(int type, bool big, std::vector<uint8_t>* out, float* worth) {
        const uint32_t v = (uint32_t)rng();
        const auto wide = [](uint32_t x, int n) { return (float)(n == 4 ? x * 17 : n == 5 ? x << 3 | x >> 2 : x << 2 | x >> 4); };
        worth[3] = 255;
        const auto half = [&](uint32_t x) { out->push_back((uint8_t)(big ? x >> 8 : x)), out->push_back((uint8_t)(big ? x : x >> 8)); };
        switch (type) {
        case GX_RGB565: half(v & 0xFFFF), worth[0] = wide(v >> 11 & 31, 5), worth[1] = wide(v >> 5 & 63, 6), worth[2] = wide(v & 31, 5); return;
        case GX_RGBA4: half(v & 0xFFFF); for (int i = 0; i < 4; i++) worth[i] = wide(v >> (12 - 4 * i) & 15, 4); return;
        case GX_RGBA6: for (int i = 0; i < 3; i++) out->push_back((uint8_t)(v >> (16 - 8 * i))); for (int i = 0; i < 4; i++) worth[i] = wide(v >> (18 - 6 * i) & 63, 6); return;
        }
        for (int i = 0; i < (type == GX_RGB8 ? 3 : 4); i++) {
            out->push_back((uint8_t)(v >> 8 * i));
            if (i < 3 || type == GX_RGBA8) worth[i] = (float)(uint8_t)(v >> 8 * i);
        }
    }

    /* the calls that fit an attribute given directly; false: none was used */
    bool typed(int attr, const ref::Attr& a, const std::vector<uint8_t>& b) {
        const auto u16be = [&](int i) { return (u16)(b[(size_t)i * 2] << 8 | b[(size_t)i * 2 + 1]); };
        const auto f32be = [&](int i) {
            const uint32_t v = (uint32_t)b[(size_t)i * 4] << 24 | (uint32_t)b[(size_t)i * 4 + 1] << 16 | (uint32_t)b[(size_t)i * 4 + 2] << 8 | b[(size_t)i * 4 + 3];
            float x;
            memcpy(&x, &v, 4);
            return x;
        };
        if (attr == GX_VA_POS && a.cnt) {
            switch (a.type) {
            case GX_F32: GXPosition3f32(f32be(0), f32be(1), f32be(2)); return true;
            case GX_S16: GXPosition3s16((s16)u16be(0), (s16)u16be(1), (s16)u16be(2)); return true;
            case GX_U16: GXPosition3u16(u16be(0), u16be(1), u16be(2)); return true;
            case GX_U8: GXPosition3u8(b[0], b[1], b[2]); return true;
            case GX_S8: GXPosition3s8((s8)b[0], (s8)b[1], (s8)b[2]); return true;
            }
        } else if (attr == GX_VA_POS) {
            switch (a.type) {
            case GX_F32: GXPosition2f32(f32be(0), f32be(1)); return true;
            case GX_S16: GXPosition2s16((s16)u16be(0), (s16)u16be(1)); return true;
            case GX_U16: GXPosition2u16(u16be(0), u16be(1)); return true;
            case GX_U8: GXPosition2u8(b[0], b[1]); return true;
            case GX_S8: GXPosition2s8((s8)b[0], (s8)b[1]); return true;
            }
        } else if (attr == GX_VA_NRM && a.type == GX_F32 && !a.cnt) {
            GXNormal3f32(f32be(0), f32be(1), f32be(2));
            return true;
        } else if ((attr == GX_VA_CLR0 || attr == GX_VA_CLR1) && a.type == GX_RGBA8) {
            if (one_in(2)) GXColor4u8(b[0], b[1], b[2], b[3]);
            else GXColor1u32((u32)((uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]));
            return true;
        } else if (attr >= GX_VA_TEX0 && a.cnt) {
            switch (a.type) {
            case GX_F32: GXTexCoord2f32(f32be(0), f32be(1)); return true;
            case GX_S16: GXTexCoord2s16((s16)u16be(0), (s16)u16be(1)); return true;
            case GX_U16: GXTexCoord2u16(u16be(0), u16be(1)); return true;
            case GX_U8: GXTexCoord2u8(b[0], b[1]); return true;
            }
        }
        return false;
    }

    /* bytes in pieces of any size, as the FIFO takes them */
    void bytes(const std::vector<uint8_t>& b) {
        for (size_t i = 0; i < b.size();) {
            const size_t left = b.size() - i;
            const unsigned n = left >= 4 && one_in(2) ? 4 : left >= 2 && one_in(2) ? 2 : 1;
            uint32_t v = 0;
            for (unsigned k = 0; k < n; k++) v = v << 8 | b[i + k];
            if (n == 4 && one_in(2)) { float x; memcpy(&x, &v, 4); if (x == x) GXCmd1f32(x); else GXCmd1u32((u32)v); }
            else if (n == 4) GXCmd1u32((u32)v);
            else if (n == 2) GXCmd1u16((u16)v);
            else GXCmd1u8((u8)v);
            i += n;
        }
    }

    void vertex(uint32_t* attrs, uint32_t* slots) {
        Vertex v = {};
        std::vector<uint8_t> stream;
        *attrs = 0;
        const auto send = [&] { bytes(stream), stream.clear(); };
        int slot = 0;
        for (int i = 0; i <= GX_VA_TEX7; i++) {
            const ref::Attr& a = s.attr[i];
            if (!a.mode) continue;
            *attrs |= i == GX_VA_NRM && s.nbt == 2 ? (uint32_t)GXB_GX_NBT : 1u << i;
            if (i <= GX_VA_TEX7MTXIDX) {
                if (i == 0) slot = (int)r(10) * 3, *slots |= 1u << slot / 3;
                stream.push_back((uint8_t)(slot + (i && one_in(2) ? 30 : 0)));
                continue;
            }
            const bool direct = a.mode == GX_DIRECT;
            const float scale = i == GX_VA_NRM ? (a.type == GX_S8 ? 1 / 64.0f : 1 / 16384.0f) : ldexpf(1, -a.frac);
            const int triples = i == GX_VA_NRM && s.nbt == 2 ? 3 : 1;
            const bool three = i == GX_VA_NRM && a.cnt == GX_NRM_NBT3 && !direct;
            int index = in_list ? used % 256 : (int)r(256);
            if (!direct) used += three ? 3 : 1;
            float worth[9] = {};
            std::vector<uint8_t> b;
            if (i == GX_VA_CLR0 || i == GX_VA_CLR1) color_bytes(a.type, direct, &b, worth);
            else numbers(i == GX_VA_NRM ? 3 * triples : i == GX_VA_POS ? 2 + a.cnt : 1 + a.cnt, a.type, scale, direct, &b, worth);
            if (direct) {
                if (one_in(2)) {
                    send();
                    if (!typed(i, a, b)) bytes(b);
                } else {
                    stream.insert(stream.end(), b.begin(), b.end());
                }
            } else {
                /* arrays are read when the vertex is written, so entries can be used again at once */
                send();
                uint8_t* const array = arrays[i - GX_VA_POS];
                for (int k = 0; k < (three ? 3 : 1); k++) {
                    const size_t part = three ? b.size() / 3 : b.size();
                    memcpy(array + index * 40 + (size_t)k * part, b.data() + (size_t)k * part, part);
                    if (a.mode == GX_INDEX16) stream.push_back((uint8_t)(index >> 8));
                    stream.push_back((uint8_t)index);
                    if (three) send();
                    index = (index + (in_list ? 1 : 7)) & 255;
                }
            }
            const auto put = [&](int at, const float* p, int n) { v.on[at] = true, memcpy(v.v[at], p, (size_t)n * 4); };
            if (i == GX_VA_POS) put(GXB_SLOT_POS, worth, 3), v.v[0][3] = (float)slot;
            else if (i == GX_VA_NRM) { put(GXB_SLOT_NRM, worth, 3); if (triples == 3) put(GXB_SLOT_BINRM, worth + 3, 3), put(GXB_SLOT_TAN, worth + 6, 3); }
            else if (i <= GX_VA_CLR1) put(GXB_SLOT_COL0 + i - GX_VA_CLR0, worth, 4);
            else put(GXB_SLOT_TEX(i - GX_VA_TEX0), worth, 2);
        }
        send();
        verts.push_back(v);
    }

    void draw(int prim = -1, int count = -1) {
        static const int prims[7] = {GX_QUADS, GX_TRIANGLES, GX_TRIANGLESTRIP, GX_TRIANGLEFAN, GX_LINES, GX_LINESTRIP, GX_POINTS};
        if (prim < 0) prim = prims[r(7)];
        if (count < 0) count = one_in(40) ? 257 + (int)r(600) : one_in(12) ? (int)r(3) : 3 + (int)r(20);
        if (in_list) vertex_format(), count = count > 6 ? 6 : count;      /* 6 vertices x 14 indices at most: under 256 */
        if (opt.resend && !in_list) {
            if (rec::machine->queue.size()) rec::machine->finish();
            gx_state_lost();
            hw.dirty = D_ALL, hw.tex_dirty = 0xFF;
            memset(hw.slot_src, 0xFF, sizeof hw.slot_src);
        }
        if (opt.flushes && !in_list && one_in(8)) GXFlush();
        Want w;
        w.prim = prim, w.attrs = 0, w.slots = 0, w.target = target, w.s = s, w.list = in_list;
        verts.clear();
        /* what the machine should see is known only after the last vertex, so hold it back until then */
        rec::machine->hold = true;
        GXBegin(prim, 3, (u16)count);
        for (int i = 0; i < count; i++) vertex(&w.attrs, &w.slots);
        rec::machine->hold = false;
        w.v = verts;
        if (!(w.attrs & 1)) w.slots = 1;
        if (count < ref::Checker::first(prim) || empty_scissor()) return;
        if (in_list) listed.push_back(std::move(w));
        else check.want.push_back(std::move(w));
    }

    bool empty_scissor() const {
        const auto edge = [](float v, int most) { v = floorf(v + 0.5f); return v < 0 ? 0 : v > most ? most : (int)v; };
        return edge(target.x + (s.sx - s.box_x) * target.sx, target.width) >= edge(target.x + (s.sx + s.sw - s.box_x) * target.sx, target.width) ||
               edge(target.y + (s.sy - s.box_y) * target.sy, target.height) >= edge(target.y + (s.sy + s.sh - s.box_y) * target.sy, target.height);
    }

    /* ---- sequences ---- */

    void call() {
        switch (r(16)) {
        case 0: case 1: case 2: if (!opt.simple_tev || one_in(8)) tev_call(); break;
        case 3: case 4: tev_colors(); break;
        case 5: case 6: texture_call(); break;
        case 7: case 8: pixel_call(); break;
        case 9: raster_call(); break;
        case 10: case 11: light_call(); break;
        case 12: case 13: matrix_call(); break;
        case 14: texgen_call(); break;
        case 15: vertex_format(); break;
        }
    }

    /* From nothing: the SDK's defaults, then everything the reference can't take from them */
    void begin() {
        GXInit(fifo, 0x80000);
        s = State{};
        s.proj[0][0] = 1.0f, s.proj[1][1] = 1.0f, s.proj[2][2] = -1.0f, s.proj[2][3] = 0, s.proj[3][3] = 1;
        GXSetProjection(s.proj, GX_ORTHOGRAPHIC);
        for (int i = 0; i < 8; i++) s.st[i].coord = s.st[i].map = i, s.st[i].chan = GX_COLOR0A0, s.gen[i].src = GX_TG_TEX0 + i;
        s.st[0].c = {15, 15, 15, GX_CC_TEXC, 0, 0, 0, 1, 0}, s.st[0].a = {7, 7, 7, GX_CA_TEXA, 0, 0, 0, 1, 0};
        for (int i = 0; i < 10; i++) {
            matrix(s.pos[i]), matrix(s.texm[i]);
            for (int k = 0; k < 9; k++) s.nrm[i][k / 3][k % 3] = f(-1, 1);
            GXLoadPosMtxImm(s.pos[i], (u32)i * 3), GXLoadNrmMtxImm3x3(s.nrm[i], (u32)i * 3);
            GXLoadTexMtxImm(s.texm[i], (u32)(GX_TEXMTX0 + i * 3), GX_MTX3x4);
        }
        for (int i = 0; i < 20; i++) matrix(s.post[i]), GXLoadTexMtxImm(s.post[i], (u32)(GX_PTTEXMTX0 + i * 3), GX_MTX3x4);
        for (int i = 0; i < 16; i++) {
            ref::Env &c = s.st[i].c, &a = s.st[i].a;
            if (!i) continue;
            c = {15, 15, 15, 0, 0, 0, 0, 1, 0}, a = {7, 7, 7, 0, 0, 0, 0, 1, 0};
            GXSetTevColorIn(i, 15, 15, 15, 0), GXSetTevAlphaIn(i, 7, 7, 7, 0), GXSetTevColorOp(i, 0, 0, 0, 1, 0), GXSetTevAlphaOp(i, 0, 0, 0, 1, 0);
        }
        for (int i = 0; i < 4; i++) GXSetTevColor(i, GXColor{0, 0, 0, 0}), GXSetTevKColor(i, GXColor{0, 0, 0, 0});
        /* sizes by hand: which stage last set a coordinate's size is tested apart */
        for (int i = 0; i < 8; i++) s.scale_on[i] = 1, s.scale_s[i] = s.scale_t[i] = 32, GXSetTexCoordScaleManually(i, 1, 32, 32);
        vertex_format();
    }
    uint8_t* fifo = nullptr;
};

} /* namespace gen */
#endif

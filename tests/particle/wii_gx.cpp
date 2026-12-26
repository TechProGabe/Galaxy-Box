/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * As much of GX as JParticle uses, in software: matrices, texture coordinates, two TEV stages, alpha compare, depth, blending,
 * points and lines, by the rules of the Wii's SDK and of Dolphin (points and lines: VertexShaderGen and GeometryShaderGen). Linked
 * with the game's code as it was before our patches, it draws the pictures that ours are compared with. Slow and simple on purpose.
 *
 * A pixel is marked where rounding decides: a hair from an edge, equal depths, an alpha next to what it is compared with. The test
 * leaves those out. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <functional>

#define GXB_EFFECTS_AS_ON_THE_WII
#include "scenes.h"
#include "sdk/gx/gx_calls.h"

namespace {
const int kWide = 640, kTall = 480;

struct Vertex { double x, y, z, s, t; };
struct Corner { double x, y, z, w, s[3], t[3], q[3]; };    /* on the screen, z from 0 (near) to 1; texture places not yet divided */
typedef std::array<int, 4> Rgba;

struct Picture {
    std::vector<Rgba> color = std::vector<Rgba>((size_t)(kWide * kTall));
    std::vector<double> depth = std::vector<double>((size_t)(kWide * kTall));
    std::vector<uint8_t> edge = std::vector<uint8_t>((size_t)(kWide * kTall)), layers = edge;
} screen;

struct State {
    double pos[3][4], tex[3][4], projection[4][4];
    bool ortho;
    double view[4];                                 /* x, y, wide, tall */
    struct Gen { int source, matrix; bool three; } gens[8];
    int gen_count, stages, line, point;
    struct Stage { int coordinate, map, color[4], alpha[4]; } stage[2];
    Rgba reg[4];
    const files::Texture* maps[8];
    int wrap[8][2];
    int blend, from, to, logic, compare0, ref0, both, compare1, ref1, z_compare;
    bool z, z_write;
    int bent, bend_map, bend_coordinate;  /* indirect stages; what the only one reads */
    double bend[2][3];
    const int8_t* array[2];
    int array_step[2];
    bool direct;
} gx;
std::vector<const files::Texture*> known;
int polygons;
bool too_near;                                      /* a corner is nearer than the camera sees. The model of the chip doesn't cut there */

int prim, wanted;
std::vector<Vertex> list;

bool passes(int how, double a, double b) {
    switch (how) {
    case 0: return false;
    case 1: return a < b;
    case 2: return a == b;
    case 3: return a <= b;
    case 4: return a > b;
    case 5: return a != b;
    case 6: return a >= b;
    }
    return true;
}
bool alpha_passes(int a) {
    const bool x = passes(gx.compare0, a, gx.ref0), y = passes(gx.compare1, a, gx.ref1);
    return gx.both == 0 ? x && y : gx.both == 1 ? x || y : gx.both == 2 ? x != y : x == y;
}
int wrapped(int v, int size, int how) {
    if (how == 0) return std::min(std::max(v, 0), size - 1);
    v = ((v % (size * 2)) + size * 2) % (size * 2);
    return how == 1 ? v % size : v < size ? v : size * 2 - 1 - v;
}
Rgba sample(int map, double s, double t) {
    const files::Texture& x = *gx.maps[map];
    const double u = s * x.w - 0.5, v = t * x.h - 0.5, fu = u - floor(u), fv = v - floor(v);
    double sum[4] = {};
    for (int i = 0; i < 4; i++) {
        const int tx = wrapped((int)floor(u) + (i & 1), x.w, gx.wrap[map][0]), ty = wrapped((int)floor(v) + (i >> 1), x.h, gx.wrap[map][1]);
        const uint32_t c = x.argb[(size_t)(ty * x.w + tx)];
        const double part = (i & 1 ? fu : 1 - fu) * (i >> 1 ? fv : 1 - fv);
        for (int k = 0; k < 4; k++) sum[k] += part * (c >> (k == 3 ? 24 : 16 - k * 8) & 255);
    }
    return {{(int)lround(sum[0]), (int)lround(sum[1]), (int)lround(sum[2]), (int)lround(sum[3])}};
}
int stage(int a, int b, int c, int d) { return std::min(255, d + ((a * (256 - (c + (c >> 7))) + b * (c + (c >> 7)) + 128) >> 8)); }

void pixel(int x, int y, double z, const double* s, const double* t) {
    const size_t i = (size_t)(y * kWide + x);
    if (gx.z) {
        if (fabs(z - screen.depth[i]) < 1e-6 && z < 0.999999) screen.edge[i] = 1;
        if (!passes(gx.z_compare, z, screen.depth[i])) return;
    }
    Rgba reg[4] = {gx.reg[0], gx.reg[1], gx.reg[2], gx.reg[3]};
    for (int n = 0; n < gx.stages; n++) {
        const State::Stage& e = gx.stage[n];
        double u = s[e.coordinate], v = t[e.coordinate];
        if (n == 0 && gx.bent) {                    /* alpha, blue and green less 128, in texels of what they bend */
            const Rgba o = sample(gx.bend_map, s[gx.bend_coordinate], t[gx.bend_coordinate]);
            const double by[3] = {o[3] - 128.0, o[2] - 128.0, o[1] - 128.0};
            for (int k = 0; k < 3; k++) u += gx.bend[0][k] * by[k] / gx.maps[e.map]->w, v += gx.bend[1][k] * by[k] / gx.maps[e.map]->h;
        }
        const Rgba tex = sample(e.map, u, v);
        const auto color = [&](int from, int k) {
            if (from < 8) return from & 1 ? reg[from >> 1][3] : reg[from >> 1][(size_t)k];
            return from == 8 ? tex[(size_t)k] : from == 9 ? tex[3] : from == 12 ? 255 : from == 15 ? 0 : (abort(), 0);
        };
        const auto alpha = [&](int from) { return from < 4 ? reg[from][3] : from == 4 ? tex[3] : from == 7 ? 0 : (abort(), 0); };
        Rgba out;
        for (int k = 0; k < 3; k++) out[(size_t)k] = stage(color(e.color[0], k), color(e.color[1], k), color(e.color[2], k), color(e.color[3], k));
        out[3] = stage(alpha(e.alpha[0]), alpha(e.alpha[1]), alpha(e.alpha[2]), alpha(e.alpha[3]));
        reg[0] = out;
    }
    const int a = reg[0][3];
    if (alpha_passes(std::max(a - 2, 0)) != alpha_passes(a) || alpha_passes(std::min(a + 2, 255)) != alpha_passes(a)) screen.edge[i] = 1;
    if (!alpha_passes(a)) return;
    if (gx.z && gx.z_write) screen.depth[i] = z;
    Rgba& there = screen.color[i];
    screen.layers[i] = (uint8_t)std::min(255, screen.layers[i] + 1);
    for (size_t k = 0; k < 3; k++) {
        const int src = reg[0][k], dst = there[k];
        if (gx.blend == 0) there[k] = src;
        else if (gx.blend == 1) {
            const auto factor = [&](int f, int other) {
                const double v = f < 2 ? f : (f & ~1) == 2 ? other / 255.0 : (f & ~1) == 4 ? a / 255.0 : 1;
                return f >= 2 && f & 1 ? 1 - v : v;
            };
            there[k] = (int)std::min(255l, lround(src * factor(gx.from, dst) + dst * factor(gx.to, src)));
        } else {
            const int ops[16] = {0, src & dst, src & ~dst, src, ~src & dst, dst, src ^ dst, src | dst, ~(src | dst), ~(src ^ dst), ~dst, src | ~dst, ~src, ~src | dst, ~(src & dst), 255};
            there[k] = ops[gx.logic] & 255;
        }
    }
}

/* All of a flat shape, with its corners in order. `inside`: which of its edges only divide it, so that the next part goes on there */
void polygon(const std::vector<Corner>& c) {
    polygons++;
    double area = 0, low = 1e9, high = -1e9, left = 1e9, right = -1e9;
    for (size_t i = 0; i < c.size(); i++) {
        const Corner &a = c[i], &b = c[(i + 1) % c.size()];
        area += a.x * b.y - b.x * a.y;
        low = std::min(low, a.y), high = std::max(high, a.y), left = std::min(left, a.x), right = std::max(right, a.x);
    }
    const double turn = area < 0 ? -1 : 1;
    for (int y = std::max(0, (int)floor(low - 1)); y <= std::min(kTall - 1, (int)ceil(high + 1)); y++)
        for (int x = std::max(0, (int)floor(left - 1)); x <= std::min(kWide - 1, (int)ceil(right + 1)); x++) {
            const double px = x + 0.5, py = y + 0.5;
            if (py < gx.view[1] || py > gx.view[1] + gx.view[3]) continue;
            bool in = true, near = true, hair = false;
            for (size_t i = 0; i < c.size(); i++) {
                const Corner &a = c[i], &b = c[(i + 1) % c.size()];
                const double dx = b.x - a.x, dy = b.y - a.y, length = hypot(dx, dy);
                if (length < 1e-9) continue;
                const double off = turn * (dx * (py - a.y) - dy * (px - a.x)) / length;
                in &= off > 0, near &= off > -0.03, hair |= off < 0.03;
            }
            if (near && hair) screen.edge[(size_t)(y * kWide + x)] = 1;
            if (!in || fabs(area) < 1e-9) continue;
            /* in which triangle of the fan */
            for (size_t i = 1; i + 1 < c.size(); i++) {
                const Corner &o = c[0], &p = c[i], &q = c[i + 1];
                const double all = (p.x - o.x) * (q.y - o.y) - (q.x - o.x) * (p.y - o.y);
                if (fabs(all) < 1e-12) continue;
                const double v = ((px - o.x) * (q.y - o.y) - (q.x - o.x) * (py - o.y)) / all, w = ((p.x - o.x) * (py - o.y) - (px - o.x) * (p.y - o.y)) / all, u = 1 - v - w;
                if ((u < 0 || v < 0 || w < 0) && i + 2 < c.size()) continue;
                double s[3], t[3];
                for (int k = 0; k < 3; k++) {
                    const double each = u * o.q[k] / o.w + v * p.q[k] / p.w + w * q.q[k] / q.w;
                    s[k] = (u * o.s[k] / o.w + v * p.s[k] / p.w + w * q.s[k] / q.w) / each, t[k] = (u * o.t[k] / o.w + v * p.t[k] / p.w + w * q.t[k] / q.w) / each;
                }
                pixel(x, y, u * o.z + v * p.z + w * q.z, s, t);
                break;
            }
        }
}

double row(const double* m, double x, double y, double z) { return m[0] * x + m[1] * y + m[2] * z + m[3]; }
Corner seen(const Vertex& v) {
    const double x = row(gx.pos[0], v.x, v.y, v.z), y = row(gx.pos[1], v.x, v.y, v.z), z = row(gx.pos[2], v.x, v.y, v.z);
    const auto& p = gx.projection;
    Corner c;
    c.w = gx.ortho ? 1 : -z;
    c.x = p[0][0] * x + (gx.ortho ? p[0][3] : p[0][2] * z), c.y = p[1][1] * y + (gx.ortho ? p[1][3] : p[1][2] * z), c.z = p[2][2] * z + p[2][3];
    if (c.w <= 0 || c.z < -c.w || (prim == 0x98 && !(c.z - c.z == 0))) too_near = true, c.w = 1;    /* or no number at all, in a rope */
    c.x = gx.view[0] + (c.x / c.w + 1) / 2 * gx.view[2], c.y = gx.view[1] + (1 - c.y / c.w) / 2 * gx.view[3], c.z = 1 + c.z / c.w;
    for (int i = 0; i < 3; i++) {
        c.s[i] = c.t[i] = 0, c.q[i] = 1;
        if (i >= gx.gen_count) continue;
        const State::Gen& g = gx.gens[i];
        const double a = g.source == 0 ? v.x : v.s, b = g.source == 0 ? v.y : v.t, d = g.source == 0 ? v.z : 1;
        c.s[i] = a, c.t[i] = b;
        if (g.matrix == 60) continue;
        c.s[i] = row(gx.tex[0], a, b, d), c.t[i] = row(gx.tex[1], a, b, d);
        if (g.three) c.q[i] = row(gx.tex[2], a, b, d);
    }
    return c;
}
void flush() {
    if (prim == 0x80) for (size_t i = 0; i + 3 < list.size(); i += 4) polygon({seen(list[i]), seen(list[i + 1]), seen(list[i + 2]), seen(list[i + 3])});
    else if (prim == 0x98) for (size_t i = 2; i < list.size(); i++) polygon({seen(list[i - 2]), seen(list[i - 1]), seen(list[i])});
    else if (prim == 0xB8) {                        /* a square of sixths of a pixel, with the whole texture */
        for (const Vertex& v : list) {
            const Corner m = seen(v);
            const double half = gx.point / 12.0;
            std::vector<Corner> c(4, m);
            const int across[4] = {-1, 1, 1, -1}, down[4] = {-1, -1, 1, 1};
            for (size_t i = 0; i < 4; i++) for (int k = 0; k < 3; k++) c[i].x = m.x + across[i] * half, c[i].y = m.y + down[i] * half, c[i].s[k] = m.s[k] + (across[i] > 0), c[i].t[k] = m.t[k] + (down[i] > 0);
            if (gx.point) polygon(c);
        }
    } else if (prim == 0xA8) {                      /* wide in the direction that it runs less along */
        for (size_t i = 0; i + 1 < list.size(); i += 2) {
            const Corner a = seen(list[i]), b = seen(list[i + 1]);
            const double half = gx.line / 12.0;
            const bool steep = fabs(b.y - a.y) > fabs(b.x - a.x);
            std::vector<Corner> c = {a, a, b, b};
            const int side[4] = {-1, 1, 1, -1};
            for (size_t n = 0; n < 4; n++) {
                (steep ? c[n].x : c[n].y) += side[n] * half;
                for (int k = 0; k < 3; k++) c[n].s[k] += side[n] > 0;
            }
            if (gx.line) polygon(c);
        }
    } else printf("primitive %x\n", prim), exit(1);
    list.clear();
}
template <typename A, typename B> void matrix(A& to, const B from, int rows) { for (int i = 0; i < rows; i++) for (int k = 0; k < 4; k++) to[i][k] = from[i][k]; }
}  // namespace

extern "C" {
void gxb_log_stub(const char*) {}
/* --- vertices --- */
void GXBegin(GXPrimitive type, GXVtxFmt, u16 count) { prim = type & 0xF8, wanted = count, list.clear(); }
void GXPosition3f32(f32 x, f32 y, f32 z) { list.push_back({x, y, z, 0, 0}); }
void GXTexCoord2f32(f32 s, f32 t) {
    list.back().s = s, list.back().t = t;
    if ((int)list.size() == wanted) flush();
}
void GXCallDisplayList(const void* memory, u32) {
    const uint8_t* at = (const uint8_t*)memory;
    prim = at[0] & 0xF8;
    const int count = at[1] << 8 | at[2];
    at += 3, list.clear();
    for (int i = 0; i < count; i++, at += 2) {
        const int8_t *p = gx.array[0] + at[0] * gx.array_step[0], *t = gx.array[1] + at[1] * gx.array_step[1];
        list.push_back({(double)p[0], (double)p[1], (double)p[2], (double)t[0], (double)t[1]});
    }
    flush();
}
void GXSetArray(GXAttr attr, const void* base, u8 step) { gx.array[attr == 13] = (const int8_t*)base, gx.array_step[attr == 13] = step; }
void GXSetVtxDesc(GXAttr, GXAttrType) {}
void GXClearVtxDesc() {}
void GXSetVtxAttrFmt(GXVtxFmt, GXAttr, GXCompCnt, GXCompType, u8) {}
void GXSetLineWidth(u8 width, GXTexOffset) { gx.line = width; }
void GXSetPointSize(u8 size, GXTexOffset) { gx.point = size; }
void GXEnableTexOffsets(GXTexCoordID, GXBool, GXBool) {}
/* --- matrices --- */
void GXLoadPosMtxImm(const f32 m[3][4], u32) { matrix(gx.pos, m, 3); }
void GXLoadTexMtxImm(const f32 m[][4], u32 id, GXTexMtxType type) {
    if (id != 30) printf("texture matrix %u\n", (unsigned)id), exit(1);
    matrix(gx.tex, m, type == 0 ? 3 : 2);
}
void GXSetCurrentMtx(u32) {}
void GXSetProjection(const f32 m[4][4], GXProjectionType type) { matrix(gx.projection, m, 4), gx.ortho = type == 1; }
void GXSetTexCoordGen2(GXTexCoordID to, GXTexGenType func, GXTexGenSrc from, u32 m, GXBool, u32) { gx.gens[to] = {from == 0 ? 0 : 1, (int)m, func == 0}; }
void GXSetNumTexGens(u8 n) { gx.gen_count = n; }
void GXSetClipMode(GXClipMode) {}
/* --- textures --- */
void GXInitTexObj(GXTexObj* o, void* image, u16, u16, GXTexFmt, GXTexWrapMode s, GXTexWrapMode t, GXBool) {
    const GxbTexture* const record = (const GxbTexture*)image;
    const files::Texture* found = nullptr;
    for (const files::Texture* k : known) if (k->record.rt_gpu_address == record->rt_gpu_address) found = k;
    if (!found) printf("a texture nobody made\n"), exit(1);
    const uint32_t wrap = (uint32_t)(s | t << 8);
    memcpy(o, &found, 8), memcpy((char*)o + 8, &wrap, 4);
}
void GXInitTexObjCI(GXTexObj*, void*, u16, u16, GXCITexFmt, GXTexWrapMode, GXTexWrapMode, GXBool, u32) { abort(); }
void GXInitTexObjLOD(GXTexObj*, GXTexFilter, GXTexFilter, f32, f32, f32, GXBool, GXBool, GXAnisotropy) {}
void GXLoadTexObj(const GXTexObj* o, GXTexMapID id) {
    uint32_t wrap;
    memcpy(&gx.maps[id], o, 8), memcpy(&wrap, (const char*)o + 8, 4);
    gx.wrap[id][0] = wrap & 255, gx.wrap[id][1] = wrap >> 8;
}
/* --- TEV --- */
void GXSetTevOrder(GXTevStageID s, GXTexCoordID c, GXTexMapID m, GXChannelID) { gx.stage[s].coordinate = c, gx.stage[s].map = m; }
void GXSetTevColorIn(GXTevStageID s, GXTevColorArg a, GXTevColorArg b, GXTevColorArg c, GXTevColorArg d) { const int v[4] = {a, b, c, d}; memcpy(gx.stage[s].color, v, sizeof v); }
void GXSetTevAlphaIn(GXTevStageID s, GXTevAlphaArg a, GXTevAlphaArg b, GXTevAlphaArg c, GXTevAlphaArg d) { const int v[4] = {a, b, c, d}; memcpy(gx.stage[s].alpha, v, sizeof v); }
void GXSetTevColorOp(GXTevStageID, GXTevOp, GXTevBias, GXTevScale, GXBool, GXTevRegID) {}     /* always the plain one */
void GXSetTevAlphaOp(GXTevStageID, GXTevOp, GXTevBias, GXTevScale, GXBool, GXTevRegID) {}
void GXSetTevColor(GXTevRegID r, GXColor c) { gx.reg[r] = {{c.r, c.g, c.b, c.a}}; }
void GXSetNumTevStages(u8 n) { gx.stages = n; }
void GXSetNumChans(u8) {}
void GXSetChanCtrl(GXChannelID, GXBool, GXColorSrc, GXColorSrc, u32, GXDiffuseFn, GXAttnFn) {}
void GXSetAlphaCompare(GXCompare a, u8 x, GXAlphaOp op, GXCompare b, u8 y) { gx.compare0 = a, gx.ref0 = x, gx.both = op, gx.compare1 = b, gx.ref1 = y; }
void GXSetNumIndStages(u8 n) { gx.bent = n; }
void GXSetTevDirect(GXTevStageID) {}
void GXSetTevIndirect(GXTevStageID stage, GXIndTexStageID, GXIndTexFormat, GXIndTexBiasSel bias, GXIndTexMtxID, GXIndTexWrap, GXIndTexWrap, GXBool, GXBool, GXIndTexAlphaSel) {
    if (stage != 0 || bias != 7) printf("an indirect stage this doesn't know\n"), exit(1);
}
void GXSetIndTexMtx(GXIndTexMtxID, const f32 m[2][3], s8 e) { for (int i = 0; i < 6; i++) gx.bend[i / 3][i % 3] = ldexp((int)(m[i / 3][i % 3] * 1024) / 1024.0, e); }
void GXSetIndTexCoordScale(GXIndTexStageID, GXIndTexScale, GXIndTexScale) {}
void GXSetIndTexOrder(GXIndTexStageID, GXTexCoordID c, GXTexMapID m) { gx.bend_coordinate = c, gx.bend_map = m; }
/* --- pixels --- */
void GXSetCullMode(GXCullMode) {}
void GXSetCoPlanar(GXBool) {}
void GXSetBlendMode(GXBlendMode m, GXBlendFactor s, GXBlendFactor d, GXLogicOp op) { gx.blend = m, gx.from = s, gx.to = d, gx.logic = op; }
void GXSetZMode(GXBool on, GXCompare how, GXBool write) { gx.z = on, gx.z_compare = how, gx.z_write = write; }
void GXSetZCompLoc(GXBool) {}
void GXSetMisc(GXMiscToken, u32) {}
/* what JUTTexture could do and nobody asks for */
void GXCopyTex(void*, GXBool) { abort(); }
void GXPixModeSync() { abort(); }
void GXSetTexCopyDst(u16, u16, GXTexFmt, GXBool) { abort(); }
void GXSetTexCopySrc(u16, u16, u16, u16) { abort(); }
u32 GXGetTexBufferSize(u16, u16, u32, GXBool, u8) { abort(); }
}  /* extern "C" */

int main(int argc, char** argv) {
    uint32_t seed = 1;
    int random = 30;
    std::string out;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string a = argv[i];
        if (a == "--seed") seed = (uint32_t)atoi(argv[i + 1]);
        else if (a == "--random") random = atoi(argv[i + 1]);
        else if (a == "--out") out = argv[i + 1];
    }
    b_stop = [](const char* message) { printf("stopped: %s\n", message), exit(1); };
    scenes::Art art;
    for (const auto& t : art.all) known.push_back(t.get());
    for (const scenes::Scene& s : scenes::all(art, seed, random)) {
        for (size_t i = 0; i < screen.color.size(); i++) screen.color[i] = {{0x20, 0x30, 0x48, 255}}, screen.depth[i] = 1, screen.edge[i] = screen.layers[i] = 0;
        gx.view[0] = 0, gx.view[1] = 12, gx.view[2] = 640, gx.view[3] = 456;
        for (auto& r : gx.reg) r = {{0, 0, 0, 0}};
        polygons = 0, too_near = false;
        const int particles = scenes::play(s);
        FILE* f = fopen((out + "/" + s.name + ".want").c_str(), "wb");
        if (!f) return 1;
        const int counts[2] = {particles, too_near ? -1 : polygons};
        if (too_near && s.name.compare(0, 6, "random")) printf("%s: too near\n", s.name.c_str()), exit(1);
        fwrite(counts, sizeof counts, 1, f);
        for (size_t i = 0; i < screen.color.size(); i++) {
            const uint8_t row[5] = {(uint8_t)screen.color[i][0], (uint8_t)screen.color[i][1], (uint8_t)screen.color[i][2], screen.edge[i], screen.layers[i]};
            fwrite(row, 5, 1, f);
        }
        fclose(f);
    }
    return 0;
}

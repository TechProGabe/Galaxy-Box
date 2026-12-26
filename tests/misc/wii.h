/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GX in software, a pixel at a time, for the pictures that ours are compared with. It stands before the layer's draw(): run.py
 * compiles draw.cpp with that function renamed, so every draw that the game makes comes by here first, with the registers as GX's
 * chip would have them (that they are right is tests/gx's work) and with the vertices. Nothing else is shared with the layer: how
 * registers become a picture is done again here, by Dolphin's software renderer (read, not copied) and in its fixed point where the
 * game could see a difference: indirect offsets, TEV.
 *
 * Marked and left out of comparisons: pixels a hair from an edge, equal depths, alphas next to what they are compared with. Not
 * here, and said so when asked for: lines, points, fog, mipmaps, specular light, indirect stages that no code of the game uses. */
#ifndef GXB_TESTS_MISC_WII_H
#define GXB_TESTS_MISC_WII_H
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <vector>

#include "../nv2a/chip.h"
#include "../nv2a/picture.h"
#include "../tev/gx_model.h"
#include "sdk/gx/hw.h"
#include "sdk/gx/gx_calls.h"

namespace gxb { namespace gx { void layer_draw(const Source& s); } }

namespace wii {
using namespace gxb;
using namespace gxb::gx;
using rec::fail;
typedef std::array<int, 4> Rgba;                      /* r g b a */
typedef std::array<double, 3> Vec;

struct Image { int w = 0, h = 0; std::vector<uint8_t> px; double across = 1; };      /* across: its columns for each of the game's */
struct Vertex { double pos[4]; Vec nrm; double tex[8][2]; double col[2][4]; int slot; bool has_nrm; };
struct Corner { double x, y, z, w; double st[8][3]; double col[2][4]; };

struct Wii {
    chip::Chip* chip = nullptr;
    bool on = false;
    int wide = 640, tall = 480;
    std::vector<Rgba> color;
    std::vector<double> depth;
    std::vector<uint8_t> edge;
    std::map<uint32_t, Image> images;                 /* converted textures, as they were before anybody bent with them */
    Image copied[8];                                  /* the maps that are copies of the screen, for one draw */
    uint64_t drawn = 0;
    unsigned draws = 0;
    double most_bend = 0;                             /* the farthest a texture was moved, in texels */
    std::function<void(const Source&, std::vector<Vertex>&)> shape;   /* what a vertex program of ours does to vertices beyond GX */

    void clear(Rgba c) {
        const size_t n = (size_t)(wide * tall);
        color.assign(n, c), depth.assign(n, 1.0), edge.assign(n, 0);
        drawn = draws = 0, most_bend = 0;
    }

    /* ---- registers ---- */
    static unsigned map_reg(unsigned base, unsigned m) { return base + (m & 3) + (m >> 2) * 0x20; }
    static const float* mtx(unsigned at) { return reinterpret_cast<const float*>(hw.xfm + at); }
    static double times(const float* row, const double v[4]) { return row[0] * v[0] + row[1] * v[1] + row[2] * v[2] + row[3] * v[3]; }

    /* ---- textures ---- */
    Image taken;
    /* Before the game copies the screen: ours may hold that copy in another size than GX does. In RGB565, rounded as ours is.
     * soft: in 512 columns as ours, so that nothing else may differ */
    void take(const picture::Screen& screen, uint32_t surface, bool soft = false) {
        taken = Image{}, taken.w = soft ? 512 : 640, taken.h = 456, taken.across = taken.w / 640.0;
        for (int y = 0; y < taken.h; y++)
            for (int x = 0; x < taken.w; x++) {
                const double from = (x + 0.5) / taken.across - 0.5, part = from - floor(from);
                const picture::Rgba8 a = screen.look(surface, (int)floor(from), y + 12), b = screen.look(surface, std::min((int)floor(from) + 1, 639), y + 12);
                const auto mix = [&](int p, int q) { return (int)(p + (q - p) * part + 0.5); };
                const picture::Rgba8 c = {(uint8_t)mix(a.r, b.r), (uint8_t)mix(a.g, b.g), (uint8_t)mix(a.b, b.b), 255};
                {
                    const int r = (c.r * 31 + 127) / 255, g = (c.g * 63 + 127) / 255, b = (c.b * 31 + 127) / 255;
                    for (const int v : {r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2, 255}) taken.px.push_back((uint8_t)v);
                }
            }
    }
    const Image& image(unsigned m) {
        const GxbTexture* r = static_cast<const GxbTexture*>(hw.image[m]);
        const bool file = r && r->magic == GXB_TEX_MAGIC;
        const uint32_t size = hw.bp[map_reg(0x88, m)];
        if (!file && copied[m].w) return copied[m];
        if (!file) {                                  /* a copy of the screen: what ours has there, so that only the drawing is compared */
            TexQuery q = {};
            q.image = r, q.width = (uint16_t)(bits(size, 0, 10) + 1), q.height = (uint16_t)(bits(size, 10, 10) + 1), q.format = (uint8_t)bits(size, 20, 4);
            draw_flush();
            chip->finish();
            r = hw.drv->texture(q);
            if (!r) fail("a texture nobody knows", (long)m);
            if (!(r->flags & GXB_TEX_LINEAR) && taken.w) return copied[m] = taken;
        }
        Image& i = file ? images[r->rt_gpu_address] : copied[m];
        if (file && i.w) return i;
        i = Image{};
        i.w = r->src_width, i.h = r->src_height;
        const picture::Screen::Unit u = {chip, r->rt_gpu_address, r->nv_format, 0x0303, 0, r->nv_control1, 0, r->nv_image_rect};
        for (int y = 0; y < i.h; y++)
            for (int x = 0; x < i.w; x++) {
                const picture::Texel t = u.texel(0, x, y);
                for (int k = 0; k < 4; k++) i.px.push_back((uint8_t)(t.c[k == 3 && r->flags & GXB_TEX_ALPHA_FROM_BLUE ? 2 : k] * 255 + 0.5));
            }
        return i;
    }
    static int wrapped(int v, int n, unsigned how) {
        if (how == 0) return std::min(std::max(v, 0), n - 1);
        v = ((v % (2 * n)) + 2 * n) % (2 * n);
        return how == 1 ? v % n : v < n ? v : 2 * n - 1 - v;
    }
    /* u, v in texels */
    static Rgba sample(const Image& i, unsigned mode, double u, double v) {
        u *= i.across;
        const unsigned ws = mode & 3, wt = bits(mode, 2, 2);
        const auto at = [&](int x, int y) { return &i.px[(size_t)((wrapped(y, i.h, wt) * i.w + wrapped(x, i.w, ws)) * 4)]; };
        Rgba c;
        if (!bits(mode, 4, 1)) {
            const uint8_t* const p = at((int)floor(u), (int)floor(v));
            for (int k = 0; k < 4; k++) c[(size_t)k] = p[k];
            return c;
        }
        const double x = u - 0.5, y = v - 0.5, fx = x - floor(x), fy = y - floor(y);
        double sum[4] = {};
        for (int n = 0; n < 4; n++) {
            const uint8_t* const p = at((int)floor(x) + (n & 1), (int)floor(y) + (n >> 1));
            const double part = (n & 1 ? fx : 1 - fx) * (n >> 1 ? fy : 1 - fy);
            for (int k = 0; k < 4; k++) sum[k] += part * p[k];
        }
        for (int k = 0; k < 4; k++) c[(size_t)k] = (int)(sum[k] + 0.5);
        return c;
    }

    /* ---- vertices ---- */
    static double part(const uint8_t* p, unsigned type, unsigned i) {
        float f;
        int16_t h;
        if (type == 2) return memcpy(&f, p + i * 4, 4), (double)f;
        if (type == 4) return p[i] / 255.0;
        if (type == 5) return memcpy(&h, p + i * 2, 2), (double)h;
        fail("a vertex format that isn't the game's", (long)type);
        return 0;
    }
    std::vector<Vertex> fetch(const Source& s, std::vector<uint32_t>* order, unsigned* prim) {
        uint32_t most = s.count;
        order->clear();
        *prim = s.prim;
        if (s.words) {
            for (uint32_t i = 0; i < s.nwords;) {
                const uint32_t head = s.words[i++], n = head >> 18 & 0x7FF;
                for (uint32_t k = 0; k < n; k++, i++) {
                    if ((head & 0x1FFC) == 0x17FC) { if (s.words[i]) *prim = s.words[i] == GXB_PRIM_TRIANGLES ? GX_TRIANGLES : GX_TRIANGLESTRIP; }
                    else if ((head & 0x1FFC) == 0x1800) order->push_back(s.words[i] & 0xFFFF), order->push_back(s.words[i] >> 16);
                    else if ((head & 0x1FFC) == 0x1808) order->push_back(s.words[i]);
                    else fail("a word in a mesh that isn't an index", (long)i);
                }
            }
            for (uint32_t i : *order) most = std::max(most, i + 1);
        } else {
            for (uint32_t i = 0; i < s.count; i++) order->push_back(i);
        }
        std::vector<Vertex> out;
        for (uint32_t i = 0; i < most; i++) {
            const uint8_t* const p = chip->m.fetch(s.gpu + i * s.stride, s.stride);
            Vertex v = {};
            const auto has = [&](unsigned slot) { return s.format[slot] != GXB_NV_OFF; };
            const unsigned pt = s.format[0] & 15, pn = s.format[0] >> 4;
            const double fraction = pow(2, -(double)s.pos_frac);
            for (unsigned k = 0; k < 3; k++) v.pos[k] = part(p + s.offset[0], pt, k) * fraction;
            v.pos[3] = 1;
            v.slot = s.attrs & GXB_GX_PNMTXIDX && pn == 4 ? (int)part(p + s.offset[0], pt, 3) / 3 : 0;
            v.has_nrm = has(GXB_SLOT_NRM);
            if (v.has_nrm && (s.format[GXB_SLOT_NRM] & 15) == 6) {
                uint32_t w;
                memcpy(&w, p + s.offset[GXB_SLOT_NRM], 4);
                v.nrm = {{((int32_t)(w << 21) >> 21) / 1023.0, ((int32_t)(w << 10) >> 21) / 1023.0, ((int32_t)w >> 22) / 511.0}};
            } else if (v.has_nrm) {
                for (unsigned k = 0; k < 3; k++) v.nrm[k] = part(p + s.offset[GXB_SLOT_NRM], s.format[GXB_SLOT_NRM] & 15, k);
            }
            for (unsigned c = 0; c < 2; c++)
                for (unsigned k = 0; k < 4; k++) v.col[c][k] = has(GXB_SLOT_COL0 + c) ? part(p + s.offset[GXB_SLOT_COL0 + c], 4, k) : 1;
            for (unsigned t = 0; t < 8; t++)
                for (unsigned k = 0; k < 2 && has(GXB_SLOT_TEX(t)); k++)
                    v.tex[t][k] = part(p + s.offset[GXB_SLOT_TEX(t)], s.format[GXB_SLOT_TEX(t)] & 15, k) * (s.tex_frac ? pow(2, -(double)s.tex_frac[t]) : 1);
            out.push_back(v);
        }
        if (shape) shape(s, out);
        return out;
    }

    /* ---- a vertex on the screen ---- */
    Corner project(const Vertex& v, const Source& s) const {
        Corner c = {};
        const bool own = s.attrs & GXB_GX_PNMTXIDX;
        const unsigned index = own ? (unsigned)v.slot * 3 : hw.mtx_index[0] & 63;
        const float* const pm = own && v.slot >= 10 ? hw.extra_pos[v.slot - 10][0] : mtx(XF_MTX + index * 4);
        const float* const nm = own && v.slot >= 10 ? hw.extra_nrm[v.slot - 10][0] : mtx(XF_NRM + (index & 31) * 3);
        double eye[4] = {times(pm, v.pos), times(pm + 4, v.pos), times(pm + 8, v.pos), 1};
        const uint32_t* const x = hw.xf;
        const auto f = [&](unsigned at) { return (double)as_float(x[at]); };
        const bool flat = x[0x26];
        c.w = flat ? 1 : -eye[2];
        if (!c.w) c.w = -1e-9;
        const double cx = f(0x20) * eye[0] + f(0x21) * (flat ? 1 : eye[2]), cy = f(0x22) * eye[1] + f(0x23) * (flat ? 1 : eye[2]), cz = f(0x24) * eye[2] + f(0x25);
        const double left = bits(hw.bp[0x59], 0, 10) * 2.0, top = bits(hw.bp[0x59], 10, 10) * 2.0;
        c.x = hw.target.x + (f(0x1D) - left + f(0x1A) * cx / c.w) * hw.target.sx;
        c.y = hw.target.y + (f(0x1E) - top + f(0x1B) * cy / c.w) * hw.target.sy;
        c.z = (f(0x1F) + f(0x1C) * cz / c.w) / 16777216.0;

        /* light */
        Vec n = {{0, 0, 0}};
        for (unsigned i = 0; i < 3; i++) for (unsigned k = 0; k < 3; k++) n[i] += (double)nm[i * 3 + k] * v.nrm[k];
        const double len = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (len > 0) for (double& k : n) k /= len;
        for (unsigned chan = 0; chan < 2; chan++)
            for (unsigned a = 0; a < 2; a++) {        /* color, then alpha */
                const uint32_t v4 = x[0x0E + chan + a * 2], mat = x[0x0C + chan], amb = x[0x0A + chan];
                const unsigned from = a ? 3 : 0, to = a ? 4 : 3, lights = bits(v4, 2, 4) | bits(v4, 11, 4) << 4;
                double sum[4] = {1, 1, 1, 1};
                const auto reg = [](uint32_t w, unsigned k) { return (w >> (24 - k * 8) & 255) / 255.0; };
                if (v4 >> 1 & 1) {
                    for (unsigned k = from; k < to; k++) sum[k] = v4 >> 6 & 1 ? v.col[chan][k] : reg(amb, k);
                    for (unsigned l = 0; l < 8; l++) {
                        if (!(lights >> l & 1)) continue;
                        const uint32_t* const w = hw.xfm + XF_LIGHT + l * 16;
                        const auto g = [&](unsigned at) { return (double)as_float(w[at]); };
                        Vec to_light = {{g(10) - eye[0], g(11) - eye[1], g(12) - eye[2]}};
                        const double d2 = to_light[0] * to_light[0] + to_light[1] * to_light[1] + to_light[2] * to_light[2], d = sqrt(d2);
                        for (double& k : to_light) k /= d > 0 ? d : 1;
                        double much = 1;
                        if (v4 >> 9 & 1) {
                            if (!(v4 >> 10 & 1)) fail("specular light isn't in this reference");
                            const double cs = std::max(0.0, to_light[0] * g(13) + to_light[1] * g(14) + to_light[2] * g(15));
                            const double k = g(7) + g(8) * d + g(9) * d2;
                            much = std::max(0.0, g(4) + g(5) * cs + g(6) * cs * cs) / (k != 0 ? k : 1);
                        }
                        const double facing = n[0] * to_light[0] + n[1] * to_light[1] + n[2] * to_light[2];
                        const unsigned how = bits(v4, 7, 2);
                        if (how) much *= how == 2 ? std::max(0.0, facing) : facing;
                        for (unsigned k = from; k < to; k++) sum[k] += much * reg(w[3], k);
                    }
                }
                for (unsigned k = from; k < to; k++) c.col[chan][k] = std::min(1.0, std::max(0.0, sum[k])) * (v4 & 1 ? v.col[chan][k] : reg(mat, k));
            }

        /* texture coordinates */
        for (unsigned t = 0; t < 8; t++) {
            const uint32_t gen = x[0x40 + t], dual = x[0x50 + t];
            const unsigned src = bits(gen, 7, 4);
            double in[4] = {0, 0, 1, 1}, out[3];
            if (bits(gen, 4, 3) >= 2) { c.st[t][0] = c.col[bits(gen, 4, 1)][0], c.st[t][1] = c.col[bits(gen, 4, 1)][1], c.st[t][2] = 1; continue; }
            if (src == 0) for (unsigned k = 0; k < 3; k++) in[k] = v.pos[k];
            else if (src == 1) for (unsigned k = 0; k < 3; k++) in[k] = v.nrm[k];
            else if (src >= 5 && src <= 12) in[0] = v.tex[src - 5][0], in[1] = v.tex[src - 5][1];
            else fail("a source of coordinates that isn't in this reference", (long)src);
            const unsigned at = bits(hw.mtx_index[t >> 2], t < 4 ? 6 + t * 6 : (t - 4) * 6, 6);
            for (unsigned k = 0; k < 3; k++) out[k] = at == 60 ? in[k] : k == 2 && !(gen >> 1 & 1) ? 1 : times(mtx(XF_MTX + at * 4 + k * 4), in);
            if (at == 60 && !(gen >> 1 & 1)) out[2] = 1;
            if (bits(dual, 0, 6) != 61) {
                if (bits(dual, 8, 1)) { const double l = sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]); for (double& k : out) k /= l; }
                const double again[4] = {out[0], out[1], out[2], 1};
                for (unsigned k = 0; k < 3; k++) out[k] = times(mtx(XF_POST + bits(dual, 0, 6) * 4 + k * 4), again);
            }
            for (unsigned k = 0; k < 3; k++) c.st[t][k] = out[k];
        }
        return c;
    }

    /* ---- a pixel ---- */
    tev::State tev_state() const {
        const uint32_t* const b = hw.bp;
        tev::State s = {};
        s.nstages = (uint8_t)(bits(b[0], 10, 4) + 1);
        s.acomp = (uint8_t)(bits(b[0xF3], 16, 3) | bits(b[0xF3], 19, 3) << 4), s.alogic = (uint8_t)bits(b[0xF3], 22, 2);
        s.aref0 = (uint8_t)b[0xF3], s.aref1 = (uint8_t)(b[0xF3] >> 8);
        const auto swap = [&](unsigned n) { return (uint8_t)((b[0xF6 + n * 2] & 15) | (b[0xF7 + n * 2] & 15) << 4); };
        for (unsigned i = 0; i < s.nstages; i++) {
            tev::Stage& t = s.st[i];
            const uint32_t c = b[0xC0 + i * 2], a = b[0xC1 + i * 2], order = b[0x28 + i / 2] >> (i & 1 ? 12 : 0), sel = b[0xF6 + i / 2] >> (i & 1 ? 14 : 4);
            t.c_ab = (uint8_t)(bits(c, 12, 4) | bits(c, 8, 4) << 4), t.c_cd = (uint8_t)(bits(c, 4, 4) | bits(c, 0, 4) << 4);
            t.a_ab = (uint8_t)(bits(a, 13, 3) | bits(a, 10, 3) << 4), t.a_cd = (uint8_t)(bits(a, 7, 3) | bits(a, 4, 3) << 4);
            const auto one = [](uint32_t v, uint8_t* out) {
                const bool compares = bits(v, 16, 2) == 3;
                *out = (uint8_t)((compares ? 0 : bits(v, 16, 2) | bits(v, 20, 2) << 2) | bits(v, 19, 1) << 4 | bits(v, 22, 2) << 5);
                return compares ? 8 + bits(v, 20, 2) * 2 + bits(v, 18, 1) : bits(v, 18, 1);
            };
            t.op = (uint8_t)(one(c, &t.c_out) | one(a, &t.a_out) << 4);
            t.kcsel = (uint8_t)bits(sel, 0, 5), t.kasel = (uint8_t)bits(sel, 5, 5);
            t.tex = bits(order, 6, 1) ? (uint8_t)i : (uint8_t)0xFF;          /* GxInputs.tex's place: one for each stage here */
            const unsigned ras = bits(order, 7, 3);
            t.ras = ras < 2 ? (uint8_t)(4 + ras) : 6;
            t.ras_swz = swap(bits(a, 0, 2)), t.tex_swz = swap(bits(a, 2, 2));
        }
        return s;
    }
    /* GXSetIndTexMtx's numbers as the chip has them: 11 bits each, and how far to shift */
    void bend(unsigned stage, const double st[8][3], double* s, double* t) {      /* texels, in 1/128 */
        const uint32_t ind = hw.bp[0x10 + stage];
        if (!bits(hw.bp[0], 16, 3) || (!bits(ind, 9, 4) && !bits(ind, 13, 6) && !bits(ind, 20, 1))) return;
        const unsigned order = bits(hw.bp[0x27], (ind & 3) * 6, 6), map = order & 7, coord = order >> 3, id = bits(ind, 9, 4);
        const uint32_t scales = hw.bp[0x25 + (ind >> 1 & 1)] >> (ind & 1) * 8;
        if (bits(ind, 2, 2) || bits(ind, 20, 1) || id > 3) fail("an indirect stage that isn't in this reference", (long)ind);
        const double u = st[coord][0] / st[coord][2] * ((hw.bp[0x30 + coord * 2] & 0xFFFF) + 1) / (1 << (scales & 15));
        const double v = st[coord][1] / st[coord][2] * ((hw.bp[0x31 + coord * 2] & 0xFFFF) + 1) / (1 << (scales >> 4 & 15));
        const Rgba c = sample(image(map), hw.bp[map_reg(0x80, map)], u, v);
        const int in[3] = {c[3] - (ind >> 4 & 1 ? 128 : 0), c[2] - (ind >> 5 & 1 ? 128 : 0), c[1] - (ind >> 6 & 1 ? 128 : 0)};
        if (bits(ind, 13, 3) == 6) *s = 0;
        if (bits(ind, 16, 3) == 6) *t = 0;
        if (!id) return;
        long out[2] = {};
        unsigned scale = 0;
        for (unsigned k = 0; k < 3; k++) {
            const uint32_t r = hw.bp[6 + (id - 1) * 3 + k];
            out[0] += (long)((int32_t)(r << 21) >> 21) * in[k], out[1] += (long)((int32_t)(r << 10) >> 21) * in[k];
            scale |= bits(r, 22, 2) << k * 2;
        }
        const int shift = 17 - (int)scale;
        for (long& o : out) o >>= 3, o = shift >= 0 ? o >> shift : o * (1l << -shift);
        *s += (double)out[0], *t += (double)out[1];
        most_bend = std::max({most_bend, fabs((double)out[0]) / 128, fabs((double)out[1]) / 128});
    }
    void pixel(const tev::State& state, size_t i, double z, const double st[8][3], const double col[2][4]) {
        const uint32_t* const b = hw.bp;
        if (b[0x40] & 1) {
            const unsigned how = bits(b[0x40], 1, 3);
            const bool same = fabs(z - depth[i]) < 1e-6;
            if (same && z < 0.999999 && how != 3 && how != 7) edge[i] = 1;
            if (!(how & (same ? 2 : z < depth[i] ? 1 : 4))) return;
        }
        GxInputs in = {};
        for (unsigned n = 0; n < state.nstages; n++) {
            if (state.st[n].tex == 0xFF) continue;
            const uint32_t order = b[0x28 + n / 2] >> (n & 1 ? 12 : 0);
            const unsigned map = order & 7, coord = bits(order, 3, 3);
            double s = floor(st[coord][0] / st[coord][2] * ((b[0x30 + coord * 2] & 0xFFFF) + 1) * 128), t = floor(st[coord][1] / st[coord][2] * ((b[0x31 + coord * 2] & 0xFFFF) + 1) * 128);
            bend(n, st, &s, &t);
            const Rgba c = sample(image(map), b[map_reg(0x80, map)], s / 128, t / 128);
            for (int k = 0; k < 4; k++) in.tex[n][k] = (uint8_t)c[(size_t)k];
        }
        for (int c = 0; c < 2; c++) for (int k = 0; k < 4; k++) in.ras[c][k] = (uint8_t)(col[c][k] * 255 + 0.5);
        memcpy(in.reg, hw.reg, sizeof in.reg), memcpy(in.konst, hw.konst, sizeof in.konst);
        const GxOutput o = gx_model::run(state, in);
        const int a = o.color[3];
        for (int near = -3; near <= 3; near++)
            if (gx_model::alpha_pass(state, std::min(255, std::max(0, a + near))) != o.pass) edge[i] = 1;
        if (!o.pass) return;
        if (bits(b[0x40], 4, 1) && b[0x40] & 1) depth[i] = z;
        if (!bits(b[0x41], 3, 1)) return;
        drawn++;
        for (size_t k = 0; k < 3; k++) {
            const int src = o.color[k], dst = color[i][k];
            if (!(b[0x41] & 1)) { color[i][k] = src; continue; }
            const auto factor = [&](unsigned f, int other) {
                const double v = f < 2 ? f : f < 4 ? other / 255.0 : f < 6 ? a / 255.0 : 1;
                return f >= 2 && f & 1 ? 1 - v : v;
            };
            const double v = bits(b[0x41], 11, 1) ? dst - src : src * factor(bits(b[0x41], 8, 3), dst) + dst * factor(bits(b[0x41], 5, 3), src);
            color[i][k] = (int)std::min(255.0, std::max(0.0, floor(v + 0.5)));
        }
    }
    /* What is behind the eye goes. x, y and z are divided by w already */
    void triangle(const tev::State& state, const Corner& a, const Corner& b, const Corner& c) {
        const Corner* const v[3] = {&a, &b, &c};
        const double eye = 1e-3;
        if (a.w >= eye && b.w >= eye && c.w >= eye) return inside(state, a, b, c);
        std::vector<Corner> out;
        for (int i = 0; i < 3; i++) {
            const Corner &p = *v[i], &q = *v[(i + 1) % 3];
            if (p.w >= eye) out.push_back(p);
            if ((p.w >= eye) == (q.w >= eye)) continue;
            const double k = (eye - p.w) / (q.w - p.w);
            const auto divided = [&](double x, double y) { return (x * p.w + (y * q.w - x * p.w) * k) / eye; };
            const auto mixed = [&](double x, double y) { return x + (y - x) * k; };
            Corner m;
            m.x = divided(p.x, q.x), m.y = divided(p.y, q.y), m.z = divided(p.z, q.z), m.w = eye;
            for (int n = 0; n < 8; n++) for (int j = 0; j < 3; j++) m.st[n][j] = mixed(p.st[n][j], q.st[n][j]);
            for (int n = 0; n < 2; n++) for (int j = 0; j < 4; j++) m.col[n][j] = mixed(p.col[n][j], q.col[n][j]);
            out.push_back(m);
        }
        for (size_t i = 1; i + 1 < out.size(); i++) inside(state, out[0], out[i], out[i + 1]);
    }
    void inside(const tev::State& state, const Corner& a, const Corner& b, const Corner& c) {
        const double area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);       /* above 0: clockwise, GX's front */
        const unsigned cull = bits(hw.bp[0], 14, 2);
        if (fabs(area) < 1e-9 || (cull & 1 && area < 0) || (cull & 2 && area > 0)) return;
        const Corner* const at[3] = {&a, &b, &c};
        const double turn = area > 0 ? 1 : -1;
        const double ox = hw.target.x - bits(hw.bp[0x59], 0, 10) * 2.0 * hw.target.sx, oy = hw.target.y - bits(hw.bp[0x59], 10, 10) * 2.0 * hw.target.sy;
        const int l = std::max(0, (int)lround(ox + bits(hw.bp[0x20], 12, 11) * hw.target.sx)), r = std::min(wide, (int)lround(ox + (bits(hw.bp[0x21], 12, 11) + 1) * hw.target.sx));
        const int t = std::max(0, (int)lround(oy + bits(hw.bp[0x20], 0, 11) * hw.target.sy)), m = std::min(tall, (int)lround(oy + (bits(hw.bp[0x21], 0, 11) + 1) * hw.target.sy));
        const int x0 = std::max(l, (int)floor(std::max(-1e6, std::min({a.x, b.x, c.x}))) - 1), x1 = std::min(r - 1, (int)ceil(std::min(1e6, std::max({a.x, b.x, c.x}))) + 1);
        const int y0 = std::max(t, (int)floor(std::max(-1e6, std::min({a.y, b.y, c.y}))) - 1), y1 = std::min(m - 1, (int)ceil(std::min(1e6, std::max({a.y, b.y, c.y}))) + 1);
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                const double px = x + 0.5, py = y + 0.5;
                double k[3];
                bool in = true, near = true, hair = false;
                for (int i = 0; i < 3; i++) {
                    const Corner &p = *at[(i + 1) % 3], &q = *at[(i + 2) % 3];
                    const double e = ((q.x - p.x) * (py - p.y) - (q.y - p.y) * (px - p.x)) * turn, off = e / std::max(1e-9, hypot(q.x - p.x, q.y - p.y));
                    k[i] = e / fabs(area), in &= off >= 0, near &= off > -0.03, hair |= off < 0.03;
                }
                const size_t i = (size_t)(y * wide + x);
                if (near && hair) edge[i] = 1;
                if (!in) continue;
                const double z = k[0] * a.z + k[1] * b.z + k[2] * c.z;
                double st[8][3], col[2][4], all = 0;
                for (int n = 0; n < 3; n++) k[n] /= at[n]->w, all += k[n];
                for (double& n : k) n /= all;
                for (int n = 0; n < 8; n++) for (int j = 0; j < 3; j++) st[n][j] = k[0] * a.st[n][j] + k[1] * b.st[n][j] + k[2] * c.st[n][j];
                for (int n = 0; n < 2; n++) for (int j = 0; j < 4; j++) col[n][j] = k[0] * a.col[n][j] + k[1] * b.col[n][j] + k[2] * c.col[n][j];
                pixel(state, i, z, st, col);
            }
    }
    void draw(const Source& s) {
        if (!on) return;
        draws++;
        for (Image& i : copied) i = Image{};
        if (bits(hw.bp[0xF1], 21, 3)) fail("fog isn't in this reference");
        std::vector<uint32_t> n;
        unsigned prim;
        const std::vector<Vertex> v = fetch(s, &n, &prim);
        std::vector<Corner> c;
        for (const Vertex& one : v) c.push_back(project(one, s));
        const tev::State state = tev_state();
        const auto tri = [&](size_t x, size_t y, size_t z) { triangle(state, c[n[x]], c[n[y]], c[n[z]]); };
        const size_t count = n.size();
        if (prim == GX_TRIANGLES) for (size_t i = 0; i + 2 < count; i += 3) tri(i, i + 1, i + 2);
        else if (prim == GX_TRIANGLESTRIP) for (size_t i = 0; i + 2 < count; i++) i & 1 ? tri(i + 1, i, i + 2) : tri(i, i + 1, i + 2);
        else if (prim == GX_TRIANGLEFAN) for (size_t i = 1; i + 1 < count; i++) tri(0, i, i + 1);
        else if (prim == GX_QUADS) for (size_t i = 0; i + 3 < count; i += 4) tri(i, i + 1, i + 2), tri(i, i + 2, i + 3);
        else fail("a primitive that isn't in this reference", (long)prim);
    }

    /* How ours differs. Returns the pixels that are off by more than `allowed` */
    struct Difference { int wrong = 0, worst = 0, edges = 0, first = -1; double mean = 0; };
    Difference compare(const picture::Screen& ours, uint32_t surface, int allowed) const {
        Difference d;
        int seen = 0;
        for (int y = 0; y < tall; y++)
            for (int x = 0; x < wide; x++) {
                const size_t i = (size_t)(y * wide + x);
                if (edge[i]) { d.edges++; continue; }
                const picture::Rgba8 g = ours.look(surface, x, y);
                const int off = std::max({abs(g.r - color[i][0]), abs(g.g - color[i][1]), abs(g.b - color[i][2])});
                d.worst = std::max(d.worst, off), d.mean += off, seen++;
                if (off > allowed && !d.wrong++) d.first = (int)i;
            }
        d.mean /= seen ? seen : 1;
        return d;
    }
    void save(const std::string& path) const {
        FILE* const f = fopen(path.c_str(), "wb");
        fprintf(f, "P6 %d %d 255\n", wide, tall);
        for (const Rgba& c : color) for (size_t k = 0; k < 3; k++) fputc(c[k], f);
        fclose(f);
    }
};
inline Wii it;
}  // namespace wii

namespace gxb { namespace gx {
void draw(const Source& s) {
    if (draw_ready()) wii::it.draw(s);
    layer_draw(s);
}
} }
#endif

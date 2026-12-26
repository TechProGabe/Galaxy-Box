// SPDX-License-Identifier: GPL-3.0-or-later
//
// The pages of the graphics test. See gfx_test.h.
#include "nv2a/gfx_test.h"

#include <math.h>
#include <string.h>

#include "gxb/gpu.h"
#include "gxb/mesh.h"
#include "gxb/query.h"
#include "gxb/texture.h"
#include "gxb/water.h"
#include "nv2a/gfx_test_font.h"
#include "nv2a/nv2a.h"
#include "sdk/gx/backend.h"
#include "sdk/gx/gx_calls.h"

namespace gxb {
namespace nv2a {

namespace {

// --- memory and textures ------------------------------------------------------------------------------
TestMemory memory;
uint32_t used;
bool full;

uint8_t* take(uint32_t bytes, uint32_t* gpu) {
    used = (used + 127) & ~127u;      // the chip refuses a texture anywhere else
    if (used + bytes > memory.bytes) return full = true, nullptr;
    *gpu = memory.gpu + used;
    uint8_t* const p = memory.at + used;
    used += bytes;
    return p;
}

struct Rgba {
    uint8_t r, g, b, a;
};
constexpr Rgba kWhite = {255, 255, 255, 255}, kGray = {96, 96, 96, 255}, kBlack = {0, 0, 0, 255};
GXColor gx_color(Rgba c) { return GXColor{c.r, c.g, c.b, c.a}; }
uint8_t clamp8(float v) { return static_cast<uint8_t>(v <= 0 ? 0 : v >= 255 ? 255 : v + 0.5f); }
Rgba mix(Rgba a, Rgba b, float t) {
    const auto m = [t](uint8_t x, uint8_t y) { return clamp8(static_cast<float>(x) + static_cast<float>(y - x) * t); };
    return {m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), 255};
}

// Where texel x, y of a swizzled texture is: the bits of x and y in turn, x first, until the smaller side has no more.
uint32_t swizzled(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t at = 0, to = 1;
    for (uint32_t bit = 1; bit < w || bit < h; bit <<= 1) {
        if (bit < w) at |= x & bit ? to : 0, to <<= 1;
        if (bit < h) at |= y & bit ? to : 0, to <<= 1;
    }
    return at;
}
uint32_t log2_of(uint32_t v) {
    uint32_t n = 0;
    while (v > 1) v >>= 1, n++;
    return n;
}

enum Format { AY8 = 0x01, A1R5G5B5 = 0x02, A4R4G4B4 = 0x04, R5G6B5 = 0x05, A8R8G8B8 = 0x06, P8 = 0x0B, DXT1 = 0x0C, DXT5 = 0x0F, A8Y8 = 0x1A,
              LIN_R5G6B5 = 0x11, LIN_A8R8G8B8 = 0x12, LIN_AY8 = 0x1B };
uint32_t bytes_of(int f) { return f == AY8 || f == LIN_AY8 || f == P8 ? 1 : f == A8R8G8B8 || f == LIN_A8R8G8B8 ? 4 : 2; }

// A color as the format holds it, and what the texture unit makes of that. GX repeats the top bits as this does.
uint32_t pack(int f, Rgba c, Rgba* back) {
    const auto n = [](uint32_t v, int bits) { return (v * ((1u << bits) - 1) + 127) / 255; };
    const auto w = [](uint32_t v, int bits) { return static_cast<uint8_t>((v * 255 + ((1u << bits) - 1) / 2) / ((1u << bits) - 1)); };
    uint32_t r, g, b, a;
    switch (f) {
    case AY8: case LIN_AY8: *back = {c.r, c.r, c.r, c.r}; return c.r;
    case A8Y8: *back = {c.r, c.r, c.r, c.a}; return static_cast<uint32_t>(c.r | c.a << 8);
    case P8:                  // with GXB_TEX_PALETTE_IA4
        r = n(c.r, 4), a = n(c.a, 4);
        *back = {w(r, 4), w(r, 4), w(r, 4), w(a, 4)};
        return a << 4 | r;
    case R5G6B5: case LIN_R5G6B5:
        r = n(c.r, 5), g = n(c.g, 6), b = n(c.b, 5);
        *back = {w(r, 5), w(g, 6), w(b, 5), 255};
        return r << 11 | g << 5 | b;
    case A1R5G5B5:
        r = n(c.r, 5), g = n(c.g, 5), b = n(c.b, 5), a = c.a >> 7;
        *back = {w(r, 5), w(g, 5), w(b, 5), static_cast<uint8_t>(a * 255)};
        return a << 15 | r << 10 | g << 5 | b;
    case A4R4G4B4:
        r = n(c.r, 4), g = n(c.g, 4), b = n(c.b, 4), a = n(c.a, 4);
        *back = {w(r, 4), w(g, 4), w(b, 4), w(a, 4)};
        return a << 12 | r << 8 | g << 4 | b;
    }
    *back = c;
    return static_cast<uint32_t>(c.a) << 24 | static_cast<uint32_t>(c.r) << 16 | static_cast<uint32_t>(c.g) << 8 | c.b;
}

struct Texture {
    GxbTexture record;
    Rgba want[64];            // level 0 of an 8 x 8 texture, as the texture unit should return it
};

void describe(GxbTexture* t, int format, uint32_t w, uint32_t h, uint32_t levels, uint32_t gpu) {
    const bool linear = format >= LIN_R5G6B5 && format != A8Y8;
    *t = GxbTexture{};
    t->magic = GXB_TEX_MAGIC, t->version = GXB_TEX_VERSION, t->levels = static_cast<uint8_t>(levels);
    t->flags = linear ? GXB_TEX_LINEAR : 0;
    t->nv_format = 0x29u | static_cast<uint32_t>(format) << 8 | levels << 16 | (linear ? 0 : log2_of(w) << 20 | log2_of(h) << 24);
    if (linear) t->nv_control1 = ((w * bytes_of(format) + 63) & ~63u) << 16, t->nv_image_rect = w << 16 | h;
    t->rt_gpu_address = gpu;
    t->pixel_size = linear ? (t->nv_control1 >> 16) * h : format == DXT1 ? w * h / 2 : format == DXT5 ? w * h : w * h * bytes_of(format);
    if (levels > 1) t->pixel_size = (t->pixel_size * 4 - bytes_of(format)) / 3;        // down to one texel
    t->src_width = t->width = static_cast<uint16_t>(w), t->src_height = t->height = static_cast<uint16_t>(h);
    t->gx_palette = 0xFF;
}

void put_texel(uint8_t* p, uint32_t v, uint32_t bytes) {
    for (uint32_t i = 0; i < bytes; i++) p[i] = static_cast<uint8_t>(v >> i * 8);
}

// An uncompressed texture of one level
void make(Texture* t, int format, uint32_t w, uint32_t h, Rgba (*color)(uint32_t x, uint32_t y)) {
    const bool linear = format >= LIN_R5G6B5 && format != A8Y8;
    const uint32_t bytes = bytes_of(format), pitch = linear ? (w * bytes + 63) & ~63u : w * bytes;
    uint32_t gpu;
    uint8_t* const p = take(pitch * h, &gpu);
    if (!p) return;
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            Rgba back;
            const uint32_t v = pack(format, color(x, y), &back);
            put_texel(p + (linear ? y * pitch + x * bytes : swizzled(x, y, w, h) * bytes), v, bytes);
            if (w == 8 && h == 8) t->want[y * 8 + x] = back;
        }
    describe(&t->record, format, w, h, 1, gpu);
}

Rgba patches(uint32_t x, uint32_t y) {      // every channel differs from texel to texel
    return {static_cast<uint8_t>(x * 36), static_cast<uint8_t>(y * 36), static_cast<uint8_t>((x ^ y) * 36), static_cast<uint8_t>(255 - (x + y) * 14)};
}

// 8 x 8 texels in 4 blocks. All four codes of a DXT1 block and all eight alphas of a DXT5 block come up.
void make_dxt(Texture* t, bool with_alpha, bool gray) {
    uint32_t gpu;
    const uint32_t size = with_alpha ? 16 : 8;
    uint8_t* const p = take(4 * size, &gpu);
    if (!p) return;
    static const Rgba ends[4][2] = {{{255, 0, 0, 255}, {0, 0, 255, 255}}, {{255, 255, 0, 255}, {0, 130, 0, 255}},
                                    {{255, 255, 255, 255}, {0, 0, 0, 255}}, {{255, 130, 0, 255}, {66, 0, 132, 255}}};
    for (uint32_t block = 0; block < 4; block++) {
        Rgba c[4], a = ends[block][0], b = ends[block][1];
        if (gray) a.r = a.g = a.b = static_cast<uint8_t>(255 - block * 40), b.r = b.g = b.b = static_cast<uint8_t>(block * 20);
        const uint32_t v0 = pack(R5G6B5, a, &c[0]), v1 = pack(R5G6B5, b, &c[1]);   // v0 > v1: four colors
        c[2] = mix(c[0], c[1], 1 / 3.0f), c[3] = mix(c[0], c[1], 2 / 3.0f);
        uint32_t codes = 0;
        uint64_t alphas = 0;
        for (uint32_t i = 0; i < 16; i++) {
            const uint32_t x = i & 3, y = i >> 2, code = (x + y) & 3, acode = (x + y * 2) & 7;
            codes |= code << i * 2;
            alphas |= static_cast<uint64_t>(acode) << i * 3;
            Rgba& w = t->want[((block >> 1) * 4 + y) * 8 + (block & 1) * 4 + x];
            w = c[code];
            // alpha ends 255 and 31: code 0, 1, then six steps between
            if (with_alpha) w.a = clamp8(acode < 2 ? (acode ? 31.0f : 255.0f) : (255.0f * static_cast<float>(8 - acode) + 31.0f * static_cast<float>(acode - 1)) / 7);
            if (gray) w.a = w.b;
        }
        uint8_t* q = p + block * size;
        if (with_alpha) {
            put_texel(q, 255 | 31 << 8, 2);
            for (uint32_t i = 0; i < 6; i++) q[2 + i] = static_cast<uint8_t>(alphas >> i * 8);
            q += 8;
        }
        put_texel(q, v0 | v1 << 16, 4);
        put_texel(q + 4, codes, 4);
    }
    describe(&t->record, with_alpha ? DXT5 : DXT1, 8, 8, 1, gpu);
    if (gray) t->record.flags |= GXB_TEX_ALPHA_FROM_BLUE;
}

constexpr Rgba kLevel[6] = {{230, 40, 40, 255}, {230, 200, 40, 255}, {40, 200, 60, 255}, {40, 200, 220, 255}, {60, 60, 230, 255}, {220, 60, 220, 255}};

// 32 x 32, six levels, each of one color
void make_levels(Texture* t) {
    uint32_t gpu, bytes = 0;
    for (uint32_t s = 32; s; s >>= 1) bytes += s * s * 4;
    uint8_t* p = take(bytes, &gpu);
    if (!p) return;
    for (uint32_t level = 0; level < 6; level++) {
        Rgba back;
        const uint32_t v = pack(A8R8G8B8, kLevel[level], &back);
        for (uint32_t i = 0; i < (32u >> level) * (32u >> level); i++, p += 4) put_texel(p, v, 4);
    }
    describe(&t->record, A8R8G8B8, 32, 32, 6, gpu);
}

enum { T_FONT, T_AY8, T_A8Y8, T_565, T_1555, T_4444, T_8888, T_DXT1, T_DXT5, T_GRAY, T_LIN8888, T_LIN565, T_LIN8, T_PADDED, T_OBLONG, T_LEVELS, T_IA4, T_LOW, T_HIGH,
       T_STEPS, T_BRICKS, T_ADD, T_PUSH, T_FAR, T_LEAN, T_NORMALS, T_FINE, TEXTURES };
Texture textures[TEXTURES];

// --- drawing ------------------------------------------------------------------------------------------
constexpr int kLeft = 32, kTop = 24;        // what every television shows
constexpr int kHalf = 64, kHigh = 64;       // half of a cell's picture

enum { PLAIN, TEXTURED, LIT };              // vertex formats

void ortho() {
    const f32 m[4][4] = {{2 / 640.0f, 0, 0, -1}, {0, -2 / 480.0f, 0, 1}, {0, 0, -1, -1}, {0, 0, 0, 1}};
    GXSetProjection(m, GX_ORTHOGRAPHIC);
}
constexpr float kEye = 480, kNear = 1, kFar = 1000;      // pixels a unit is wide at distance 1
void perspective() {
    const f32 m[4][4] = {{kEye / 320, 0, 0, 0}, {0, kEye / 240, 0, 0}, {0, 0, -kNear / (kFar - kNear), -kFar * kNear / (kFar - kNear)}, {0, 0, -1, 0}};
    GXSetProjection(m, GX_PERSPECTIVE);
}

void vertices(int kind) {
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
    if (kind == LIT) GXSetVtxDesc(GX_VA_NRM, GX_DIRECT);
    GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT);
    if (kind == TEXTURED) GXSetVtxDesc(GX_VA_TEX0, GX_DIRECT);
}

// One stage that shows the vertex color, no tests, no blending
void plain() {
    vertices(PLAIN);
    GXSetNumTevStages(1), GXSetNumTexGens(0), GXSetNumChans(1), GXSetNumIndStages(0);
    GXSetTevDirect(GX_TEVSTAGE0);
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR0A0);
    GXSetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
    GXSetTevSwapMode(GX_TEVSTAGE0, GX_TEV_SWAP0, GX_TEV_SWAP0);
    GXSetChanCtrl(GX_COLOR0A0, GX_FALSE, GX_SRC_REG, GX_SRC_VTX, 0, GX_DF_NONE, GX_AF_NONE);
    GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY, GX_FALSE, GX_PTIDENTITY);
    GXSetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_COPY);
    GXSetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0);
    GXSetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    GXSetColorUpdate(GX_TRUE), GXSetAlphaUpdate(GX_TRUE);
    GXSetCullMode(GX_CULL_NONE);
    GXSetFog(GX_FOG_NONE, 0, 1, kNear, kFar, GXColor{0, 0, 0, 0});
    GXSetScissor(0, 0, 640, 480);
}

void corner(float x, float y, float depth, Rgba c) {
    GXPosition3f32(x, y, -depth);
    GXColor4u8(c.r, c.g, c.b, c.a);
}
// Colors of the left and the right edge
void slope(float x, float y, float w, float h, Rgba l, Rgba r, float depth = 0) {
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    corner(x, y, depth, l), corner(x + w, y, depth, r), corner(x + w, y + h, depth, r), corner(x, y + h, depth, l);
}
void box(float x, float y, float w, float h, Rgba c, float depth = 0) { slope(x, y, w, h, c, c, depth); }

void use(int map, const Texture& t, int wrap_s, int wrap_t, int min, int mag, float bias = 0, float max_lod = 10) {
    GXTexObj o;
    GXInitTexObj(&o, const_cast<GxbTexture*>(&t.record), t.record.src_width, t.record.src_height, GX_TF_RGBA8, wrap_s, wrap_t, min >= GX_NEAR_MIP_NEAR);
    GXInitTexObjLOD(&o, min, mag, 0, max_lod, bias, GX_FALSE, GX_FALSE, GX_ANISO_1);
    GXLoadTexObj(&o, map);
}
void use(int map, const Texture& t) { use(map, t, GX_CLAMP, GX_CLAMP, GX_NEAR, GX_NEAR); }

// Texture 0 as it is, or times the vertex color
void textured(int op = GX_REPLACE) {
    vertices(TEXTURED);
    GXSetNumTexGens(1);
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
    GXSetTevOp(GX_TEVSTAGE0, op);
}
void picture(float x, float y, float w, float h, float s0, float t0, float s1, float t1, Rgba c = kWhite) {
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    corner(x, y, 0, c), GXTexCoord2f32(s0, t0);
    corner(x + w, y, 0, c), GXTexCoord2f32(s1, t0);
    corner(x + w, y + h, 0, c), GXTexCoord2f32(s1, t1);
    corner(x, y + h, 0, c), GXTexCoord2f32(s0, t1);
}
void blended() { GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_COPY); }

void text(float x, float y, const char* line, Rgba c = kWhite, float size = 1) {
    plain();
    textured(GX_MODULATE);
    blended();
    use(0, textures[T_FONT]);
    unsigned n = 0;
    while (line[n] && n < 60) n++;
    if (!n) return;
    GXBegin(GX_QUADS, GX_VTXFMT0, static_cast<u16>(n * 4));
    for (unsigned i = 0; i < n; i++) {
        char ch = line[i];
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 32);
        const unsigned g = ch >= 0x20 && ch <= 0x5F ? static_cast<unsigned>(ch - 0x20) : 31;
        const float s = static_cast<float>(g & 15) / 16, t = static_cast<float>(g >> 4) / 4, l = x + static_cast<float>(i) * 12 * size;
        corner(l, y, 0, c), GXTexCoord2f32(s, t);
        corner(l + 12 * size, y, 0, c), GXTexCoord2f32(s + 6 / 128.0f, t);
        corner(l + 12 * size, y + 16 * size, 0, c), GXTexCoord2f32(s + 6 / 128.0f, t + 0.25f);
        corner(l, y + 16 * size, 0, c), GXTexCoord2f32(s, t + 0.25f);
    }
}

// --- cells ---------------------------------------------------------------------------------------------
enum { CELLS = 16 };
TestCell cells[CELLS];
unsigned ncells;

struct Place {
    float x, y;               // of the left half
    float right() const { return x + kHalf; }
};
Place cell(const char* label, int tolerance) {
    const unsigned i = ncells < CELLS ? ncells++ : CELLS - 1;
    const int x = kLeft + static_cast<int>(i & 3) * 144, y = kTop + 20 + static_cast<int>(i >> 2) * 84;
    text(static_cast<float>(x), static_cast<float>(y), label);
    cells[i] = {label, x, y + 17, kHalf, kHigh, tolerance};
    plain();
    return {static_cast<float>(x), static_cast<float>(y + 17)};
}
// The right half from an 8 x 8 picture, over what is there
void answer(Place p, const Rgba* want, const Rgba* over = nullptr) {
    for (int i = 0; i < 64; i++) {
        const Rgba c = over ? mix(*over, want[i], static_cast<float>(want[i].a) / 255) : want[i];
        box(p.right() + static_cast<float>(i & 7) * 8, p.y + static_cast<float>(i >> 3) * 8, 8, 8, {c.r, c.g, c.b, 255});
    }
}

// --- page: blend factors --------------------------------------------------------------------------------
constexpr Rgba kBand[4] = {{200, 60, 40, 255}, {40, 160, 220, 128}, {30, 30, 30, 0}, {120, 220, 90, 200}};
constexpr Rgba kSource = {180, 220, 90, 160};

void bands(float x, float y) {
    for (int i = 0; i < 4; i++) box(x, y + static_cast<float>(i) * 16, kHalf, 16, kBand[i]);
}
void answer_bands(Place p, Rgba (*f)(Rgba s, Rgba d, int which), int which) {
    plain();
    for (int i = 0; i < 4; i++) {
        Rgba c = f(kSource, kBand[i], which);
        c.a = 255;
        box(p.right(), p.y + static_cast<float>(i) * 16, kHalf, 16, c);
    }
}
float factor(int f, int s, int d, int sa, int da, bool of_source) {
    const float other = static_cast<float>(of_source ? d : s) / 255, a = static_cast<float>(sa) / 255, b = static_cast<float>(da) / 255;
    switch (f) {
    case GX_BL_ZERO: return 0;
    case GX_BL_ONE: return 1;
    case GX_BL_SRCCLR: return other;        // for the source factor GX calls this one DSTCLR
    case GX_BL_INVSRCCLR: return 1 - other;
    case GX_BL_SRCALPHA: return a;
    case GX_BL_INVSRCALPHA: return 1 - a;
    case GX_BL_DSTALPHA: return b;
    }
    return 1 - b;
}
Rgba blend(Rgba s, Rgba d, int which) {
    const int sf = which >> 4, df = which & 15;
    const auto one = [&](uint8_t x, uint8_t y) {
        return clamp8(static_cast<float>(x) * factor(sf, x, y, s.a, d.a, true) + static_cast<float>(y) * factor(df, x, y, s.a, d.a, false));
    };
    return {one(s.r, d.r), one(s.g, d.g), one(s.b, d.b), 255};
}
void blend_cell(const char* label, int sf, int df) {
    const Place p = cell(label, 3);
    bands(p.x, p.y);
    GXSetBlendMode(GX_BM_BLEND, sf, df, GX_LO_COPY);
    box(p.x, p.y, kHalf, kHigh, kSource);
    answer_bands(p, blend, sf << 4 | df);
}
void page_blend(float) {
    static const char* const src[8] = {"S*ZERO", "S*ONE", "S*DSTCLR", "S*INVDSTC", "S*SRCA", "S*INVSRCA", "S*DSTA", "S*INVDSTA"};
    static const char* const dst[8] = {"D*ZERO", "D*ONE", "D*SRCCLR", "D*INVSRCC", "D*SRCA", "D*INVSRCA", "D*DSTA", "D*INVDSTA"};
    for (int i = 0; i < 8; i++) blend_cell(src[i], i, i ? GX_BL_ZERO : GX_BL_ONE);
    for (int i = 0; i < 8; i++) blend_cell(dst[i], i ? GX_BL_ZERO : GX_BL_ONE, i);
}

// --- page: logic operations -----------------------------------------------------------------------------
Rgba logic(Rgba s, Rgba d, int op) {
    const auto one = [op](unsigned x, unsigned y) {
        unsigned v = 0;
        // GX numbers them so that bit 0 is the answer for 1,1, bit 1 for 1,0, bit 2 for 0,1 and bit 3 for 0,0
        for (unsigned bit = 0; bit < 8; bit++) {
            const unsigned a = x >> bit & 1, b = y >> bit & 1;
            v |= (static_cast<unsigned>(op) >> (a ? (b ? 0 : 1) : (b ? 2 : 3)) & 1) << bit;
        }
        return static_cast<uint8_t>(v);
    };
    return {one(s.r, d.r), one(s.g, d.g), one(s.b, d.b), 255};
}
void page_logic(float) {
    static const char* const names[16] = {"CLEAR", "AND", "REVAND", "COPY", "INVAND", "NOOP", "XOR", "OR",
                                          "NOR", "EQUIV", "INV", "REVOR", "INVCOPY", "INVOR", "NAND", "SET"};
    for (int i = 0; i < 16; i++) {
        const Place p = cell(names[i], 1);
        bands(p.x, p.y);
        GXSetBlendMode(GX_BM_LOGIC, GX_BL_ONE, GX_BL_ZERO, i);
        box(p.x, p.y, kHalf, kHigh, kSource);
        answer_bands(p, logic, i);
    }
}

// --- page: alpha compare --------------------------------------------------------------------------------
bool compares(int f, int a, int ref) {
    switch (f) {
    case GX_NEVER: return false;
    case GX_LESS: return a < ref;
    case GX_EQUAL: return a == ref;
    case GX_LEQUAL: return a <= ref;
    case GX_GREATER: return a > ref;
    case GX_NEQUAL: return a != ref;
    case GX_GEQUAL: return a >= ref;
    }
    return true;
}
void alpha_cell(const char* label, int f0, int r0, int op, int f1, int r1) {
    const Place p = cell(label, 1);
    const Rgba back = {30, 50, 150, 255};
    box(p.x, p.y, kHalf * 2, kHigh, back);
    GXSetAlphaCompare(f0, static_cast<u8>(r0), op, f1, static_cast<u8>(r1));
    for (int i = 0; i < 16; i++) box(p.x + static_cast<float>(i) * 4, p.y, 4, kHigh, {250, 220, 120, static_cast<uint8_t>(i * 17)});
    GXSetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0);
    for (int i = 0; i < 16; i++) {
        const bool a = compares(f0, i * 17, r0), b = compares(f1, i * 17, r1);
        const bool pass = op == GX_AOP_AND ? a && b : op == GX_AOP_OR ? a || b : op == GX_AOP_XOR ? a != b : a == b;
        if (pass) box(p.right() + static_cast<float>(i) * 4, p.y, 4, kHigh, {250, 220, 120, 255});
    }
}
Rgba subtract(Rgba s, Rgba d, int) {
    const auto one = [](int x, int y) { return static_cast<uint8_t>(y > x ? y - x : 0); };
    return {one(s.r, d.r), one(s.g, d.g), one(s.b, d.b), 255};
}
Rgba replace(Rgba s, Rgba, int) { return s; }
void page_alpha(float) {
    static const char* const names[8] = {"NEVER", "LESS", "EQUAL", "LEQUAL", "GREATER", "NEQUAL", "GEQUAL", "ALWAYS"};
    for (int i = 0; i < 8; i++) alpha_cell(names[i], i, 136, GX_AOP_AND, GX_ALWAYS, 0);
    alpha_cell("AND", GX_GEQUAL, 68, GX_AOP_AND, GX_GREATER, 136);
    alpha_cell("OR", GX_LESS, 68, GX_AOP_OR, GX_LEQUAL, 136);
    alpha_cell("XOR", GX_GREATER, 136, GX_AOP_XOR, GX_ALWAYS, 0);
    alpha_cell("XNOR", GX_GREATER, 136, GX_AOP_XNOR, GX_NEVER, 0);
    Place p = cell("SUBTRACT", 1);
    bands(p.x, p.y);
    GXSetBlendMode(GX_BM_SUBTRACT, GX_BL_ONE, GX_BL_ZERO, GX_LO_COPY);
    box(p.x, p.y, kHalf, kHigh, kSource);
    answer_bands(p, subtract, 0);
    p = cell("NO BLEND", 1);
    bands(p.x, p.y);
    box(p.x, p.y, kHalf, kHigh, kSource);
    answer_bands(p, replace, 0);
    p = cell("COLOR OFF", 1);
    bands(p.x, p.y);
    GXSetColorUpdate(GX_FALSE);
    box(p.x, p.y, kHalf, kHigh, kSource);
    GXSetColorUpdate(GX_TRUE);
    bands(p.right(), p.y);
    p = cell("ALPHA OFF", 3);              // the bands' own alpha must still be there
    bands(p.x, p.y);
    GXSetAlphaUpdate(GX_FALSE);
    box(p.x, p.y, kHalf, kHigh, kGray);
    GXSetAlphaUpdate(GX_TRUE);
    GXSetBlendMode(GX_BM_BLEND, GX_BL_DSTALPHA, GX_BL_ZERO, GX_LO_COPY);
    box(p.x, p.y, kHalf, kHigh, kWhite);
    plain();
    for (int i = 0; i < 4; i++) box(p.right(), p.y + static_cast<float>(i) * 16, kHalf, 16, {kBand[i].a, kBand[i].a, kBand[i].a, 255});
}

// --- page: fog and light ---------------------------------------------------------------------------------
float fog_amount(int type, float t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    switch (type) {
    case 4: return 1 - exp2f(-8 * t);
    case 5: return 1 - exp2f(-8 * t * t);
    case 6: return exp2f(-8 * (1 - t));
    case 7: return exp2f(-8 * (1 - t) * (1 - t));
    }
    return t;
}
void fog_cell(const char* label, int type) {
    const Place p = cell(label, 5);
    const Rgba near = {250, 230, 60, 255}, fog = {40, 60, 160, 255};
    const float start = 10, end = 60;
    perspective();
    GXSetFog(type, start, end, kNear, kFar, gx_color(fog));
    for (int i = 0; i < 8; i++) {          // 8 strips, each farther away, drawn larger so that all have the same size here
        const float d = 5 + static_cast<float>(i) * 8, k = d / kEye;
        GXBegin(GX_QUADS, GX_VTXFMT0, 4);
        const float l = (p.x + static_cast<float>(i) * 8 - 320) * k, r = l + 8 * k, t = (240 - p.y) * k, b = t - kHigh * k;
        corner(l, t, d, near), corner(r, t, d, near), corner(r, b, d, near), corner(l, b, d, near);
    }
    plain();
    ortho();
    for (int i = 0; i < 8; i++) {
        const float d = 5 + static_cast<float>(i) * 8;
        box(p.right() + static_cast<float>(i) * 8, p.y, 8, kHigh, mix(near, fog, fog_amount(type, (d - start) / (end - start))));
    }
}

struct V3 {
    float x, y, z;
};
V3 minus(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 unit(V3 a) {
    const float k = 1 / sqrtf(dot(a, a));
    return {a.x * k, a.y * k, a.z * k};
}

struct Lamp {
    V3 at;
    Rgba color;
    float a[3], k[3];         // GX's angle and distance curves
    V3 aim;
};
// GX's sum for one vertex: material * (ambient + lights)
Rgba lit(const Lamp* lamps, int n, bool curves, Rgba mat, Rgba amb, V3 at, V3 normal) {
    float sum[3] = {static_cast<float>(amb.r), static_cast<float>(amb.g), static_cast<float>(amb.b)};
    for (int i = 0; i < n; i++) {
        const Lamp& l = lamps[i];
        const V3 to = minus(l.at, at), dir = unit(to);
        float k = dot(dir, normal);
        if (k < 0) k = 0;
        if (curves) {
            const float d = sqrtf(dot(to, to)), c = dot(dir, l.aim), cosine = c > 0 ? c : 0;
            const float angle = l.a[0] + l.a[1] * cosine + l.a[2] * cosine * cosine;
            k *= (angle > 0 ? angle : 0) / (l.k[0] + l.k[1] * d + l.k[2] * d * d);
        }
        sum[0] += static_cast<float>(l.color.r) * k, sum[1] += static_cast<float>(l.color.g) * k, sum[2] += static_cast<float>(l.color.b) * k;
    }
    const auto one = [](float s, uint8_t m) { return clamp8((s > 255 ? 255 : s) * static_cast<float>(m) / 255); };
    return {one(sum[0], mat.r), one(sum[1], mat.g), one(sum[2], mat.b), 255};
}
void load_lamps(const Lamp* lamps, int n, bool curves, Rgba mat, Rgba amb) {
    for (int i = 0; i < n; i++) {
        const Lamp& l = lamps[i];
        GXLightObj o;
        memset(&o, 0, sizeof o);
        GXInitLightPos(&o, l.at.x, l.at.y, l.at.z);
        GXInitLightDir(&o, -l.aim.x, -l.aim.y, -l.aim.z);
        GXInitLightColor(&o, gx_color(l.color));
        GXInitLightAttn(&o, l.a[0], l.a[1], l.a[2], l.k[0], l.k[1], l.k[2]);
        GXLoadLightObjImm(&o, 1 << i);
    }
    GXSetChanAmbColor(GX_COLOR0A0, gx_color(amb));
    GXSetChanMatColor(GX_COLOR0A0, gx_color(mat));
    GXSetChanCtrl(GX_COLOR0A0, GX_TRUE, GX_SRC_REG, GX_SRC_REG, static_cast<u32>((1 << n) - 1), GX_DF_CLAMP, curves ? GX_AF_SPOT : GX_AF_NONE);
    GXSetChanCtrl(GX_ALPHA0, GX_FALSE, GX_SRC_REG, GX_SRC_REG, 0, GX_DF_NONE, GX_AF_NONE);
}
// A ball as an 8 x 8 grid of quads. The right one has its corners' colors from lit().
void ball(Place p, const Lamp* lamps, int n, bool curves) {
    const Rgba mat = {240, 230, 220, 255}, amb = {24, 24, 32, 255};
    const auto at = [&](int i, int k, V3* pos, V3* normal) {
        const float u = static_cast<float>(i) / 4 - 1, v = static_cast<float>(k) / 4 - 1;
        *normal = unit({u, v, 0.6f});
        *pos = {p.x + static_cast<float>(i) * 8, p.y + static_cast<float>(k) * 8, 0};
    };
    static const int ring[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    load_lamps(lamps, n, curves, mat, amb);
    vertices(LIT);
    GXBegin(GX_QUADS, GX_VTXFMT0, 256);
    for (int q = 0; q < 64; q++)
        for (const auto& r : ring) {
            V3 a, m;
            at((q & 7) + r[0], (q >> 3) + r[1], &a, &m);
            GXPosition3f32(a.x, a.y, a.z), GXNormal3f32(m.x, m.y, m.z), GXColor4u8(255, 0, 255, 255);
        }
    plain();
    GXBegin(GX_QUADS, GX_VTXFMT0, 256);
    for (int q = 0; q < 64; q++)
        for (const auto& r : ring) {
            V3 a, m;
            at((q & 7) + r[0], (q >> 3) + r[1], &a, &m);
            corner(a.x + kHalf, a.y, 0, lit(lamps, n, curves, mat, amb, a, m));
        }
}
void page_light(float) {
    fog_cell("FOG LINEAR", GX_FOG_PERSP_LIN);
    fog_cell("FOG EXP", GX_FOG_PERSP_EXP);
    fog_cell("FOG EXP2", 5);
    fog_cell("FOG REVEXP", 6);
    fog_cell("FOG REVEXP2", 7);
    const auto lamp = [](Place p, float x, float y, float z, Rgba c) {
        return Lamp{{p.x + 32 + x, p.y + 32 + y, z}, c, {1, 0, 0}, {1, 0, 0}, {0, 0, 1}};
    };
    Place p = cell("1 LIGHT", 4);
    Lamp l[3] = {lamp(p, -4000, -4000, 4000, kWhite)};
    ball(p, l, 1, false);
    p = cell("3 LIGHTS", 4);
    l[0] = lamp(p, -4000, -3000, 1500, {255, 40, 40, 255});
    l[1] = lamp(p, 4000, -3000, 1500, {40, 255, 40, 255});
    l[2] = lamp(p, 0, 5000, 1500, {60, 60, 255, 255});
    ball(p, l, 3, false);
    p = cell("NEAR LIGHT", 4);
    l[0] = lamp(p, 10, -8, 24, kWhite);
    l[0].k[2] = 1 / 900.0f;                // half as bright 30 pixels away
    ball(p, l, 1, true);
    p = cell("SPOT LIGHT", 5);
    l[0] = lamp(p, 0, 0, 40, {255, 240, 180, 255});
    l[0].a[0] = -4, l[0].a[1] = 5;         // full in the middle, dark from cosine 0.8 outward
    ball(p, l, 1, true);
    p = cell("COLOR MAT", 2);              // no lights: the color register, not the vertices' colors
    GXSetChanCtrl(GX_COLOR0A0, GX_FALSE, GX_SRC_REG, GX_SRC_REG, 0, GX_DF_NONE, GX_AF_NONE);
    GXSetChanMatColor(GX_COLOR0A0, GXColor{90, 200, 120, 255});
    box(p.x, p.y, kHalf, kHigh, {255, 0, 255, 255});
    plain();
    box(p.right(), p.y, kHalf, kHigh, {90, 200, 120, 255});
}

// --- page: texture formats --------------------------------------------------------------------------------
void format_cell(const char* label, const Texture& t, int tolerance) {
    const Place p = cell(label, tolerance);
    box(p.x, p.y, kHalf, kHigh, kGray);
    textured();
    blended();
    use(0, t);
    picture(p.x, p.y, kHalf, kHigh, 0, 0, 1, 1);
    plain();
    answer(p, t.want, &kGray);
}
void page_formats(float) {
    format_cell("AY8", textures[T_AY8], 3);
    format_cell("A8Y8", textures[T_A8Y8], 3);
    format_cell("R5G6B5", textures[T_565], 3);
    format_cell("A1R5G5B5", textures[T_1555], 3);
    format_cell("A4R4G4B4", textures[T_4444], 3);
    format_cell("A8R8G8B8", textures[T_8888], 3);
    format_cell("DXT1", textures[T_DXT1], 9);
    format_cell("DXT5", textures[T_DXT5], 9);
    format_cell("DXT1 GRAY", textures[T_GRAY], 9);
    format_cell("LINEAR 8888", textures[T_LIN8888], 3);
    format_cell("LINEAR 565", textures[T_LIN565], 3);
    format_cell("LINEAR AY8", textures[T_LIN8], 3);
    // stored 8 x 8, but the game only knows of 6 x 6
    Place p = cell("PADDED", 3);
    textured();
    use(0, textures[T_PADDED]);
    picture(p.x, p.y, 48, 48, 0, 0, 1, 1);
    plain();
    for (int i = 0; i < 36; i++) {
        Rgba c = textures[T_PADDED].want[i / 6 * 8 + i % 6];
        c.a = 255;
        box(p.right() + static_cast<float>(i % 6) * 8, p.y + static_cast<float>(i / 6) * 8, 8, 8, c);
    }
    p = cell("OBLONG 16X4", 3);
    textured();
    use(0, textures[T_OBLONG]);
    picture(p.x, p.y, kHalf, kHigh, 0, 0, 1, 1);
    plain();
    for (uint32_t i = 0; i < 64; i++) {
        const Rgba c = patches(i & 15, i >> 4);
        box(p.right() + static_cast<float>(i & 15) * 4, p.y + static_cast<float>(i >> 4) * 16, 4, 16, {c.r, c.g, c.b, 255});
    }
    format_cell("FONT IA4", textures[T_IA4], 3);
    // two sheets in the same bytes: the upper half shows one, the lower half the other
    p = cell("FONT 2 X I4", 3);
    box(p.x, p.y, kHalf, kHigh, kGray);
    textured();
    blended();
    Rgba two[64];
    for (int i = 0; i < 64; i++) two[i] = textures[i < 32 ? T_LOW : T_HIGH].want[i];
    use(0, textures[T_LOW]);
    picture(p.x, p.y, kHalf, kHigh / 2, 0, 0, 1, 0.5f);
    use(0, textures[T_HIGH]);
    picture(p.x, p.y + kHigh / 2, kHalf, kHigh / 2, 0, 0.5f, 1, 1);
    plain();
    answer(p, two, &kGray);
}

// --- page: sampling ---------------------------------------------------------------------------------------
// Strip i has 2^i texels to a pixel, times `more`
void level_strips(Place p, float more) {
    for (int i = 0; i < 6; i++) {
        const float n = more * static_cast<float>(1 << i) / 32;
        picture(p.x, p.y + static_cast<float>(i) * 10, kHalf, 10, 0, 0, kHalf * n, 10 * n);
    }
}
void level_answer(Place p, const int (&level)[6]) {
    plain();
    for (int i = 0; i < 6; i++) box(p.right(), p.y + static_cast<float>(i) * 10, kHalf, 10, kLevel[level[i]]);
}
void wrap_cell(const char* label, int s, int t) {
    const Place p = cell(label, 3);
    const auto wrapped = [](int i, int mode) {
        if (mode == GX_CLAMP) return i < 0 ? 0 : i > 7 ? 7 : i;
        const int k = i & 15;
        return mode == GX_REPEAT ? i & 7 : k < 8 ? k : 15 - k;
    };
    textured();
    use(0, textures[T_8888], s, t, GX_NEAR, GX_NEAR);
    picture(p.x, p.y, kHalf, kHigh, -0.5f, -0.5f, 1.5f, 1.5f);
    plain();
    for (int i = 0; i < 256; i++) {
        Rgba c = textures[T_8888].want[wrapped((i >> 4) - 4, t) * 8 + wrapped((i & 15) - 4, s)];
        c.a = 255;
        box(p.right() + static_cast<float>(i & 15) * 4, p.y + static_cast<float>(i >> 4) * 4, 4, 4, c);
    }
}
Rgba steps(uint32_t x, uint32_t) {
    static const Rgba c[4] = {{250, 40, 40, 255}, {250, 230, 60, 255}, {40, 90, 220, 255}, {240, 240, 240, 255}};
    return c[x & 3];
}
void page_sampling(float seconds) {
    const Texture& levels = textures[T_LEVELS];
    Place p = cell("MIPMAPS", 6);
    textured(), use(0, levels, GX_REPEAT, GX_REPEAT, GX_LIN_MIP_LIN, GX_LINEAR);
    level_strips(p, 1);
    level_answer(p, {0, 1, 2, 3, 4, 5});
    p = cell("LOD BIAS +1", 6);
    textured(), use(0, levels, GX_REPEAT, GX_REPEAT, GX_LIN_MIP_LIN, GX_LINEAR, 1);
    level_strips(p, 1);
    level_answer(p, {1, 2, 3, 4, 5, 5});
    p = cell("MAX LOD 2", 6);
    textured(), use(0, levels, GX_REPEAT, GX_REPEAT, GX_LIN_MIP_LIN, GX_LINEAR, 0, 2);
    level_strips(p, 1);
    level_answer(p, {0, 1, 2, 2, 2, 2});
    p = cell("NEAREST MIP", 2);             // a fifth past each level, so that rounding is not in doubt
    textured(), use(0, levels, GX_REPEAT, GX_REPEAT, GX_NEAR_MIP_NEAR, GX_LINEAR);
    level_strips(p, 1.15f);
    level_answer(p, {0, 1, 2, 3, 4, 5});
    p = cell("BASE LEVEL", 2);
    textured(), use(0, levels, GX_REPEAT, GX_REPEAT, GX_LINEAR, GX_LINEAR);
    level_strips(p, 1);
    level_answer(p, {0, 0, 0, 0, 0, 0});
    wrap_cell("CLAMP", GX_CLAMP, GX_CLAMP);
    wrap_cell("REPEAT", GX_REPEAT, GX_REPEAT);
    wrap_cell("MIRROR", GX_MIRROR, GX_MIRROR);
    wrap_cell("REPEAT S", GX_REPEAT, GX_CLAMP);
    p = cell("NEAREST", 2);
    textured(), use(0, textures[T_STEPS]);
    picture(p.x, p.y, kHalf, kHigh, 0, 0, 1, 1);
    plain();
    for (uint32_t i = 0; i < 4; i++) box(p.right() + static_cast<float>(i) * 16, p.y, 16, kHigh, steps(i, 0));
    p = cell("SMOOTH", 5);
    textured(), use(0, textures[T_STEPS], GX_CLAMP, GX_CLAMP, GX_LINEAR, GX_LINEAR);
    picture(p.x, p.y, kHalf, kHigh, 0, 0, 1, 1);
    plain();
    box(p.right(), p.y, 8, kHigh, steps(0, 0)), box(p.right() + 56, p.y, 8, kHigh, steps(3, 0));
    for (uint32_t i = 0; i < 3; i++) slope(p.right() + 8 + static_cast<float>(i) * 16, p.y, 16, kHigh, steps(i, 0), steps(i + 1, 0));
    // the matrix turns the picture a quarter to the right and moves it by whole texels
    p = cell("TEX MATRIX", 3);
    const int shift = static_cast<int>(seconds * 4) & 7;
    const f32 turn[2][4] = {{0, 1, 0, static_cast<f32>(shift) / 8}, {-1, 0, 0, 1}};
    textured(), use(0, textures[T_8888], GX_REPEAT, GX_REPEAT, GX_NEAR, GX_NEAR);
    GXLoadTexMtxImm(turn, GX_TEXMTX0, GX_MTX2x4);
    GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_TEXMTX0, GX_FALSE, GX_PTIDENTITY);
    picture(p.x, p.y, kHalf, kHigh, 0, 0, 1, 1);
    plain();
    Rgba want[64];
    for (int i = 0; i < 64; i++) want[i] = textures[T_8888].want[(7 - (i & 7)) * 8 + (((i >> 3) + shift) & 7)], want[i].a = 255;
    answer(p, want);
}

// --- page: TEV, depth, copies --------------------------------------------------------------------------------
void tev_answer(Place p, Rgba (*f)(Rgba texel, int column)) {
    plain();
    Rgba want[64];
    for (int i = 0; i < 64; i++) want[i] = f(textures[T_8888].want[i], i & 7), want[i].a = 255;
    answer(p, want);
}
void stage(int s, int a, int b, int c, int d, int op, int bias, int scale) {
    GXSetTevColorIn(s, a, b, c, d);
    GXSetTevColorOp(s, op, bias, scale, GX_TRUE, GX_TEVPREV);
    GXSetTevAlphaIn(s, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_RASA);
    GXSetTevAlphaOp(s, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
}
void draw_texture(Place p, Rgba c = kWhite) { picture(p.x, p.y, kHalf, kHigh, 0, 0, 1, 1, c); }

char copy_name[2][32];        // addresses stand for the copies, as in the game
void copy_cell(const char* label, bool half) {
    const Place p = cell(label, 3);
    Rgba want[64];
    for (uint32_t i = 0; i < 64; i++) want[i] = patches(i & 7, i >> 3), want[i].a = 255;
    answer({p.x - kHalf, p.y}, want);
    GXSetTexCopySrc(static_cast<u16>(p.x), static_cast<u16>(p.y), kHalf, kHigh);
    const u16 size = half ? kHalf / 2 : kHalf;
    GXSetTexCopyDst(size, size, GX_TF_RGBA8, half);
    GXCopyTex(copy_name[half], GX_FALSE);
    box(p.x, p.y, kHalf, kHigh, {200, 0, 200, 255});       // must disappear
    GXTexObj o;
    GXInitTexObj(&o, copy_name[half], size, size, GX_TF_RGBA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GXInitTexObjLOD(&o, GX_NEAR, GX_NEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
    GXLoadTexObj(&o, GX_TEXMAP0);
    textured();
    draw_texture(p);
    plain();
    answer(p, want);
}
// T_8888, repeated, moved by offsets from another texture. Its texels count from 128
constexpr int kPush[4][2] = {{-32, 0}, {0, 32}, {32, 0}, {0, -32}};       // in T_PUSH, by quarter
void bent(int map, const f32 matrix[2][3]) {
    textured(), use(0, textures[T_8888], GX_REPEAT, GX_REPEAT, GX_NEAR, GX_NEAR), use(1, textures[map]);
    GXSetNumIndStages(1);
    GXSetIndTexOrder(0, GX_TEXCOORD0, GX_TEXMAP1), GXSetIndTexCoordScale(0, 0, 0), GXSetIndTexMtx(1, matrix, 0);
    GXSetTevIndWarp(GX_TEVSTAGE0, 0, GX_TRUE, GX_FALSE, 1);
}
Rgba moved(int x, int y) { return textures[T_8888].want[(y & 7) * 8 + (x & 7)]; }
void moved_answer(Place p, Rgba (*f)(int x, int y)) {
    plain();
    Rgba want[64];
    for (int i = 0; i < 64; i++) want[i] = f(i & 7, i >> 3), want[i].a = 255;
    answer(p, want);
}
void page_tev(float) {
    const Texture& t = textures[T_8888];
    const Rgba tint = {128, 200, 255, 255};
    Place p = cell("MODULATE", 3);
    textured(GX_MODULATE), use(0, t);
    draw_texture(p, tint);
    tev_answer(p, [](Rgba c, int) { return Rgba{clamp8(c.r * 128 / 255.0f), clamp8(c.g * 200 / 255.0f), c.b, 255}; });
    p = cell("ADD KONST", 3);
    textured(), use(0, t);
    GXSetTevKColor(GX_KCOLOR0, GXColor{60, 0, 90, 255}), GXSetTevKColorSel(GX_TEVSTAGE0, GX_TEV_KCSEL_K0);
    stage(0, GX_CC_TEXC, GX_CC_ZERO, GX_CC_ZERO, GX_CC_KONST, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1);
    draw_texture(p);
    tev_answer(p, [](Rgba c, int) { return Rgba{clamp8(c.r + 60.0f), c.g, clamp8(c.b + 90.0f), 255}; });
    p = cell("SUBTRACT X2", 5);
    textured(), use(0, t);
    stage(0, GX_CC_RASC, GX_CC_ZERO, GX_CC_ZERO, GX_CC_TEXC, GX_TEV_SUB, GX_TB_ZERO, GX_CS_SCALE_2);
    draw_texture(p, {40, 40, 40, 255});
    tev_answer(p, [](Rgba c, int) { return Rgba{clamp8((c.r - 40) * 2.0f), clamp8((c.g - 40) * 2.0f), clamp8((c.b - 40) * 2.0f), 255}; });
    p = cell("COMPARE R", 2);
    textured(), use(0, t);
    GXSetTevKColor(GX_KCOLOR0, GXColor{100, 0, 0, 255});
    GXSetTevColorIn(0, GX_CC_TEXC, GX_CC_KONST, GX_CC_RASC, GX_CC_ZERO);
    GXSetTevColorOp(0, GX_TEV_COMP_R8_GT, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
    draw_texture(p, tint);
    tev_answer(p, [](Rgba c, int) { return c.r > 100 ? Rgba{128, 200, 255, 255} : kBlack; });
    p = cell("SWAP BGR", 2);
    textured(), use(0, t);
    GXSetTevSwapModeTable(GX_TEV_SWAP3, GX_CH_BLUE, GX_CH_GREEN, GX_CH_RED, GX_CH_ALPHA);
    GXSetTevSwapMode(GX_TEVSTAGE0, GX_TEV_SWAP0, GX_TEV_SWAP3);
    draw_texture(p);
    tev_answer(p, [](Rgba c, int) { return Rgba{c.b, c.g, c.r, 255}; });
    // 2 stages, 2 textures
    p = cell("2 TEXTURES", 4);
    textured(GX_REPLACE), use(0, t), use(1, textures[T_AY8]);
    GXSetNumTevStages(2);
    GXSetTevDirect(1), GXSetTevSwapMode(1, GX_TEV_SWAP0, GX_TEV_SWAP0);
    GXSetTevOrder(1, GX_TEXCOORD0, GX_TEXMAP1, GX_COLOR0A0);
    stage(1, GX_CC_CPREV, GX_CC_RASC, GX_CC_TEXC, GX_CC_ZERO, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1);
    draw_texture(p, tint);
    tev_answer(p, [](Rgba c, int column) { return mix(c, Rgba{128, 200, 255, 255}, static_cast<float>(column * 36) / 255); });
    // 6 textures added up: more than the 4 there are, so it takes two passes
    p = cell("6 TEXTURES", 4);
    textured(GX_REPLACE), use(0, t);
    GXSetNumTevStages(6);
    for (int i = 1; i < 6; i++) {
        use(i, textures[T_ADD]);
        GXSetTevDirect(i), GXSetTevSwapMode(i, GX_TEV_SWAP0, GX_TEV_SWAP0);
        GXSetTevOrder(i, GX_TEXCOORD0, i, GX_COLOR0A0);
        stage(i, GX_CC_TEXC, GX_CC_ZERO, GX_CC_ZERO, GX_CC_CPREV, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1);
    }
    draw_texture(p);
    tev_answer(p, [](Rgba c, int) { return Rgba{clamp8(c.r + 50.0f), clamp8(c.g + 30.0f), c.b, 255}; });
    // each quarter is moved another way: by three squares right, up, left, down
    p = cell("INDIRECT", 3);
    const f32 matrix[2][3] = {{0.09375f, 0, 0}, {0, 0.09375f, 0}};
    bent(T_PUSH, matrix);
    draw_texture(p);
    moved_answer(p, [](int x, int y) {
        const int* const by = kPush[(x >> 2) + (y >> 2) * 2];
        return moved(x + by[0] * 3 / 32, y + by[1] * 3 / 32);
    });
    // near, far, middle: the far one must not cover
    p = cell("DEPTH TEST", 1);
    box(p.x, p.y, kHalf, kHigh, kGray);
    GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
    box(p.x, p.y, 40, 40, {240, 80, 60, 255}, 0.25f), box(p.x + 16, p.y + 16, 48, 48, {60, 200, 80, 255}, 0.75f);
    box(p.x + 8, p.y + 28, 48, 24, {70, 90, 240, 255}, 0.5f);
    plain();
    box(p.right(), p.y, kHalf, kHigh, kGray), box(p.right() + 16, p.y + 16, 48, 48, {60, 200, 80, 255});
    box(p.right() + 8, p.y + 28, 48, 24, {70, 90, 240, 255}), box(p.right(), p.y, 40, 40, {240, 80, 60, 255});
    p = cell("SCISSOR", 1);
    box(p.x, p.y, kHalf, kHigh, kGray);
    GXSetScissor(static_cast<u32>(p.x) + 11, static_cast<u32>(p.y) + 7, 33, 41);
    box(p.x - 8, p.y - 8, kHalf, kHigh, {240, 200, 60, 255});
    plain();
    box(p.right(), p.y, kHalf, kHigh, kGray), box(p.right() + 11, p.y + 7, 33, 41, {240, 200, 60, 255});
    // the left square turns the way GX calls front, the right one the other way
    p = cell("CULL BACK", 1);
    box(p.x, p.y, kHalf, kHigh, kGray);
    GXSetCullMode(GX_CULL_BACK);
    box(p.x + 4, p.y + 8, 24, 48, {90, 220, 220, 255}), box(p.x + 60, p.y + 8, -24, 48, {220, 60, 60, 255});
    plain();
    box(p.right(), p.y, kHalf, kHigh, kGray), box(p.right() + 4, p.y + 8, 24, 48, {90, 220, 220, 255});
    copy_cell("SCREEN COPY", false);
    copy_cell("COPY HALF", true);
}

// --- page: copies in every format ---------------------------------------------------------------------------------
enum Shown { COLOR, ALPHA };
struct CopyCase {
    const char* label;
    int format;
    bool half;
    Shown show;                                          // which of the copy's channels are drawn
    int tolerance;
    Rgba (*want)(Rgba seen);
};
Rgba gray(float v) { return {clamp8(v), clamp8(v), clamp8(v), 255}; }
Rgba bright(Rgba c) { return gray(static_cast<float>(c.r * 66 + c.g * 129 + c.b * 25) / 256 + 16); }
Rgba same(Rgba c) { return {c.r, c.g, c.b, 255}; }
void show_copy(const void* name, u16 size, Shown show) {
    GXTexObj o;
    GXInitTexObj(&o, const_cast<void*>(name), size, size, GX_TF_RGBA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GXInitTexObjLOD(&o, GX_NEAR, GX_NEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
    GXLoadTexObj(&o, GX_TEXMAP0);
    textured();
    stage(0, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO, show == ALPHA ? GX_CC_TEXA : GX_CC_TEXC, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1);
}
void page_copies(float) {
    static const CopyCase cases[] = {
        {"RGB565", GX_TF_RGB565, false, COLOR, 5, same},
        {"I8", GX_TF_I8, false, COLOR, 3, bright},
        {"I8 HALF", GX_TF_I8, true, COLOR, 3, bright},
        {"IA8 COLOR", GX_TF_IA8, false, COLOR, 3, bright},
        {"IA8 ALPHA", GX_TF_IA8, false, ALPHA, 2, [](Rgba c) { return gray(c.a); }},
        {"ALPHA", GX_CTF_A8, false, COLOR, 2, [](Rgba c) { return gray(c.a); }},
        {"RED", GX_CTF_R8, false, COLOR, 2, [](Rgba c) { return gray(c.r); }},
        {"GREEN", GX_CTF_G8, false, COLOR, 2, [](Rgba c) { return gray(c.g); }},
        {"BLUE", GX_CTF_B8, false, COLOR, 2, [](Rgba c) { return gray(c.b); }},
        {"DEPTH", GX_TF_Z8, true, COLOR, 0, [](Rgba) { return kBlack; }},
    };
    static char names[4][32];                            // so that the copies of one picture share memory, too
    const auto patch = [](Place p) {
        for (uint32_t i = 0; i < 64; i++)
            box(p.x + static_cast<float>(i & 7) * 8, p.y + static_cast<float>(i >> 3) * 8, 8, 8, patches(i & 7, i >> 3));
    };
    const auto wanted = [](Place p, Rgba (*f)(Rgba)) {
        Rgba want[64];
        for (uint32_t i = 0; i < 64; i++) want[i] = f(patches(i & 7, i >> 3));
        plain();
        answer(p, want);
    };
    const auto hide = [](Place p) { box(p.x, p.y, kHalf, kHigh, {200, 0, 200, 255}); };       // must disappear
    int n = 0;
    for (const CopyCase& c : cases) {
        const Place p = cell(c.label, c.tolerance);
        char* const name = names[n++ & 3];
        patch(p);
        const u16 size = c.half ? kHalf / 2 : kHalf;
        GXSetTexCopySrc(static_cast<u16>(p.x), static_cast<u16>(p.y), kHalf, kHigh);
        GXSetTexCopyDst(size, size, c.format, c.half);
        GXCopyTex(name, GX_FALSE);
        hide(p);
        show_copy(name, size, c.show);
        draw_texture(p);
        wanted(p, c.want);
        gxb_copy_done(name);
    }
    // a whole screen, as the game takes one: only this cell's part of it is drawn
    for (int i = 0; i < 2; i++) {
        const int format = i ? GX_TF_RGBA8 : GX_TF_RGB565;
        const Place p = cell(i ? "SCREEN 8888" : "SCREEN 565", 9);
        patch(p);
        GXSetTexCopySrc(0, 0, 640, 480);
        GXSetTexCopyDst(640, 480, format, GX_FALSE);
        GXCopyTex(names[0], GX_FALSE);
        hide(p);
        show_copy(names[0], 640, COLOR);
        picture(p.x, p.y, kHalf, kHigh, p.x / 640, p.y / 480, (p.x + kHalf) / 640, (p.y + kHigh) / 480);
        wanted(p, same);
        gxb_copy_done(names[0]);
    }
    // a copy of a copy, half the size
    Place p = cell("COPY TWICE", 9);
    patch(p);
    GXSetTexCopySrc(static_cast<u16>(p.x), static_cast<u16>(p.y), kHalf, kHigh);
    GXSetTexCopyDst(kHalf, kHigh, GX_TF_RGB565, GX_FALSE);
    GXCopyTex(names[0], GX_FALSE);
    hide(p);
    gxb_copy_again(names[0], names[1], kHalf / 2, kHigh / 2, GX_TF_RGB565);
    show_copy(names[1], kHalf / 2, COLOR);
    draw_texture(p);
    wanted(p, same);
    // the copy clears what it took, but only what may be written: here not the blue and red below it, only alpha
    p = cell("CLEAR ALPHA", 2);
    patch(p);
    GXSetCopyClear(GXColor{0, 0, 0, 0}, 0xFFFFFF);
    GXSetColorUpdate(GX_FALSE);
    GXSetTexCopySrc(static_cast<u16>(p.x), static_cast<u16>(p.y), kHalf, kHigh / 2);
    GXSetTexCopyDst(kHalf, kHigh / 2, GX_TF_RGB565, GX_FALSE);
    GXCopyTex(names[0], GX_TRUE);
    GXSetColorUpdate(GX_TRUE);
    GXSetBlendMode(GX_BM_BLEND, GX_BL_ZERO, GX_BL_DSTALPHA, GX_LO_COPY);
    box(p.x, p.y, kHalf, kHigh, kWhite);
    Rgba want[64];
    for (uint32_t i = 0; i < 64; i++) {
        const Rgba c = patches(i & 7, i >> 3);
        want[i] = i < 32 ? kBlack : mix(kBlack, c, static_cast<float>(c.a) / 255);
    }
    plain();
    answer(p, want);
}

Texture water_waves, water_bends;

// --- page: water --------------------------------------------------------------------------------------------------
// An up and down that repeats after 1, from -1 to 1
float wave(float at) {
    const float x = at - floorf(at), y = x < 0.5f ? x * 4 - 1 : 3 - x * 4;
    return y * (1.5f - 0.5f * y * y);
}
unsigned strips[256], strips_long, one_strip[24], one_strip_long;
constexpr int kAcross = 24, kDown = 8;       // of the big water
unsigned sea[600], sea_long;

void page_water(float seconds) {
    if (!sea_long) {
        strips_long = gxb_water_grid(strips, 256, 9, 9, 0), one_strip_long = gxb_water_grid(one_strip, 24, 2, 9, 0);
        sea_long = gxb_water_grid(sea, 600, kAcross + 1, kDown + 1, 1);
    }
    const auto grid = [](Place p) {          // the points of 8 x 8 squares, columns first
        GxbWaterPoint* v = gxb_water_points(81);
        for (int i = 0; v && i < 81; i++, v++)
            *v = {p.x + static_cast<float>(i / 9) * 8, p.y + static_cast<float>(i % 9) * 8, 0, gxb_water_white(255), static_cast<float>(i / 9), static_cast<float>(i % 9)};
        return v != nullptr;
    };
    const auto squares = [] {
        textured(), use(0, textures[T_8888]);
        gxb_water_coord(0, 0, 0.125f, 0.125f, 0, 0);
        GXSetCullMode(GX_CULL_BACK);         // the strips are one long one, and a strip's triangles turn in turn
    };
    const auto same_colors = [](Place p) { tev_answer(p, [](Rgba c, int) { return c; }); };

    Place p = cell("LONG STRIP", 3);
    squares();
    if (grid(p)) gxb_water_draw(GXB_WATER_COLOR, strips, strips_long);
    same_colors(p);
    p = cell("8 STRIPS", 3);
    squares();
    if (grid(p)) for (unsigned i = 0; i < 8; i++) gxb_water_draw_from(GXB_WATER_COLOR, i * 9, one_strip, one_strip_long);
    same_colors(p);

    // two steps are kept apart by one of 255: half of an even number, compared with 20
    p = cell("CONTOUR", 2);
    GXSetNumTevStages(3);
    GXSetTevKColor(GX_KCOLOR0, gx_color(kWhite)), GXSetTevKColorSel(1, GX_TEV_KCSEL_K0);
    GXSetTevColor(GX_TEVREG0, GXColor{200, 200, 200, 20});
    for (int i = 1; i < 3; i++) {
        GXSetTevDirect(i), GXSetTevSwapMode(i, GX_TEV_SWAP0, GX_TEV_SWAP0);
        GXSetTevOrder(i, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR0A0);
    }
    stage(1, GX_CC_ZERO, GX_CC_KONST, GX_CC_CPREV, GX_CC_ZERO, GX_TEV_ADD, GX_TB_ZERO, GX_CS_DIVIDE_2);
    stage(2, GX_CC_CPREV, GX_CC_A0, GX_CC_C0, GX_CC_CPREV, GX_TEV_COMP_R8_EQ, GX_TB_ZERO, GX_CS_SCALE_1);
    Rgba want[64];
    for (int i = 0; i < 64; i++) {
        const uint8_t half = static_cast<uint8_t>(16 + (i & 7)), shown = half == 20 ? 220 : half;
        box(p.x + static_cast<float>(i & 7) * 8, p.y + static_cast<float>(i >> 3) * 8, 8, 8, {static_cast<uint8_t>(half * 2), static_cast<uint8_t>(half * 2), static_cast<uint8_t>(half * 2), 255});
        want[i] = {shown, shown, shown, 255};
    }
    plain();
    answer(p, want);

    // the specks under water: every one its own alpha
    p = cell("SPECKS", 3);
    box(p.x, p.y, kHalf, kHigh, kGray);
    textured(GX_MODULATE), use(0, textures[T_GRAY]);
    GXSetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
    blended();
    if (GxbWaterPoint* v = gxb_water_points(16 * 4)) {
        for (int i = 0; i < 64; i++, v++) {
            const int k = i / 4, c = i & 3;
            *v = {p.x + static_cast<float>((k & 3) * 16 + (c == 1 || c == 2 ? 16 : 0)), p.y + static_cast<float>((k >> 2) * 16 + (c >= 2 ? 16 : 0)), 0,
                  gxb_water_white(static_cast<uint8_t>(k * 17)), 0, 0};
        }
        gxb_water_quads(GXB_WATER_COLOR, 64);
    }
    for (int i = 0; i < 64; i++) want[i] = {255, 255, 255, static_cast<uint8_t>(((i >> 4) * 4 + (i & 7) / 2) * 17)};
    plain();
    answer(p, want, &kGray);

    // The ocean's material over most of the page: two waves, their contour, and the picture behind it, bent. The time in the last line
    // is what it costs.
    const float left = 32, top = 134, wide = 576, high = 236;
    for (int i = 0; i < 48; i++) {
        const Rgba c = patches(static_cast<uint32_t>(i % 12) * 7 / 11, static_cast<uint32_t>(i / 12) * 2 + (i & 1));
        box(left + static_cast<float>(i % 12) * 48, top + static_cast<float>(i / 12) * 59, 48, 59, {c.r, c.g, c.b, 255});
    }
    GXSetTexCopySrc(0, 0, 640, 480), GXSetTexCopyDst(640, 480, GX_TF_RGB565, GX_FALSE);
    GXCopyTex(copy_name[0], GX_FALSE);
    use(0, water_waves, GX_REPEAT, GX_REPEAT, GX_LINEAR, GX_LINEAR), use(1, water_bends, GX_REPEAT, GX_REPEAT, GX_LINEAR, GX_LINEAR);
    GXTexObj screen;
    GXInitTexObj(&screen, copy_name[0], 640, 480, GX_TF_RGB565, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GXInitTexObjLOD(&screen, GX_LINEAR, GX_LINEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
    GXLoadTexObj(&screen, GX_TEXMAP2);
    const float t = seconds * 0.05f;
    gxb_water_coord(0, 0, 0.21f, 0.23f, t, 0), gxb_water_coord(1, 1, 0.17f, 0.19f, 0, -t), gxb_water_coord(2, 2, 0.3f, 0.3f, -t, t);
    const f32 straight[2][4] = {{1 / 640.0f, 0, 0, 0}, {0, 1 / 480.0f, 0, 0}};
    GXLoadTexMtxImm(straight, GX_TEXMTX0 + 9, GX_MTX2x4);
    GXSetTexCoordGen2(GX_TEXCOORD0 + 3, GX_TG_MTX2x4, GX_TG_POS, GX_TEXMTX0 + 9, GX_FALSE, GX_PTIDENTITY);
    GXSetNumTexGens(4), GXSetNumTevStages(4);
    for (int i = 0; i < 4; i++) GXSetTevDirect(i), GXSetTevSwapMode(i, GX_TEV_SWAP0, GX_TEV_SWAP0);
    GXSetTevOrder(0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0), GXSetTevOrder(1, GX_TEXCOORD0 + 1, GX_TEXMAP0, GX_COLOR0A0);
    GXSetTevOrder(2, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR0A0), GXSetTevOrder(3, GX_TEXCOORD0 + 3, GX_TEXMAP2, GX_COLOR0A0);
    GXSetTevColor(GX_TEVREG0, GXColor{40, 40, 40, 40}), GXSetTevColor(GX_TEVREG1, GXColor{118, 215, 255, 255});
    stage(0, GX_CC_TEXC, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1);
    stage(1, GX_CC_ZERO, GX_CC_TEXC, GX_CC_CPREV, GX_CC_ZERO, GX_TEV_ADD, GX_TB_ZERO, GX_CS_DIVIDE_2);
    stage(2, GX_CC_CPREV, GX_CC_A0, GX_CC_C0, GX_CC_CPREV, GX_TEV_COMP_R8_EQ, GX_TB_ZERO, GX_CS_SCALE_1);
    stage(3, GX_CC_ZERO, GX_CC_TEXC, GX_CC_C1, GX_CC_CPREV, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1);
    const f32 bend[2][3] = {{0.1f, 0, 0}, {0, 0.1f, 0}};
    GXSetNumIndStages(1);
    GXSetIndTexOrder(0, GX_TEXCOORD0 + 2, GX_TEXMAP1), GXSetIndTexCoordScale(0, 0, 0), GXSetIndTexMtx(1, bend, 0);
    GXSetTevIndWarp(3, 0, GX_TRUE, GX_FALSE, 1);
    blended();
    if (GxbWaterPoint* v = gxb_water_points((kAcross + 1) * (kDown + 1))) {
        for (int x = 0; x <= kAcross; x++)
            for (int y = 0; y <= kDown; y++, v++) {
                const float s = static_cast<float>(x), u = static_cast<float>(y);
                *v = {left + s * (wide / kAcross), top + 14 + u * ((high - 20) / kDown) + wave(s * 0.13f + seconds * 0.3f) * 5, 0,
                      gxb_water_white(y == 0 ? 60 : 255), s, u};
            }
        gxb_water_draw(GXB_WATER_COLOR, sea, sea_long);
    }
    GXSetNumIndStages(0), GXSetTevDirect(3);
    gxb_copy_done(copy_name[0]);
    plain();
}

// --- page: depth and alpha ---------------------------------------------------------------------------------------
constexpr Rgba kFilled = {70, 110, 200, 255};
void depth_steps(Place p) {                              // eight columns, nearest at the left
    GXSetZMode(GX_TRUE, GX_ALWAYS, GX_TRUE);
    for (int i = 0; i < 8; i++) box(p.x + static_cast<float>(i) * 8, p.y, 8, kHigh, kFilled, (static_cast<float>(i) + 0.5f) / 8);
}
void page_depth(float) {
    static char names[2][32];
    // The depth buffer as a texture. The renderer does without; if this one works, depth of field can be cheaper
    Place p = cell("DEPTH READ", 3);
    depth_steps(p);
    GXSetTexCopySrc(static_cast<u16>(p.x), static_cast<u16>(p.y), kHalf, kHigh);
    GXSetTexCopyDst(kHalf, kHigh, GX_TF_Z8, GX_FALSE);
    read_depth = true;
    GXCopyTex(names[0], GX_FALSE);
    read_depth = false;
    show_copy(names[0], kHalf, COLOR);
    draw_texture(p);
    plain();
    for (int i = 0; i < 8; i++) box(p.right() + static_cast<float>(i) * 8, p.y, 8, kHigh, gray(static_cast<float>(i * 32 + 16)));
    gxb_copy_done(names[0]);
    // What it does instead: quads that only pass where the picture is as far or farther write alpha, and alpha blends
    p = cell("DEPTH ALPHA", 3);
    depth_steps(p);
    GXSetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE), GXSetColorUpdate(GX_FALSE);
    box(p.x, p.y, kHalf, kHigh, {0, 0, 0, 0});
    GXSetZMode(GX_TRUE, GX_LEQUAL, GX_FALSE);
    box(p.x, p.y, kHalf, kHigh, {0, 0, 0, 100}, 0.375f), box(p.x, p.y, kHalf, kHigh, {0, 0, 0, 220}, 0.75f);
    GXSetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE), GXSetColorUpdate(GX_TRUE), GXSetAlphaUpdate(GX_FALSE);
    GXSetBlendMode(GX_BM_BLEND, GX_BL_DSTALPHA, GX_BL_INVDSTALPHA, GX_LO_COPY);
    box(p.x, p.y, kHalf, kHigh, {240, 200, 60, 255});
    plain();
    for (int i = 0; i < 8; i++)
        box(p.right() + static_cast<float>(i) * 8, p.y, 8, kHigh, mix(kFilled, {240, 200, 60, 255}, i < 3 ? 0 : i < 6 ? 100 / 255.0f : 220 / 255.0f));
    // Drawn into a picture of its own, never on the screen, then shown from there
    p = cell("DRAW INTO", 5);
    box(p.x, p.y, kHalf, kHigh, {200, 0, 200, 255});     // must disappear
    if (gxb_draw_into(names[1], kHalf, kHigh, GX_TF_RGB565)) {
        GXSetViewport(0, 0, kHalf, kHigh, 0, 1), GXSetScissor(0, 0, kHalf, kHigh);
        const float sx = 640.0f / kHalf, sy = 480.0f / kHigh;                     // the projection stays that of a whole screen
        for (uint32_t i = 0; i < 64; i++)
            box(static_cast<float>(i & 7) * 8 * sx, static_cast<float>(i >> 3) * 8 * sy, 8 * sx, 8 * sy, patches(i & 7, i >> 3));
        gxb_draw_back();
        GXSetViewport(0, 0, 640, 480, 0, 1), GXSetScissor(0, 0, 640, 480);
        show_copy(names[1], kHalf, COLOR);
        draw_texture(p);
    }
    Rgba want[64];
    for (uint32_t i = 0; i < 64; i++) want[i] = same(patches(i & 7, i >> 3));
    plain();
    answer(p, want);
    gxb_copy_done(names[1]);
    // A shadow volume's two faces: what is behind the far one counts up, behind the near one down. Two of the eight columns are between
    const Rgba dark = {35, 55, 100, 255};
    for (int turned = 0; turned < 2; turned++) {
        p = cell(turned ? "FAIL COUNTS" : "PASS COUNTS", 3);
        depth_steps(p);
        GXSetZMode(GX_TRUE, GX_GEQUAL, GX_FALSE), GXSetColorUpdate(GX_FALSE);
        gx::gx_stencil_on_fail = turned;
        gxb_stencil(GXB_STENCIL_MARK);
        GXSetBlendMode(GX_BM_BLEND, GX_BL_ONE, GX_BL_ONE, GX_LO_COPY);
        box(p.x, p.y, kHalf, kHigh, {0, 0, 0, 4}, 0.75f);
        GXSetBlendMode(GX_BM_SUBTRACT, GX_BL_ZERO, GX_BL_ZERO, GX_LO_COPY);
        box(p.x, p.y, kHalf, kHigh, {0, 0, 0, 4}, 0.5f);
        gx::gx_stencil_on_fail = false;
        plain();
        blended();
        gxb_stencil(GXB_STENCIL_SHOW);
        box(p.x, p.y, kHalf, kHigh, {0, 0, 0, 128});
        gxb_stencil(GXB_STENCIL_OFF);
        plain();
        box(p.right(), p.y, kHalf, kHigh, kFilled), box(p.right() + 32, p.y, 16, kHigh, dark);
    }
    // Marks all over; a solid thing with GXSetDstAlpha(1, 0) takes them off its pixels
    p = cell("STENCIL OFF", 3);
    box(p.x, p.y, kHalf, kHigh, kFilled);
    GXSetColorUpdate(GX_FALSE);
    gxb_stencil(GXB_STENCIL_MARK);
    box(p.x, p.y, kHalf, kHigh, {0, 0, 0, 4});
    gxb_stencil(GXB_STENCIL_OFF);
    GXSetColorUpdate(GX_TRUE), GXSetDstAlpha(GX_TRUE, 0);
    box(p.x + 16, p.y + 16, 32, 32, {240, 200, 60, 255});
    GXSetDstAlpha(GX_FALSE, 0);
    blended();
    gxb_stencil(GXB_STENCIL_SHOW);
    box(p.x, p.y, kHalf, kHigh, {0, 0, 0, 128});
    gxb_stencil(GXB_STENCIL_OFF);
    gxb_stencil_clean();
    plain();
    box(p.right(), p.y, kHalf, kHigh, dark), box(p.right() + 16, p.y + 16, 32, 32, {240, 200, 60, 255});
    // One number for alpha, whatever the fragment's is; and with an alpha test, only where that passes
    for (int tested = 0; tested < 2; tested++) {
        p = cell(tested ? "CONST TEST" : "CONST ALPHA", 4);
        GXSetDstAlpha(GX_TRUE, 96);
        if (tested) GXSetAlphaCompare(GX_GREATER, 100, GX_AOP_AND, GX_ALWAYS, 0);
        for (int i = 0; i < 4; i++) box(p.x + static_cast<float>(i) * 16, p.y, 16, kHigh, {250, 230, 200, static_cast<uint8_t>(i & 1 ? 255 : 20)});
        GXSetDstAlpha(GX_FALSE, 0);
        plain();
        if (tested) for (int i = 0; i < 4; i += 2) box(p.x + static_cast<float>(i) * 16, p.y, 16, 32, {250, 230, 200, 255});
        GXSetBlendMode(GX_BM_BLEND, GX_BL_ZERO, GX_BL_DSTALPHA, GX_LO_COPY);
        box(p.x, p.y, kHalf, 32, kWhite);
        plain();
        if (tested) for (int i = 0; i < 4; i += 2) box(p.x + static_cast<float>(i) * 16, p.y + 32, 16, 32, {250, 230, 200, 255});
        const Rgba full = {250, 230, 200, 255}, low = mix(kBlack, full, 97 / 255.0f);      // GX keeps six bits: 96 is 97
        box(p.right(), p.y, kHalf, kHigh, full);
        for (int i = tested; i < 4; i += 1 + tested) box(p.right() + static_cast<float>(i) * 16, p.y, 16, 32, low);
    }
}

// --- meshes ------------------------------------------------------------------------------------------------------
// Converted meshes as the PC makes them: docs/mesh-format.md.
struct Model {
    GxbMeshLayout layout;
    gx::Mesh mesh;
};
Model ring_model, tube, patch;
enum { RING = 32, ROUND = 16, TUBE_RINGS = 17, TUBE_ROUND = 12 };
uint32_t ring_words[RING * ROUND * 3 + 16], tube_words[(TUBE_RINGS - 1) * TUBE_ROUND * 3 + 16], patch_words[16], patch_ways;

uint32_t cmp(V3 n) {
    const auto f = [](float v, float k) { return static_cast<uint32_t>(static_cast<int32_t>(floorf(v * k + 0.5f))); };
    return (f(n.x, 1023) & 0x7FF) | (f(n.y, 1023) & 0x7FF) << 11 | (f(n.z, 511) & 0x3FF) << 22;
}
// Triangles of a grid of (across + 1) x (down + 1) vertices
uint32_t grid(uint32_t* words, uint32_t across, uint32_t down) {
    uint32_t n = 0, half = 0, waiting = 0;
    words[n++] = GXB_CMD_BEGIN_END, words[n++] = GXB_PRIM_TRIANGLES;
    const uint32_t indices = across * down * 6;
    words[n++] = GXB_CMD_ELEMENT16 | indices / 2 << 18;
    const auto index = [&](uint32_t i) {
        if (half) words[n++] = waiting | i << 16;
        waiting = i, half ^= 1;
    };
    for (uint32_t y = 0; y < down; y++)
        for (uint32_t x = 0; x < across; x++) {
            const uint32_t a = y * (across + 1) + x, b = a + across + 1;
            index(a), index(a + 1), index(b);
            index(b), index(a + 1), index(b + 1);
        }
    words[n++] = GXB_CMD_BEGIN_END, words[n++] = 0;
    return n;
}
void begin_layout(Model* m, uint8_t stride) {
    memset(m, 0, sizeof *m);
    memset(m->layout.nv_format, GXB_NV_OFF, sizeof m->layout.nv_format);
    m->layout.stride = stride;
    m->mesh.layout = &m->layout;
}
void attribute(Model* m, int slot, uint8_t format, uint8_t offset) {
    m->layout.nv_format[slot] = format, m->layout.offset[slot] = offset;
    m->layout.attr_mask |= static_cast<uint16_t>(1 << slot), m->layout.attr_count++;
}
uint32_t s16_pair(float x, float y, float scale) {
    const auto f = [scale](float v) { return static_cast<uint32_t>(static_cast<int32_t>(floorf(v * scale + 0.5f))) & 0xFFFF; };
    return f(x) | f(y) << 16;
}

constexpr float kTurn = 6.2831853f;
// A ring: position, normal, texture coordinate in 16 bytes. It goes round backward, so that its triangles run clockwise seen from
// outside: GX's front. The owner saw through the other way round (G17)
void make_ring() {
    begin_layout(&ring_model, 16);
    attribute(&ring_model, GXB_SLOT_POS, GXB_NV_S16X4, 0), attribute(&ring_model, GXB_SLOT_NRM, GXB_NV_CMP, 8);
    attribute(&ring_model, GXB_SLOT_TEX(0), GXB_NV_S16X2, 12);
    ring_model.layout.pos_frac = 12, ring_model.layout.tex_frac[0] = 11;
    uint8_t* p = take((RING + 1) * (ROUND + 1) * 16, &ring_model.mesh.gpu);
    if (!p) return;
    for (int k = 0; k <= ROUND; k++)
        for (int i = 0; i <= RING; i++, p += 16) {
            const float a = static_cast<float>(-i) * kTurn / RING, b = static_cast<float>(k) * kTurn / ROUND;
            const V3 n = {cosf(a) * cosf(b), sinf(a) * cosf(b), sinf(b)};
            const float r = 1.6f + 0.7f * cosf(b);
            put_texel(p, s16_pair(cosf(a) * r, sinf(a) * r, 4096), 4);
            put_texel(p + 4, s16_pair(0.7f * sinf(b), 0, 4096), 4);
            put_texel(p + 8, cmp(n), 4);
            put_texel(p + 12, s16_pair(static_cast<float>(i) * 8 / RING, static_cast<float>(k) * 4 / ROUND, 2048), 4);
        }
    ring_model.mesh.gx_attrs = GXB_GX_POS | GXB_GX_NRM | GXB_GX_TEX(0);
    ring_model.mesh.slots = 1;
    ring_model.mesh.words = ring_words, ring_model.mesh.nwords = grid(ring_words, RING, ROUND);
}

// A square in pixels, and for each corner a way outward, as fur has them: src/fx/misc/fur.cpp. Two corners go by a length, two by 1
void make_patch() {
    begin_layout(&patch, 12);
    attribute(&patch, GXB_SLOT_POS, GXB_NV_S16X4, 0), attribute(&patch, GXB_SLOT_COL0, GXB_NV_RGBA8, 8);
    uint8_t* p = take(4 * 12, &patch.mesh.gpu);
    uint8_t* const way = take(4 * 8, &patch_ways);
    if (!p || !way) return;
    for (uint32_t i = 0; i < 4; i++, p += 12) {
        const float x = i & 1 ? 1.0f : -1.0f, y = i & 2 ? 1.0f : -1.0f;
        put_texel(p, s16_pair(x * 16, y * 16, 1), 4), put_texel(p + 4, 0, 4), put_texel(p + 8, 0xFF3CC8F0u, 4);
        put_texel(way + i * 8, s16_pair(i & 2 ? 0 : x, i & 2 ? y : 0, 32767), 4), put_texel(way + i * 8 + 4, i & 2 ? 1u << 16 : 0, 4);
    }
    patch.mesh.gx_attrs = GXB_GX_POS | GXB_GX_CLR(0);
    patch.mesh.slots = 1;
    patch.mesh.words = patch_words, patch.mesh.nwords = grid(patch_words, 1, 1);
}

constexpr unsigned kBone[4] = {0, 3, 10, 15};      // palette slots; GX itself has only 10
struct Point {
    V3 at;
    Rgba color;
    int bone;
};
Point tube_point(int ring, int k) {
    const float a = static_cast<float>(k) * kTurn / TUBE_ROUND, shade = 0.55f + 0.45f * cosf(a);
    const int bone = ring * 4 / TUBE_RINGS;
    static const Rgba c[4] = {{250, 90, 80, 255}, {250, 220, 90, 255}, {90, 220, 120, 255}, {110, 150, 255, 255}};
    const float along = static_cast<float>(ring) * 1.0f - static_cast<float>(bone) * 4.0f;       // from its own joint
    return {{cosf(a) * 1.6f, along, sinf(a) * 1.6f}, mix(kBlack, c[bone], ring & 1 ? shade : shade * 0.7f), bone};
}
// A tube of four stiff pieces, each on its own matrix: position with the matrix's row, color
void make_tube() {
    begin_layout(&tube, 12);
    attribute(&tube, GXB_SLOT_POS, GXB_NV_S16X4, 0), attribute(&tube, GXB_SLOT_COL0, GXB_NV_RGBA8, 8);
    tube.layout.pos_frac = 10;
    uint8_t* p = take(TUBE_RINGS * (TUBE_ROUND + 1) * 12, &tube.mesh.gpu);
    if (!p) return;
    for (int r = 0; r < TUBE_RINGS; r++)
        for (int k = 0; k <= TUBE_ROUND; k++, p += 12) {
            const Point v = tube_point(r, k);
            put_texel(p, s16_pair(v.at.x, v.at.y, 1024), 4);
            put_texel(p + 4, (s16_pair(v.at.z, 0, 1024) & 0xFFFF) | kBone[v.bone] * 3 << 16, 4);
            p[8] = v.color.r, p[9] = v.color.g, p[10] = v.color.b, p[11] = v.color.a;
            tube.mesh.slots |= static_cast<uint16_t>(1u << kBone[v.bone]);
        }
    tube.mesh.gx_attrs = GXB_GX_POS | GXB_GX_CLR(0) | GXB_GX_PNMTXIDX;
    tube.mesh.words = tube_words, tube.mesh.nwords = grid(tube_words, TUBE_ROUND, TUBE_RINGS - 1);
}

struct Mtx {
    f32 m[3][4];
};
Mtx times(const Mtx& a, const Mtx& b) {
    Mtx r;
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 4; k++)
            r.m[i][k] = a.m[i][0] * b.m[0][k] + a.m[i][1] * b.m[1][k] + a.m[i][2] * b.m[2][k] + (k == 3 ? a.m[i][3] : 0);
    return r;
}
Mtx turned(int axis, float angle, V3 to) {
    const float c = cosf(angle), s = sinf(angle);
    if (axis == 0) return {{{1, 0, 0, to.x}, {0, c, -s, to.y}, {0, s, c, to.z}}};
    if (axis == 1) return {{{c, 0, s, to.x}, {0, 1, 0, to.y}, {-s, 0, c, to.z}}};
    return {{{c, -s, 0, to.x}, {s, c, 0, to.y}, {0, 0, 1, to.z}}};
}
void load(unsigned slot, const Mtx& m) {
    const f32 n[3][3] = {{m.m[0][0], m.m[0][1], m.m[0][2]}, {m.m[1][0], m.m[1][1], m.m[1][2]}, {m.m[2][0], m.m[2][1], m.m[2][2]}};
    gx::gx_load_slot(slot, m.m, n);
}
void unmoved() { load(0, turned(0, 0, {0, 0, 0})); }

void solid() {
    GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
    GXSetCullMode(GX_CULL_BACK);
}
// The model seen from in front; bricks times three lights
void draw_ring(float seconds) {
    plain();
    perspective();
    textured(GX_MODULATE);
    use(0, textures[T_BRICKS], GX_REPEAT, GX_REPEAT, GX_LINEAR, GX_LINEAR);
    const Lamp lamps[3] = {{{-400, 500, 300}, {255, 235, 200, 255}, {1, 0, 0}, {1, 0, 0}, {0, 0, 1}},
                           {{500, 0, 100}, {40, 90, 200, 255}, {1, 0, 0}, {1, 0, 0}, {0, 0, 1}},
                           {{0, -500, 50}, {160, 50, 40, 255}, {1, 0, 0}, {1, 0, 0}, {0, 0, 1}}};
    load_lamps(lamps, 3, false, kWhite, {30, 30, 40, 255});
    solid();
    load(0, times(turned(0, seconds * 0.7f, {0, 0.1f, -7.5f}), turned(1, seconds, {0, 0, 0})));
    gx::gx_draw_mesh(ring_model.mesh);
    unmoved();
    plain();
    ortho();
}
void page_model(float seconds) { draw_ring(seconds); }

void page_skin(float seconds) {
    ncells = 1;
    cells[0] = {"SKINNED", 32, 60, 288, 300, 12};
    text(80, 44, "SKINNED BY THE GPU"), text(380, 44, "BY THE CPU");
    plain();
    perspective();
    solid();
    // each piece hangs on the end of the one before
    Mtx bone[2][4];
    for (int side = 0; side < 2; side++) {
        // the middle of each picture; the same distance from the middle of the view would show the tubes from two sides
        Mtx at = turned(1, 0.6f, {0, -7.5f, -30});
        for (int i = 0; i < 4; i++) {
            if (i) at = times(at, turned(2, 0.45f * sinf(seconds * 1.7f + static_cast<float>(i)), {0, 4, 0}));
            bone[side][i] = at;
        }
    }
    GXSetViewport(-144, 0, 640, 480, 0, 1);
    for (int i = 0; i < 4; i++) load(kBone[i], bone[0][i]);
    gx::gx_draw_mesh(tube.mesh);
    unmoved();
    GXSetViewport(144, 0, 640, 480, 0, 1);
    for (int r = 0; r + 1 < TUBE_RINGS; r++) {
        GXBegin(GX_TRIANGLES, GX_VTXFMT0, TUBE_ROUND * 6);
        for (int k = 0; k < TUBE_ROUND; k++) {
            static const int order[6][2] = {{0, 0}, {0, 1}, {1, 0}, {1, 0}, {0, 1}, {1, 1}};
            for (const auto& o : order) {
                const Point v = tube_point(r + o[0], k + o[1]);
                const auto& m = bone[1][v.bone].m;
                const auto row = [&](int i) { return m[i][0] * v.at.x + m[i][1] * v.at.y + m[i][2] * v.at.z + m[i][3]; };
                corner(row(0), row(1), -row(2), v.color);
            }
        }
    }
    GXSetViewport(0, 0, 640, 480, 0, 1);
    plain();
    ortho();
}

// --- page: bent pictures, normal maps, fur --------------------------------------------------------------------------
constexpr int kNormals[4][3] = {{40, 0, 0}, {0, 40, 0}, {0, 0, 40}, {-24, 0, 0}};      // S, T, U in T_NORMALS, by quarter
constexpr float kSpin[2][3] = {{0.0625f, 0.1875f, 0.3125f}, {0.1875f, 0.0625f, -0.0625f}};
// The screen's copy as CaptureScreenDirector takes it for everything that bends: a swizzled surface of 512 x 512, or what bend_copy says
void bent_screen() {
    static char name[32];
    const Place soft = cell("SCREEN SOFT", 9), far = cell("SCREEN BENT", 9);
    const Rgba from = {40, 200, 90, 255}, to = {200, 40, 170, 255};
    // from left to right without a step, because 512 columns can't show one where it was. Both begin outside the cell for the same reason
    const auto slope_at = [&](float x) { return mix(from, to, x / 80); };
    const auto ramp = [&](float x, float left, float right) {
        const Rgba a = slope_at(left), b = slope_at(right);
        GXBegin(GX_QUADS, GX_VTXFMT0, 4);
        corner(x, soft.y, 0, a), corner(x + right - left, soft.y, 0, b), corner(x + right - left, soft.y + kHigh, 0, b), corner(x, soft.y + kHigh, 0, a);
    };
    const auto stripes = [&](float x, float w, int first, int n) {
        for (int i = 0; i < n; i++) box(x, far.y + static_cast<float>(i) * 8, w, 8, patches(static_cast<uint32_t>(first + i) & 7, static_cast<uint32_t>(first + i) >> 3));
    };
    ramp(soft.x - 8, 0, 80), stripes(far.x - 8, 80, 0, 12);
    gxb_copy_bends(name, 1);
    GXSetTexCopySrc(0, 0, 640, 480);
    GXSetTexCopyDst(640, 480, GX_TF_RGB565, GX_FALSE);
    GXCopyTex(name, GX_FALSE);
    const Rgba back = {16, 18, 28, 255};
    box(soft.x - 8, soft.y, 80, kHigh, back), box(far.x - 8, far.y, 80, 96, back);
    box(soft.x, soft.y, kHalf, kHigh, kWhite), box(far.x, far.y, kHalf, kHigh, kWhite);      // must disappear
    show_copy(name, 640, COLOR);
    picture(soft.x, soft.y, kHalf, kHigh, soft.x / 640, soft.y / 480, (soft.x + kHalf) / 640, (soft.y + kHigh) / 480);
    // 32 lines down, four times what the chip's matrix allows in pixels
    const f32 down[2][3] = {{0, 0, 0}, {32.0f / 112, 0, 0}};
    bent(T_FAR, down);
    GXTexObj o;
    GXInitTexObj(&o, name, 640, 480, GX_TF_RGB565, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GXInitTexObjLOD(&o, GX_NEAR, GX_NEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
    GXLoadTexObj(&o, GX_TEXMAP0);
    picture(far.x, far.y, kHalf, kHigh, far.x / 640, far.y / 480, (far.x + kHalf) / 640, (far.y + kHigh) / 480);
    GXSetNumIndStages(0), GXSetTevDirect(GX_TEVSTAGE0);
    plain();
    ramp(soft.right(), 8, 72), stripes(far.right(), kHalf, 4, 8);
    if (test_way) text(kLeft, 256, test_way, {255, 220, 90, 255}, 2);
    if (test_way_states) text(kLeft, 292, test_way_states);
    text(kLeft, 310, "LOOK AT SOFT AND BENT. X SHOWS THE NEXT WAY.");
    text(kLeft, 328, bend_copy == BEND_LINEAR ? "HERE THE HALVES OF BENT DIFFER. THAT IS EXPECTED." : "WRONG: LEFT IS BLACK, WHITE, WOVEN OR TORN.");
    text(kLeft, 346, "IF IT STOPS, START AGAIN: IT TAKES THE NEXT WAY.");
    gxb_copy_done(name);
}
// Rings that are a picture and also bend another one, as in the bubble that brings Mario back: on the left one texture does both, on the
// right it is two. The upper ring is first drawn, the lower one first bends. Where a ring ends nothing may be seen: no square
Texture rings[4];
void ring_alone(float x, float y, const Texture& ring) {
    plain(), textured(GX_MODULATE), blended();
    use(0, ring, GX_CLAMP, GX_CLAMP, GX_LINEAR, GX_LINEAR);
    picture(x, y, kHalf / 2, kHigh / 2, 0, 0, 1, 1, {0, 114, 255, 255});
}
void ring_bends(float x, float y, const Texture& bends, const Texture& ring) {
    static const f32 matrix[2][3] = {{0.0625f, 0, 0}, {0, 0.0625f, 0}};
    plain(), textured();
    use(0, textures[T_8888], GX_REPEAT, GX_REPEAT, GX_LINEAR, GX_LINEAR), use(2, bends, GX_CLAMP, GX_CLAMP, GX_LINEAR, GX_LINEAR);
    use(3, ring, GX_CLAMP, GX_CLAMP, GX_LINEAR, GX_LINEAR);
    GXSetNumIndStages(1);
    GXSetIndTexOrder(0, GX_TEXCOORD0, GX_TEXMAP2), GXSetIndTexCoordScale(0, 0, 0), GXSetIndTexMtx(1, matrix, 0);
    GXSetTevIndirect(GX_TEVSTAGE0, 0, 0, 7, 1, 0, 0, GX_FALSE, GX_FALSE, 0);      // ITF_8, ITB_STU, ITM_0
    GXSetNumTevStages(2);
    GXSetTevDirect(1), GXSetTevSwapMode(1, GX_TEV_SWAP0, GX_TEV_SWAP0);
    GXSetTevOrder(1, GX_TEXCOORD0, 3, GX_COLOR0A0), GXSetTevOp(1, GX_MODULATE);
    GXSetTevColorIn(1, GX_CC_ZERO, GX_CC_TEXC, GX_CC_CPREV, GX_CC_ZERO), GXSetTevAlphaIn(1, GX_CA_ZERO, GX_CA_TEXA, GX_CA_APREV, GX_CA_ZERO);
    GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_ONE, GX_LO_COPY);
    GXSetAlphaCompare(GX_GREATER, 41, GX_AOP_AND, GX_ALWAYS, 0);
    picture(x, y, kHalf / 2, kHigh / 2, 0, 0, 1, 1);
    GXSetNumIndStages(0), GXSetTevDirect(GX_TEVSTAGE0);
}
void drawn_and_bends() {
    const Place p = cell("RINGS ALONE", 3);
    constexpr float kRing = kHalf / 2;
    for (int half = 0; half < 2; half++) {
        const float x = half ? p.right() : p.x;
        plain(), box(x, p.y, kHalf, kHigh, kGray);
        const Texture &first = rings[half ? 2 : 0], &second = rings[half ? 2 : 1], &first_bends = rings[half ? 3 : 0], &second_bends = rings[half ? 3 : 1];
        ring_alone(x, p.y, first), ring_bends(x + kRing, p.y, first_bends, first);
        ring_bends(x + kRing, p.y + kRing, second_bends, second), ring_alone(x, p.y + kRing, second);
    }
}
void page_bent(float) {
    // S and T change places on their way
    Place p = cell("BEND TURNED", 3);
    const f32 crossed[2][3] = {{0, 0.09375f, 0}, {-0.09375f, 0, 0}};
    bent(T_PUSH, crossed);
    draw_texture(p);
    moved_answer(p, [](int x, int y) {
        const int* const by = kPush[(x >> 2) + (y >> 2) * 2];
        return moved(x + by[1] * 3 / 32, y - by[0] * 3 / 32);
    });
    // The chip takes a signed byte over 128 (GB21). So far that 127 would show as 3 squares
    p = cell("BEND FAR", 3);
    const f32 far[2][3] = {{0.4375f, 0, 0}, {0, 0, 0}};
    bent(T_FAR, far), GXSetIndTexMtx(1, far, 3);                     // 112 x 3.5 texels, 49 times what is seen
    // The chip takes a matrix up to 8 pictures, so the picture is 64 texels wide, and 8 of them are seen
    use(0, textures[T_FINE], GX_REPEAT, GX_REPEAT, GX_NEAR, GX_NEAR);
    picture(p.x, p.y, kHalf, kHigh, 0, 0, 0.125f, 0.125f);
    moved_answer(p, moved);
    // The screen's own places on a surface that goes away from the eye, bent. It has to look as flat as the screen
    p = cell("LEANING", 3);
    const f32 straight[2][3] = {{0.09375f, 0, 0}, {0, 0.09375f, 0}};
    bent(T_LEAN, straight);
    const f32 screen[3][4] = {{kEye / 64, 0, (p.x - 320) / 64, 0}, {0, -kEye / 64, (p.y - 240) / 64, 0}, {0, 0, -1, 0}};
    GXLoadTexMtxImm(screen, GX_TEXMTX0, GX_MTX3x4);
    GXSetNumTexGens(2);
    GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX3x4, GX_TG_POS, GX_TEXMTX0, GX_FALSE, GX_PTIDENTITY);
    GXSetTexCoordGen2(1, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY, GX_FALSE, GX_PTIDENTITY);
    GXSetIndTexOrder(0, 1, GX_TEXMAP1);
    perspective();
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    for (int i = 0; i < 4; i++) {
        const bool right = i == 1 || i == 2, low = i > 1;
        const float away = right ? 300 : 100;
        corner((p.x + (right ? kHalf : 0) - 320) * away / kEye, (240 - p.y - (low ? kHigh : 0)) * away / kEye, away, kWhite);
        GXTexCoord2f32(right, low);
    }
    ortho();
    moved_answer(p, [](int x, int y) { return moved(x + 3, y - 3); });
    // Three products of a normal and a matrix's row say where in the light's picture to look
    p = cell("DOT PRODUCT", 3);
    bent(T_NORMALS, kSpin);
    GXSetTevIndirect(GX_TEVSTAGE0, 0, 0, 7, 1, 6, 6, GX_FALSE, GX_FALSE, 0);      // ITF_8, ITB_STU, ITM_0, ITW_0 twice
    draw_texture(p);
    moved_answer(p, [](int x, int y) {
        const int* const n = kNormals[(x >> 2) + (y >> 2) * 2];
        float at[2];
        for (int i = 0; i < 2; i++) at[i] = kSpin[i][0] * static_cast<float>(n[0]) + kSpin[i][1] * static_cast<float>(n[1]) + kSpin[i][2] * static_cast<float>(n[2]);
        return moved(static_cast<int>(floorf(at[0])), static_cast<int>(floorf(at[1])));
    });
    GXSetNumIndStages(0), GXSetTevDirect(GX_TEVSTAGE0);
    // A square whose upper corners go sideways by the length and whose lower ones go down by 1, whatever the length is
    p = cell("FUR SHELL", 1);
    box(p.x, p.y, kHalf, kHigh, kGray);
    load(0, turned(0, 0, {p.x + 32, p.y + 32, 0}));
    gx::gx_set_shell(patch_ways, 12);
    gx::gx_draw_mesh(patch.mesh);
    gx::gx_set_shell(0, 0);
    unmoved(), plain();
    box(p.right(), p.y, kHalf, kHigh, kGray);
    for (int i = 0; i < 33; i++) {                                  // the slanted sides, a line of pixels at a time
        const float in = 12 * (static_cast<float>(i) + 0.5f) / 33;
        const float l = ceilf(4 + in - 0.5f), r = ceilf(60 - in - 0.5f);
        box(p.right() + l, p.y + 16 + static_cast<float>(i), r - l, 1, {240, 200, 60, 255});
    }
    bent_screen();
    drawn_and_bends();
}

// --- page: visibility counts ----------------------------------------------------------------------------
// The answers are the frame's before this one. The game never waits for them as this page does.
void bits_of(float x, float y, uint32_t v) {
    for (int i = 0; i < 16; i++) box(x + static_cast<float>(i) * 4, y, 4, kHigh / 2, v >> (15 - i) & 1 ? kWhite : Rgba{40, 40, 60, 255});
}
void page_counts(float) {
    // Each count starts the GPU in the middle of the picture, with the vertices behind it still to be written (gx_kicked() in draw.cpp)
    static unsigned points, raw[2];
    static GxbDepth depths[4];
    GXDrawDone();
    // A square's pixels, and as many points as it has columns: as binary numbers
    Place p = cell("COUNT PIXELS", 1);
    for (int i = 0; i < 2; i++) {
        uint32_t n = 0;
        if (gx::gx_counted(raw[i], &n) != gx::COUNT_THERE) n = 0;
        raw[i] = 0;
        GXSetZMode(GX_TRUE, GX_LEQUAL, GX_FALSE), GXSetColorUpdate(GX_FALSE), GXSetAlphaUpdate(GX_FALSE);
        if (gx::gx_count_begin()) {
            if (!i) box(p.x, p.y, kHalf, kHigh, kWhite);
            else {
                GXSetPointSize(6, GX_TO_ZERO);
                GXBegin(GX_POINTS, GX_VTXFMT0, kHalf);
                for (int k = 0; k < kHalf; k++) corner(p.x + static_cast<float>(k) + 0.5f, p.y + 0.5f, 0, kWhite);
            }
            raw[i] = gx::gx_count_end();
        }
        plain();
        const float y = p.y + static_cast<float>(i * kHigh / 2);
        bits_of(p.x, y, n), bits_of(p.right(), y, i ? 64 : 4096);
    }
    // 32 points at half the depth, in front of columns that go from near to far: the far ones are seen
    p = cell("POINTS SEEN", 1);
    unsigned seen = 0;
    if (gxb_points_answer(points, 32, &seen) != 1) seen = 0;
    depth_steps(p);
    f32 at[32][3];
    for (int i = 0; i < 32; i++)
        at[i][0] = p.x + static_cast<float>(i & 7) * 8 + 4.5f, at[i][1] = p.y + static_cast<float>(i >> 3) * 16 + 8.5f, at[i][2] = -0.5f;
    points = gxb_points_ask(at, 32);
    plain();
    for (int side = 0; side < 2; side++)
        for (int i = 0; i < 32; i++) {
            const bool lit = side ? (i & 7) >= 4 : seen >> i & 1;
            box((side ? p.right() : p.x) + static_cast<float>(i & 7) * 8, p.y + static_cast<float>(i >> 3) * 16, 8, 16, lit ? kWhite : Rgba{40, 40, 60, 255});
        }
    // How far four strips are, the last with nothing in it, as bars: 64 high is the farthest plane
    p = cell("HOW DEEP", 1);
    static const int high[4] = {12, 30, 50, kHigh};
    f32 projection[7], viewport[6];
    int found[4] = {};
    perspective();
    GXGetProjectionv(projection), GXGetViewportv(viewport);
    for (int i = 0; i < 4; i++) {
        unsigned z;
        if (gxb_depth_answer(&depths[i], &z)) {
            const float d = kFar * kNear / (kFar - static_cast<float>(z) / 16777215 * (kFar - kNear));
            found[i] = z == 0xFFFFFF ? kHigh : static_cast<int>(logf(d) / logf(kFar) * kHigh);
        }
        plain();
        GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE), GXSetColorUpdate(GX_FALSE), GXSetAlphaUpdate(GX_FALSE);
        const float x = p.x + static_cast<float>(i) * 16, far = powf(kFar, (static_cast<float>(high[i]) + 0.5f) / kHigh), k = far / kEye;
        if (i < 3) slope((x - 320) * k, (240 - p.y) * k, 16 * k, -kHigh * k, kWhite, kWhite, far);
        gxb_depth_ask(&depths[i], x + 8, p.y + 32, projection, viewport);
    }
    plain();
    ortho();
    for (int side = 0; side < 2; side++) {
        const float x = side ? p.right() : p.x;
        box(x, p.y, kHalf, kHigh, {40, 40, 60, 255});
        for (int i = 0; i < 4; i++) {
            const float h = static_cast<float>(side ? high[i] : found[i]);
            box(x + static_cast<float>(i) * 16, p.y + kHigh - h, 16, h, kBand[i]);
        }
    }
}

struct Page {
    const char* name;
    void (*draw)(float seconds);
    const char* look[3];
};
// --- page: the second color ----------------------------------------------------------------------------------
// What characters are made of: a second color channel with its own alpha, a shine, a texture looked up by light or by normal
void second_channel(bool shine, Rgba mat, Rgba amb) {
    GXSetNumChans(2), GXSetNumTevStages(2);
    GXSetChanMatColor(GX_COLOR1A1, gx_color(mat)), GXSetChanAmbColor(GX_COLOR1A1, gx_color(amb));
    GXSetChanCtrl(GX_COLOR1, shine ? GX_TRUE : GX_FALSE, GX_SRC_REG, GX_SRC_REG, shine ? 1 : 0, GX_DF_NONE, shine ? GX_AF_SPEC : GX_AF_NONE);
    GXSetChanCtrl(GX_ALPHA1, GX_FALSE, GX_SRC_REG, GX_SRC_REG, 0, GX_DF_NONE, GX_AF_NONE);
    GXSetTevDirect(1), GXSetTevSwapMode(1, GX_TEV_SWAP0, GX_TEV_SWAP0);
    GXSetTevOrder(1, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR1A1);
}
// One ball: `each` sends what follows a corner's place and normal
template <class Each> void round(float x0, float y0, Each each) {
    static const int ring[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    GXBegin(GX_QUADS, GX_VTXFMT0, 256);
    for (int q = 0; q < 64; q++)
        for (const auto& r : ring) {
            const int i = (q & 7) + r[0], k = (q >> 3) + r[1];
            GXPosition3f32(x0 + static_cast<float>(i) * 8, y0 + static_cast<float>(k) * 8, 0);
            each(unit({static_cast<float>(i) / 4 - 1, static_cast<float>(k) / 4 - 1, 0.6f}));
        }
}
// The light on a character: two lights and a far one for the color, and for the alpha only one at the camera, whose factor has a sign.
// So the alpha says how much a face looks at the camera. 64 faces with a normal each; the camera is at 0, 0, 0
constexpr Rgba kCharacter = {64, 76, 84, 110}, kSun = {250, 156, 130, 0}, kFill = {44, 60, 90, 0};
constexpr int kEyeLight = 184;
constexpr V3 kSunAt = {19000, 99000, 99000}, kFillAt = {-19000, -99000, 25000};
V3 face(int i) { return unit({static_cast<float>(i & 7) / 4 - 0.875f, 0.875f - static_cast<float>(i >> 3) / 4, 0.4f}); }
void character_lights() {
    const auto load_light = [](int id, V3 at, GXColor color, float square) {
        GXLightObj o;
        memset(&o, 0, sizeof o);
        GXInitLightPos(&o, at.x, at.y, at.z), GXInitLightColor(&o, color), GXInitLightAttn(&o, 1, 0, 0, 1, 0, square);
        GXLoadLightObjImm(&o, id);
    };
    load_light(1 << 0, kSunAt, gx_color(kSun), 0);
    load_light(1 << 1, kFillAt, gx_color(kFill), 0);
    load_light(1 << 2, {0, 0, 0}, GXColor{0, 0, 0, kEyeLight}, 0);
    load_light(1 << 4, {220, -1960, -4300}, GXColor{0, 0, 0, 255}, 0.00023f);
    GXSetChanAmbColor(GX_COLOR0A0, gx_color(kCharacter)), GXSetChanMatColor(GX_COLOR0A0, gx_color(kWhite));
    GXSetChanCtrl(GX_COLOR0, GX_TRUE, GX_SRC_REG, GX_SRC_VTX, 1 << 0 | 1 << 1 | 1 << 4, GX_DF_CLAMP, GX_AF_SPOT);
    GXSetChanCtrl(GX_ALPHA0, GX_TRUE, GX_SRC_REG, GX_SRC_REG, 1 << 2, GX_DF_SIGN, GX_AF_SPOT);
}
Rgba character_lit(Place p, int i) {
    const V3 n = face(i), at = {p.x + static_cast<float>(i & 7) * 8 + 4 - 320, 240 - p.y - static_cast<float>(i >> 3) * 8 - 4, -kEye};
    const float sun = dot(n, unit(minus(kSunAt, at))), fill = dot(n, unit(minus(kFillAt, at))), eye = dot(n, unit(minus({0, 0, 0}, at)));
    const auto one = [&](int base, int a, int b) {
        return clamp8(static_cast<float>(base) + static_cast<float>(a) * (sun > 0 ? sun : 0) + static_cast<float>(b) * (fill > 0 ? fill : 0));
    };
    return {one(kCharacter.r, kSun.r, kFill.r), one(kCharacter.g, kSun.g, kFill.g), one(kCharacter.b, kSun.b, kFill.b),
            clamp8(static_cast<float>(kCharacter.a) + static_cast<float>(kEyeLight) * eye)};
}
// Each face with a texel of its own
void character(Place p) {
    perspective();
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT), GXSetVtxDesc(GX_VA_NRM, GX_DIRECT), GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT), GXSetVtxDesc(GX_VA_TEX0, GX_DIRECT);
    character_lights();
    static const int ring[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    GXBegin(GX_QUADS, GX_VTXFMT0, 256);
    for (int i = 0; i < 64; i++)
        for (const auto& r : ring) {
            const V3 n = face(i);
            GXPosition3f32(p.x + static_cast<float>(((i & 7) + r[0]) * 8) - 320, 240 - p.y - static_cast<float>(((i >> 3) + r[1]) * 8), -kEye);
            GXNormal3f32(n.x, n.y, n.z), GXColor4u8(255, 255, 255, 255);
            GXTexCoord2f32((static_cast<float>(i & 7) + 0.5f) / 8, (static_cast<float>(i >> 3) + 0.5f) / 8);
        }
    plain(), ortho();
}

void page_second(float) {
    const Rgba first = {90, 60, 30, 255};
    Place p = cell("COLOR 2", 2);
    second_channel(false, {50, 120, 160, 96}, {0, 0, 0, 0});
    stage(1, GX_CC_RASC, GX_CC_ZERO, GX_CC_ZERO, GX_CC_CPREV, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1);
    box(p.x, p.y, kHalf, kHigh, first);
    plain();
    box(p.right(), p.y, kHalf, kHigh, {140, 180, 190, 255});

    p = cell("ALPHA 2", 3);                // white by the second alpha: all white if the chip has 1 there
    second_channel(false, {50, 120, 160, 96}, {0, 0, 0, 0});
    stage(1, GX_CC_CPREV, GX_CC_ONE, GX_CC_RASA, GX_CC_ZERO, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1);
    box(p.x, p.y, kHalf, kHigh, first);
    plain();
    const auto whiter = [](int v) { return clamp8(static_cast<float>(v) + static_cast<float>(255 - v) * 96 / 255); };
    box(p.right(), p.y, kHalf, kHigh, {whiter(90), whiter(60), whiter(30), 255});

    p = cell("SHINE", 5);
    const Rgba skin = {70, 30, 110, 255}, shine = {180, 220, 140, 255};
    const V3 from = unit({-0.5f, -0.6f, 0.8f}), half = unit({from.x, from.y, from.z + 1});
    GXLightObj o;
    memset(&o, 0, sizeof o);
    GXInitSpecularDir(&o, -from.x, -from.y, -from.z);
    GXInitLightColor(&o, gx_color(shine));
    GXInitLightAttn(&o, 0, 0, 1, 8, 0, -7);
    GXLoadLightObjImm(&o, GX_LIGHT0);
    second_channel(true, kWhite, {0, 0, 0, 0});
    stage(1, GX_CC_RASC, GX_CC_ZERO, GX_CC_ZERO, GX_CC_CPREV, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1);
    vertices(LIT);
    round(p.x, p.y, [&](V3 n) { GXNormal3f32(n.x, n.y, n.z), GXColor4u8(skin.r, skin.g, skin.b, 255); });
    plain();
    round(p.right(), p.y, [&](V3 n) {
        const float c = dot(n, half), at = c > 0 && dot(n, from) >= 0 ? c * c / (8 - 7 * c * c) : 0;
        const auto one = [&](uint8_t base, uint8_t add) { return clamp8(static_cast<float>(base) + static_cast<float>(add) * at); };
        GXColor4u8(one(skin.r, shine.r), one(skin.g, shine.g), one(skin.b, shine.b), 255);
    });

    // The light picks the texel: red across, green down
    const Lamp lamp = {{4e6f, -4e6f, 3e6f}, {240, 230, 0, 255}, {1, 0, 0}, {1, 0, 0}, {0, 0, 1}};
    const Rgba dark = {10, 20, 0, 255};
    p = cell("LIGHT MAP", 6);
    load_lamps(&lamp, 1, false, kWhite, dark);
    textured(), use(0, textures[T_8888], GX_CLAMP, GX_CLAMP, GX_LINEAR, GX_LINEAR);
    vertices(LIT);
    GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_SRTG, GX_TG_COLOR0, GX_IDENTITY, GX_FALSE, GX_PTIDENTITY);
    round(p.x, p.y, [](V3 n) { GXNormal3f32(n.x, n.y, n.z), GXColor4u8(255, 0, 255, 255); });
    plain(), textured();
    round(p.right(), p.y, [&](V3 n) {
        const float k = dot(n, unit(lamp.at)), up = k > 0 ? k : 0;
        const auto one = [&](float base, float add) { const float v = (base + add * up) / 255; return v > 1 ? 1 : v; };
        GXColor4u8(255, 255, 255, 255), GXTexCoord2f32(one(10, 240), one(20, 230));
    });

    p = cell("NORMAL MAP", 5);
    const f32 look[2][4] = {{0.5f, 0, 0, 0.5f}, {0, 0.5f, 0, 0.5f}};
    GXLoadTexMtxImm(look, GX_TEXMTX0, GX_MTX2x4);
    textured(), use(0, textures[T_8888], GX_CLAMP, GX_CLAMP, GX_LINEAR, GX_LINEAR);
    vertices(LIT);
    GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_NRM, GX_TEXMTX0, GX_FALSE, GX_PTIDENTITY);
    round(p.x, p.y, [](V3 n) { GXNormal3f32(n.x, n.y, n.z), GXColor4u8(255, 0, 255, 255); });
    plain(), textured();
    round(p.right(), p.y, [](V3 n) { GXColor4u8(255, 255, 255, 255), GXTexCoord2f32(n.x / 2 + 0.5f, n.y / 2 + 0.5f); });

    p = cell("MUCH LIGHT", 2);         // light stops at 1 before it meets the material
    Lamp two[2] = {{{p.x + 32, p.y + 32, 1e6f}, {200, 180, 160, 255}, {1, 0, 0}, {1, 0, 0}, {0, 0, 1}}, {}};
    two[1] = two[0];
    load_lamps(two, 2, false, {130, 70, 40, 255}, {60, 60, 60, 255});
    vertices(LIT);
    round(p.x, p.y, [](V3) { GXNormal3f32(0, 0, 1), GXColor4u8(255, 0, 255, 255); });
    plain();
    box(p.right(), p.y, kHalf, kHigh, {130, 70, 40, 255});

    p = cell("EYE LIGHT", 4);              // the alpha as gray: bright where a face looks at the camera
    stage(0, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO, GX_CC_RASA, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1);
    character(p);
    Rgba want[64];
    for (int i = 0; i < 64; i++) {
        const uint8_t a = character_lit(p, i).a;
        want[i] = {a, a, a, 255};
    }
    answer(p, want);

    p = cell("SUN LIGHT", 3);
    character(p);
    for (int i = 0; i < 64; i++) want[i] = character_lit(p, i);
    answer(p, want);

    // All of a character's material: a rim where the texture's alpha has one, less the more a face looks at the camera, then
    // twice what texture and rim make of the light
    for (int k = 0; k < 2; k++) {
        const int less = k ? 104 : 54, times_more = k ? 4 : 2;
        p = cell(k ? "RIM X4" : "RIM X2", 14);
        textured(), use(0, textures[T_8888]);
        GXSetNumTevStages(3);
        for (int s = 1; s < 3; s++) GXSetTevDirect(s), GXSetTevSwapMode(s, GX_TEV_SWAP0, GX_TEV_SWAP0), GXSetTevOrder(s, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
        GXSetTevColorS10(GX_TEVREG0, GXColorS10{0, 0, 0, static_cast<s16>(-less)}), GXSetTevColorS10(GX_TEVREG1, GXColorS10{0, 0, 0, 200});
        GXSetTevKAlphaSel(0, GX_TEV_KASEL_1_8), GXSetTevKAlphaSel(1, GX_TEV_KASEL_1);
        GXSetTevColorIn(0, GX_CC_ZERO, GX_CC_C0, GX_CC_RASC, GX_CC_C0);
        GXSetTevColorOp(0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
        GXSetTevAlphaIn(0, GX_CA_TEXA, GX_CA_KONST, GX_CA_RASA, GX_CA_A0);
        GXSetTevAlphaOp(0, GX_TEV_ADD, GX_TB_ZERO, k ? GX_CS_SCALE_4 : GX_CS_SCALE_2, GX_TRUE, GX_TEVPREV);
        GXSetTevColorIn(1, GX_CC_ZERO, GX_CC_RASC, GX_CC_APREV, GX_CC_CPREV);
        GXSetTevColorOp(1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
        GXSetTevAlphaIn(1, GX_CA_ZERO, GX_CA_KONST, GX_CA_KONST, GX_CA_ZERO);
        GXSetTevAlphaOp(1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);
        GXSetTevColorIn(2, GX_CC_C1, GX_CC_TEXC, GX_CC_RASC, GX_CC_CPREV);
        GXSetTevColorOp(2, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_2, GX_TRUE, GX_TEVPREV);
        GXSetTevAlphaIn(2, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_APREV);
        GXSetTevAlphaOp(2, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_FALSE, GX_TEVPREV);
        character(p);
        for (int i = 0; i < 64; i++) {
            const Rgba lit = character_lit(p, i), t = textures[T_8888].want[i];
            const float eye = static_cast<float>(lit.a) / 255;
            const float rim = clamp8((static_cast<float>(t.a) * (1 - eye) + 32 * eye - static_cast<float>(less)) * static_cast<float>(times_more));
            const auto one = [&](int light, int texel) { return clamp8(static_cast<float>(light) * (static_cast<float>(texel) + rim) * 2 / 255); };
            want[i] = {one(lit.r, t.r), one(lit.g, t.g), one(lit.b, t.b), 255};
        }
        answer(p, want);
    }

    p = cell("TEXTURE X2", 4);
    textured(), use(0, textures[T_8888]);
    stage(0, GX_CC_ZERO, GX_CC_TEXC, GX_CC_RASC, GX_CC_ZERO, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_2);
    draw_texture(p, {220, 160, 100, 255});
    tev_answer(p, [](Rgba c, int) { return Rgba{clamp8(c.r * 440 / 255.0f), clamp8(c.g * 320 / 255.0f), clamp8(c.b * 200 / 255.0f), 255}; });
    plain();
}

#define HALVES "IN EVERY CELL THE LEFT AND RIGHT HALF ARE ALIKE"
const Page pages[] = {
    {"SPINNING MODEL", page_model,
     {"A BRICK RING TURNS SMOOTHLY. WARM LIGHT FROM THE", "UPPER LEFT, BLUE FROM THE RIGHT, RED FROM BELOW.", "NO HOLES, NO FLICKER, NO TEARING."}},
    {"BLEND FACTORS", page_blend, {HALVES, "4 BANDS EACH. TOP ROWS: SOURCE TIMES FACTOR.", "LOWER ROWS: SCREEN TIMES FACTOR."}},
    {"LOGIC OPERATIONS", page_logic, {HALVES, "CLEAR IS BLACK, SET IS WHITE, NOOP SHOWS THE", "RED, BLUE, DARK AND GREEN BANDS UNTOUCHED."}},
    {"ALPHA COMPARE", page_alpha, {HALVES, "ALPHA RISES FROM LEFT TO RIGHT. NEVER IS ALL", "BLUE, ALWAYS ALL YELLOW, EQUAL ONE THIN STRIPE."}},
    {"FOG AND LIGHT", page_light, {HALVES, "FOG GOES FROM YELLOW TO BLUE. THE 3 LIGHTS ARE", "RED LEFT, GREEN RIGHT AND BLUE AT THE BOTTOM."}},
    {"TEXTURE FORMATS", page_formats, {HALVES, "8 BY 8 SHARP SQUARES. NO SHIFT BY HALF A SQUARE,", "NO SWAPPED COLORS."}},
    {"TEXTURE SAMPLING", page_sampling, {HALVES, "MIPMAPS FROM THE TOP: RED, YELLOW, GREEN, CYAN,", "BLUE, PINK. TEX MATRIX MOVES 4 TIMES A SECOND."}},
    {"TEV, DEPTH, COPIES", page_tev, {HALVES, "INDIRECT IS A PICTURE IN FOUR MIXED UP QUARTERS.", "NO PURPLE IN THE TWO COPY CELLS."}},
    {"SCREEN COPIES", page_copies, {HALVES, "NO PURPLE. SMALL SPECKLES IN SCREEN 8888 ARE", "RIGHT, STRIPES OR SLANTED PICTURES ARE NOT."}},
    {"WATER", page_water, {"SMALL CELLS: HALVES ALIKE, ONE BRIGHT STRIPE IN", "CONTOUR. BIG WATER: THE SQUARES BEHIND IT SWAY,", "PALE LINES DRIFT, NO TEARS. DARK EDGES ARE FINE"}},
    {"DEPTH, STENCIL, ALPHA", page_depth, {HALVES, "BUT DEPTH READ MAY DIFFER: NOBODY KNOWS IF THE", "CHIP CAN. PLEASE TAKE A PHOTO OF IT."}},
    {"BENT PICTURES, FUR", page_bent, {HALVES, "ALSO IN BEND TURNED, BEND FAR AND LEANING.", "RINGS ALONE: RINGS WITHOUT A SQUARE AROUND THEM."}},
    {"VISIBILITY COUNTS", page_counts, {HALVES, "WHAT THE GAME ASKS OF THE PICTURE: THE SUN'S FLARE", "AND THE STAR POINTER NEED IT. NO FLICKER."}},
    {"SKINNED MESH", page_skin, {"BOTH TUBES BEND THE SAME WAY AT THE SAME TIME.", "RED, YELLOW, GREEN, BLUE FROM THE BOTTOM UP.", "NO SPIKES AND NO GAPS BETWEEN THE PIECES."}},
    {"SECOND COLOR, SHINE", page_second, {HALVES, "SMOOTH BALLS. WHAT MARIO IS DRAWN WITH: IF A LEFT", "HALF IS BRIGHTER, PLEASE TAKE A PHOTO."}},
};

}  // namespace

bool test_load(const TestMemory& m, void* fifo, uint32_t fifo_bytes) {
    GXInit(fifo, fifo_bytes);
    memory = m;
    used = 0, full = false;
    make(&textures[T_FONT], AY8, 128, 32, [](uint32_t x, uint32_t y) {
        const uint32_t row = kTestFont[(y >> 3) * 16 + (x >> 3)][y & 7];
        const uint8_t on = (x & 7) < 5 && (row >> (4 - (x & 7)) & 1) ? 255 : 0;
        return Rgba{on, on, on, on};
    });
    static const struct { int at, format; } plain_ones[] = {{T_AY8, AY8}, {T_A8Y8, A8Y8}, {T_565, R5G6B5}, {T_1555, A1R5G5B5}, {T_4444, A4R4G4B4},
        {T_8888, A8R8G8B8}, {T_LIN8888, LIN_A8R8G8B8}, {T_LIN565, LIN_R5G6B5}, {T_LIN8, LIN_AY8}, {T_PADDED, A8R8G8B8}};
    for (const auto& p : plain_ones) make(&textures[p.at], p.format, 8, 8, patches);
    // The sheets of fonts: the same bytes, with each of the three palettes
    make(&textures[T_IA4], P8, 8, 8, patches);
    textures[T_IA4].record.palette = GXB_TEX_PALETTE_IA4;
    textures[T_LOW] = textures[T_HIGH] = textures[T_IA4];
    textures[T_LOW].record.palette = GXB_TEX_PALETTE_I4_LOW, textures[T_HIGH].record.palette = GXB_TEX_PALETTE_I4_HIGH;
    for (int i = 0; i < 64; i++) {
        const Rgba c = textures[T_IA4].want[i];
        textures[T_LOW].want[i] = {c.r, c.r, c.r, c.r}, textures[T_HIGH].want[i] = {c.a, c.a, c.a, c.a};
    }
    textures[T_PADDED].record.src_width = textures[T_PADDED].record.src_height = 6;
    textures[T_PADDED].record.flags |= GXB_TEX_PADDED;
    make(&water_waves, A8R8G8B8, 32, 32, [](uint32_t x, uint32_t y) {
        const uint8_t v = clamp8(130 + 45 * wave(static_cast<float>(x + y) / 32) + 45 * wave(static_cast<float>(y) / 32));
        return Rgba{v, v, v, v};
    });
    make(&water_bends, A8Y8, 32, 32, [](uint32_t x, uint32_t y) {
        const uint8_t v = clamp8(128 + 100 * wave(static_cast<float>(y) / 32));
        return Rgba{v, v, v, clamp8(128 + 100 * wave(static_cast<float>(x) / 32))};
    });
    make(&textures[T_OBLONG], A8R8G8B8, 16, 4, patches);
    make(&textures[T_STEPS], A8R8G8B8, 4, 4, steps);
    make(&textures[T_ADD], A8R8G8B8, 8, 8, [](uint32_t, uint32_t) { return Rgba{10, 6, 0, 255}; });
    make(&textures[T_BRICKS], A8R8G8B8, 32, 32, [](uint32_t x, uint32_t y) {
        const uint32_t row = y >> 3, along = (x + (row & 1) * 8) & 15;
        const bool joint = (y & 7) == 0 || along == 0;
        const uint8_t grain = static_cast<uint8_t>((x * 7 + y * 13) % 23);
        return joint ? Rgba{200, 195, 185, 255} : Rgba{static_cast<uint8_t>(200 - grain), static_cast<uint8_t>(105 - grain), static_cast<uint8_t>(80 - grain), 255};
    });
    make(&textures[T_PUSH], A8Y8, 8, 8, [](uint32_t x, uint32_t y) {
        const int* const by = kPush[(x >> 2) + (y >> 2) * 2];
        const uint8_t t = static_cast<uint8_t>(128 + by[1]);
        return Rgba{t, t, t, static_cast<uint8_t>(128 + by[0])};
    });
    for (Texture& ring : rings)
        make(&ring, AY8, 32, 32, [](uint32_t x, uint32_t y) {
            const float across = static_cast<float>(x) - 15.5f, down = static_cast<float>(y) - 15.5f;
            const float off = (sqrtf(across * across + down * down) - 9) / 5;
            const uint8_t v = clamp8(230 * (1 - off * off));
            return Rgba{v, v, v, v};
        });
    make(&textures[T_FAR], A8Y8, 8, 8, [](uint32_t, uint32_t) { return Rgba{128, 128, 128, 240}; });
    make(&textures[T_FINE], A8R8G8B8, 64, 64, [](uint32_t x, uint32_t y) { return patches(x & 7, y & 7); });
    make(&textures[T_LEAN], A8Y8, 8, 8, [](uint32_t, uint32_t) { return Rgba{96, 96, 96, 160}; });
    make(&textures[T_NORMALS], A8R8G8B8, 8, 8, [](uint32_t x, uint32_t y) {
        const int* const n = kNormals[(x >> 2) + (y >> 2) * 2];
        return Rgba{0, static_cast<uint8_t>(128 + n[2]), static_cast<uint8_t>(128 + n[1]), static_cast<uint8_t>(128 + n[0])};
    });
    make_dxt(&textures[T_DXT1], false, false);
    make_dxt(&textures[T_DXT5], true, false);
    make_dxt(&textures[T_GRAY], false, true);
    make_levels(&textures[T_LEVELS]);
    make_ring();
    make_tube();
    make_patch();
    return !full;
}

unsigned test_bent_page() {
    unsigned i = 0;
    while (pages[i].draw != page_bent) i++;
    return i;
}
const char* const kTestWays[3] = {"565 WITH Z16", "8888 WITH Z24S8", "NOT SWIZZLED"};
const char *test_way, *test_way_states;

unsigned test_pages() { return sizeof pages / sizeof *pages; }
const char* test_name(unsigned page) { return pages[page % test_pages()].name; }
const TestCell* test_cells(unsigned* count) { return *count = ncells, cells; }

void test_draw(unsigned page, float seconds, const char* status) {
    const Page& p = pages[page % test_pages()];
    ncells = 0;
    GXSetPixelFmt(GX_PF_RGBA6_Z24, GX_ZC_LINEAR);
    GXSetViewport(0, 0, 640, 480, 0, 1);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_NRM, GX_NRM_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
    unmoved();
    GXSetCurrentMtx(GX_PNMTX0);
    plain();
    ortho();
    p.draw(seconds);
    text(kLeft, kTop, p.name, {255, 220, 90, 255});
    for (int i = 0; i < 3; i++) text(kLeft, 382 + static_cast<float>(i) * 18, p.look[i], {190, 210, 230, 255});
    if (status) text(kLeft, 438, status, {150, 230, 150, 255});
    plain();
    GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);        // so that the clear reaches depth too
    GXSetDispCopySrc(0, 0, 640, 480);
    GXSetDispCopyDst(640, 480);
    GXSetCopyClear(GXColor{16, 18, 28, 255}, 0xFFFFFF);
    GXCopyDisp(copy_name, GX_TRUE);
}

}  // namespace nv2a
}  // namespace gxb

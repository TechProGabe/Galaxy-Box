/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GX state calls. They keep what the SDK keeps - a copy of the registers the SDK itself last wrote, which display
 * lists don't change - and write the same registers at the same time: most at once, the rest (vertex description,
 * channels, texgens, matrices in use, viewport, projection, coordinate scales) at the next draw or list. The game
 * depends on that order: a list can change a register behind the SDK's back, and the next call puts the SDK's
 * version back.
 *
 * Between GXBeginDisplayList and GXEndDisplayList the same writes go to the game's buffer instead. */
#include "hw.h"

using namespace gxb::gx;

namespace {

enum : uint32_t {                 /* written late, at flush() */
    L_SU = 1, L_GEN = 2, L_VCD = 4, L_CHANS = 8, L_TEXGENS = 16, L_MTX = 32, L_VIEW = 64, L_PROJ = 128,
    L_AMB = 1u << 8, L_MAT = 1u << 10, L_CTRL = 1u << 12, L_GENS = 1u << 16, L_VAT = 1u << 24
};

struct Sdk {
    uint32_t late;
    uint32_t gen, cmode0, cmode1, zmode, pe, lp, iref, ind_scale[2];
    uint32_t tevc[16], teva[16], order[8], ksel[8];
    uint32_t su[8][2];
    uint32_t tex_size[8], tex_mode[8];
    uint16_t map[16];             /* GXSetTevOrder's map, as given */
    uint8_t su_manual;
    uint16_t coord_used;          /* stages with a coordinate */
    uint32_t vcd[2], vat[8][3], mtx[2];
    uint8_t nrm_mode, nrm_nbt;    /* GXAttrType; whether it was set as GX_VA_NBT */
    uint32_t amb[2], mat[2], ctrl[4], texgen[8], post[8];
    float view[6], zscale, zoffset, proj[6];
    uint8_t ortho;
    bool save_context;
} sdk;
Sdk saved;                        /* over a display list's recording */

uint8_t tlut_format[20];            /* GXTlutFmt of what each name holds */

/* Bits at..at+n of v, set to x */
inline void field(uint32_t& v, unsigned at, unsigned n, uint32_t x) {
    const uint32_t m = ((1u << n) - 1) << at;
    v = (v & ~m) | (x << at & m);
}
inline void reg(unsigned r, uint32_t v) { bp(r << 24 | (v & 0xFFFFFF)); }
inline uint32_t physical(const void* p) { return (uint32_t)(uintptr_t)p & 0x1FFFFFFF; }
inline uint32_t rgba(GXColor c) { return (uint32_t)c.r << 24 | (uint32_t)c.g << 16 | (uint32_t)c.b << 8 | c.a; }
inline unsigned map_reg(unsigned base, unsigned m) { return base + (m & 3) + (m >> 2) * 0x20; }

/* The size of each coordinate's texture, for the chip to multiply by. Runs as the SDK's does: over the texture
 * sizes the SDK loaded itself, for coordinates the game doesn't scale by hand. */
void flush_su() {
    if (sdk.su_manual == 0xFF) return;
    const auto one = [](unsigned map, unsigned coord) {
        if (sdk.su_manual >> coord & 1) return;
        for (unsigned i = 0; i < 2; i++) {
            uint32_t& v = sdk.su[coord][i];
            field(v, 0, 16, bits(sdk.tex_size[map], i * 10, 10));
            field(v, 16, 1, bits(sdk.tex_mode[map], i * 2, 2) == GX_REPEAT);
            reg(0x30 + coord * 2 + i, v);
        }
    };
    const unsigned stages = bits(sdk.gen, 10, 4) + 1, indirect = bits(sdk.gen, 16, 3);
    for (unsigned i = 0; i < indirect && i < 4; i++) one(bits(sdk.iref, i * 6, 3), bits(sdk.iref, i * 6 + 3, 3));
    for (unsigned i = 0; i < stages; i++) {
        const unsigned map = sdk.map[i] & ~(unsigned)GX_TEX_DISABLE;
        if (map >= 8 || !(sdk.coord_used >> i & 1)) continue;
        one(map, bits(sdk.order[i / 2], i & 1 ? 15 : 3, 3));
    }
}

void flush() {
    const uint32_t late = sdk.late;
    if (!late) return;
    sdk.late = 0;
    if (late & L_SU) flush_su();
    if (late & L_GEN) reg(0x00, sdk.gen);
    if (late & L_VCD) {
        cp(0x50, sdk.vcd[0]);
        cp(0x60, sdk.vcd[1]);
        unsigned tex = 0;
        for (unsigned i = 0; i < 8; i++) tex += bits(sdk.vcd[1], i * 2, 2) != 0;
        const uint32_t v = (uint32_t)((bits(sdk.vcd[0], 13, 2) != 0) + (bits(sdk.vcd[0], 15, 2) != 0)) |
                           (sdk.nrm_mode ? (sdk.nrm_nbt ? 2u : 1u) : 0u) << 2 | tex << 4;
        xf(0x1008, &v, 1);
    }
    for (unsigned f = 0; late >> 24 >> f; f++)
        if (late & L_VAT << f)
            for (unsigned i = 0; i < 3; i++) cp(0x70 + i * 0x10 + f, sdk.vat[f][i]);
    for (unsigned i = 0; i < 2; i++) {
        if (late & L_AMB << i) xf(0x100A + i, &sdk.amb[i], 1);
        if (late & L_MAT << i) xf(0x100C + i, &sdk.mat[i], 1);
    }
    if (late & L_CHANS) {
        const uint32_t n = bits(sdk.gen, 4, 3);
        xf(0x1009, &n, 1);
    }
    for (unsigned i = 0; i < 4; i++)
        if (late & L_CTRL << i) xf(0x100E + i, &sdk.ctrl[i], 1);
    if (late & L_TEXGENS) {
        const uint32_t n = bits(sdk.gen, 0, 4);
        xf(0x103F, &n, 1);
    }
    for (unsigned i = 0; i < 8; i++)
        if (late & L_GENS << i) xf(0x1040 + i, &sdk.texgen[i], 1), xf(0x1050 + i, &sdk.post[i], 1);
    if (late & L_MTX) {
        cp(0x30, sdk.mtx[0]);
        cp(0x40, sdk.mtx[1]);
        xf(0x1018, sdk.mtx, 2);
    }
    if (late & L_VIEW) {
        const float w = sdk.view[2], h = sdk.view[3], n = sdk.view[4] * sdk.zscale, f = sdk.view[5] * sdk.zscale;
        const float v[6] = {w / 2, -h / 2, f - n, sdk.view[0] + w / 2 + 342, sdk.view[1] + h / 2 + 342, f + sdk.zoffset};
        uint32_t words[6];
        memcpy(words, v, sizeof words);
        xf(0x101A, words, 6);
    }
    if (late & L_PROJ) {
        uint32_t words[7];
        memcpy(words, sdk.proj, 24);
        words[6] = sdk.ortho;
        xf(0x1020, words, 7);
    }
}

void load_matrix(unsigned addr, const float* m, unsigned n) {
    uint32_t v[12];
    memcpy(v, m, n * 4);
    xf(addr, v, n);
}
void load_indexed(unsigned op, unsigned index, unsigned addr, unsigned n) {
    if (rec.on) return rec_put(op, 1), rec_put(index, 2), rec_put((n - 1) << 12 | addr, 2);
    const uint8_t cmd[5] = {(uint8_t)op, (uint8_t)(index >> 8), (uint8_t)index, (uint8_t)((n - 1) << 4 | addr >> 8), (uint8_t)addr};
    run_list(cmd, 5);
}

struct __attribute__((may_alias)) Light {
    uint32_t reserved[3], color;
    float a[3], k[3], pos[3], dir[3];
};
static_assert(sizeof(Light) == 64, "GXLightObj");
Light& light(GXLightObj* o) { return *(Light*)o; }

struct __attribute__((may_alias)) TexObj {    /* ours: the image's whole pointer, which GX cuts to 24 bits */
    uint32_t mode0, mode1, size, image[2];
    uint8_t format, mipmap, indexed, unused;
    uint32_t tlut, zero;
};
static_assert(sizeof(TexObj) == 32, "GXTexObj");
TexObj& tex(GXTexObj* o) { return *(TexObj*)o; }
const TexObj& tex(const GXTexObj* o) { return *(const TexObj*)o; }
void* image_of(const TexObj& t) {
    return (void*)(uintptr_t)(t.image[0] | (uint64_t)t.image[1] << 32);
}
const uint8_t kFilter[6] = {0, 4, 1, 5, 2, 6};       /* GXTexFilter -> register */

struct __attribute__((may_alias)) TlutObj { uint32_t image[2]; uint16_t entries; uint8_t format, zero; };
static_assert(sizeof(TlutObj) == 12, "GXTlutObj");
enum { TLUT_PLACE = 0x200 };                          /* where palettes would lie in texture memory: any 20 places */

} /* namespace */

namespace gxb {
namespace gx {
void sdk_flush() { flush(); }
void sdk_reset() {
    memset(&sdk, 0, sizeof sdk);
    memset(tlut_format, 0, sizeof tlut_format);
    rec = Recorder{};
    sdk.save_context = true;
    sdk.zscale = 16777216.0f;
    sdk.late = L_VAT * 0xFF;
    for (auto& v : sdk.vat) v[0] = 1u << 30, v[1] = 1u << 31;    /* fractions count for bytes too */
}
}
}

extern "C" {

/* ---- vertices ---- */

void GXSetVtxDesc(GXAttr attr, GXAttrType type) {
    const uint32_t t = (uint32_t)type;
    if (attr <= GX_VA_TEX7MTXIDX) field(sdk.vcd[0], attr, 1, t != 0);
    else if (attr == GX_VA_POS) field(sdk.vcd[0], 9, 2, t);
    else if (attr == GX_VA_NRM || attr == GX_VA_NBT) {
        /* one place in the stream; the last of the two that was turned on decides */
        if (t || sdk.nrm_nbt == (attr == GX_VA_NBT)) sdk.nrm_mode = (uint8_t)t, sdk.nrm_nbt = attr == GX_VA_NBT;
        field(sdk.vcd[0], 11, 2, sdk.nrm_mode);
    } else if (attr <= GX_VA_CLR1) field(sdk.vcd[0], 13 + (attr - GX_VA_CLR0) * 2, 2, t);
    else if (attr <= GX_VA_TEX7) field(sdk.vcd[1], (attr - GX_VA_TEX0) * 2, 2, t);
    sdk.late |= L_VCD;
}
void GXClearVtxDesc(void) {
    sdk.vcd[0] = GX_DIRECT << 9;
    sdk.vcd[1] = 0;
    sdk.nrm_mode = sdk.nrm_nbt = 0;
    sdk.late |= L_VCD;
}
void GXSetVtxAttrFmt(GXVtxFmt fmt, GXAttr attr, GXCompCnt cnt, GXCompType type, u8 frac) {
    uint32_t* const v = sdk.vat[fmt & 7];
    const uint32_t c = (uint32_t)cnt, t = (uint32_t)type;
    switch ((int)attr) {
    case GX_VA_POS: field(v[0], 0, 1, c), field(v[0], 1, 3, t), field(v[0], 4, 5, frac); break;
    case GX_VA_NRM:
    case GX_VA_NBT:
        field(v[0], 10, 3, t);
        field(v[0], 9, 1, c != GX_NRM_XYZ);
        field(v[0], 31, 1, c == GX_NRM_NBT3);
        break;
    case GX_VA_CLR0: field(v[0], 13, 1, c), field(v[0], 14, 3, t); break;
    case GX_VA_CLR1: field(v[0], 17, 1, c), field(v[0], 18, 3, t); break;
    case GX_VA_TEX0: field(v[0], 21, 1, c), field(v[0], 22, 3, t), field(v[0], 25, 5, frac); break;
    case GX_VA_TEX0 + 4: field(v[1], 27, 1, c), field(v[1], 28, 3, t), field(v[2], 0, 5, frac); break;
    default: {
        if (attr < GX_VA_TEX0 || attr > GX_VA_TEX7) return;
        const unsigned n = (unsigned)(attr - GX_VA_TEX0), at = n < 4 ? (n - 1) * 9 : (n - 5) * 9 + 5;
        uint32_t& w = v[n < 4 ? 1 : 2];
        field(w, at, 1, c), field(w, at + 1, 3, t), field(w, at + 4, 5, frac);
    }
    }
    sdk.late |= L_VAT << (fmt & 7);
}
void GXSetVtxAttrFmtv(GXVtxFmt fmt, const GXVtxAttrFmtList* list) {
    for (; list->attr != GX_VA_NULL; list++) GXSetVtxAttrFmt(fmt, list->attr, list->cnt, list->type, list->frac);
}
void GXSetArray(GXAttr attr, const void* base, u8 stride) {
    const unsigned i = attr == GX_VA_NBT ? 1u : (unsigned)(attr - GX_VA_POS);
    if (i > 15) return;
    if (rec.on) cp(0xA0 + i, physical(base));
    else hw_array(i, base);
    cp(0xB0 + i, stride);
}
void GXInvalidateVtxCache(void) {}                    /* arrays are read when the draw is made */

void GXBegin(GXPrimitive type, GXVtxFmt fmt, u16 count) {
    flush();
    if (rec.on) return rec_put((uint32_t)type | (uint32_t)fmt, 1), rec_put(count, 2);
    vtx_begin((unsigned)type, (unsigned)fmt, count);
}
void GXSetLineWidth(u8 width, GXTexOffset offsets) {
    field(sdk.lp, 0, 8, width), field(sdk.lp, 16, 3, (uint32_t)offsets);
    reg(0x22, sdk.lp);
}
void GXSetPointSize(u8 size, GXTexOffset offsets) {
    field(sdk.lp, 8, 8, size), field(sdk.lp, 19, 3, (uint32_t)offsets);
    reg(0x22, sdk.lp);
}
void GXEnableTexOffsets(GXTexCoordID coord, GXBool line, GXBool point) {
    field(sdk.su[coord & 7][0], 18, 1, line), field(sdk.su[coord & 7][0], 19, 1, point);
    reg(0x30 + (coord & 7) * 2, sdk.su[coord & 7][0]);
}

/* ---- display lists ---- */

void GXBeginDisplayList(void* list, u32 size) {
    flush();
    if (sdk.save_context) saved = sdk;
    rec.start = rec.p = (uint8_t*)list;
    rec.end = rec.start + size;
    rec.on = true;
}
u32 GXEndDisplayList(void) {
    flush();
    while ((rec.p - rec.start) & 31) rec_put(0, 1);
    const u32 n = rec.p > rec.end ? 0 : (u32)(rec.p - rec.start);
    rec.on = false;
    if (sdk.save_context) sdk = saved;
    return n;
}
void GXCallDisplayList(const void* list, u32 bytes) {
    flush();
    if (rec.on) return rec_put(0x40, 1), rec_put(physical(list), 4), rec_put((uint32_t)bytes, 4);
    run_list(list, (uint32_t)bytes);
}

/* ---- transform ---- */

void GXSetProjection(const f32 m[4][4], GXProjectionType type) {
    sdk.ortho = type == GX_ORTHOGRAPHIC;
    const int c = sdk.ortho ? 3 : 2;
    const float p[6] = {m[0][0], m[0][c], m[1][1], m[1][c], m[2][2], m[2][3]};
    memcpy(sdk.proj, p, sizeof p);
    sdk.late |= L_PROJ;
}
void GXSetProjectionv(const f32* p) {
    sdk.ortho = p[0] != 0;
    memcpy(sdk.proj, p + 1, sizeof sdk.proj);
    sdk.late |= L_PROJ;
}
void GXGetProjectionv(f32* p) {
    p[0] = sdk.ortho;
    memcpy(p + 1, sdk.proj, sizeof sdk.proj);
}
void GXSetViewport(f32 x, f32 y, f32 w, f32 h, f32 near, f32 far) {
    const float v[6] = {x, y, w, h, near, far};
    memcpy(sdk.view, v, sizeof v);
    sdk.late |= L_VIEW;
}
void GXGetViewportv(f32* v) { memcpy(v, sdk.view, sizeof sdk.view); }
void GXSetZScaleOffset(f32 scale, f32 offset) {
    sdk.zscale = scale * 16777215.0f + 1.0f;
    sdk.zoffset = offset * 16777215.0f;
    sdk.late |= L_VIEW;
}
void GXSetScissor(u32 x, u32 y, u32 w, u32 h) {
    reg(0x20, (uint32_t)(((y + 342) & 0x7FF) | ((x + 342) & 0x7FF) << 12));
    reg(0x21, (uint32_t)(((y + 341 + h) & 0x7FF) | ((x + 341 + w) & 0x7FF) << 12));
}
void GXGetScissor(u32* x, u32* y, u32* w, u32* h) {
    const uint32_t a = hw.bp[0x20], b = hw.bp[0x21];
    *x = bits(a, 12, 11) - 342;
    *y = bits(a, 0, 11) - 342;
    *w = bits(b, 12, 11) - bits(a, 12, 11) + 1;
    *h = bits(b, 0, 11) - bits(a, 0, 11) + 1;
}
void GXSetScissorBoxOffset(s32 x, s32 y) {
    reg(0x59, ((uint32_t)(x + 342) >> 1 & 0x3FF) | ((uint32_t)(y + 342) >> 1 & 0x3FF) << 10);
}
void GXSetClipMode(GXClipMode mode) {
    /* Kept, and means nothing here. Off saves GX work with meshes that the game knows to be on the screen: fur, some particles, the
     * rectangle that clears alpha. Depth past near and far is clamped anyway, and what is behind the eye must always be cut off. */
    const uint32_t v = (uint32_t)mode;
    xf(0x1005, &v, 1);
}
void GXProject(f32 x, f32 y, f32 z, const f32 m[3][4], const f32* p, const f32* v, f32* sx, f32* sy, f32* sz) {
    float e[3];
    for (int i = 0; i < 3; i++) e[i] = m[i][0] * x + m[i][1] * y + m[i][2] * z + m[i][3];
    const bool ortho = p[0] != 0;
    const float third = ortho ? 1 : e[2], w = ortho ? 1 : 1 / -e[2];
    const float cx = e[0] * p[1] + third * p[2], cy = e[1] * p[3] + third * p[4], cz = e[2] * p[5] + p[6];
    *sx = cx * v[2] / 2 * w + v[0] + v[2] / 2;
    *sy = -cy * v[3] / 2 * w + v[1] + v[3] / 2;
    *sz = cz * (v[5] - v[4]) * w + v[5];
}

void GXLoadPosMtxImm(const f32 m[3][4], u32 id) { load_matrix((unsigned)id * 4, m[0], 12); }
void GXLoadPosMtxIndx(u16 index, u32 id) { load_indexed(0x20, index, (unsigned)id * 4, 12); }
void GXLoadNrmMtxImm(const f32 m[3][4], u32 id) {
    const float n[9] = {m[0][0], m[0][1], m[0][2], m[1][0], m[1][1], m[1][2], m[2][0], m[2][1], m[2][2]};
    load_matrix(0x400 + (unsigned)id * 3, n, 9);
}
void GXLoadNrmMtxImm3x3(const f32 m[3][3], u32 id) { load_matrix(0x400 + (unsigned)id * 3, m[0], 9); }
void GXLoadNrmMtxIndx3x3(u16 index, u32 id) { load_indexed(0x28, index, 0x400 + (unsigned)id * 3, 9); }
void GXLoadTexMtxImm(const f32 m[][4], u32 id, GXTexMtxType type) {
    const unsigned addr = id >= GX_PTTEXMTX0 ? 0x500 + (unsigned)(id - GX_PTTEXMTX0) * 4 : (unsigned)id * 4;
    load_matrix(addr, m[0], type == GX_MTX2x4 ? 8 : 12);
}
void GXLoadTexMtxIndx(u16 index, u32 id, GXTexMtxType type) {
    const unsigned addr = id >= GX_PTTEXMTX0 ? 0x500 + (unsigned)(id - GX_PTTEXMTX0) * 4 : (unsigned)id * 4;
    load_indexed(0x30, index, addr, type == GX_MTX2x4 ? 8 : 12);
}
void GXSetCurrentMtx(u32 id) {
    field(sdk.mtx[0], 0, 6, (uint32_t)id);
    sdk.late |= L_MTX;
}
void GXSetTexCoordGen2(GXTexCoordID coord, GXTexGenType func, GXTexGenSrc src, u32 mtx, GXBool normalize, u32 post) {
    const unsigned c = coord & 7;
    /* rows of the vertex: position, normal, colors, binormal, tangent, then the coordinates */
    static const uint8_t rows[21] = {0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 5, 5, 5, 5, 5, 5, 5, 2, 2};
    const unsigned s = src > GX_TG_COLOR1 ? 0u : (unsigned)src;
    uint32_t v = (uint32_t)rows[s] << 7 | (s <= GX_TG_TANGENT ? 1u << 2 : 0u);
    if (func == GX_TG_MTX3x4) v |= 1u << 1;
    else if (func >= GX_TG_BUMP0 && func <= GX_TG_BUMP7)
        v |= 1u << 4 | ((s - GX_TG_TEXCOORD0) & 7) << 12 | (uint32_t)(func - GX_TG_BUMP0) << 15;
    else if (func == GX_TG_SRTG) v |= (src == GX_TG_COLOR0 ? 2u : 3u) << 4;
    sdk.texgen[c] = v;
    sdk.post[c] = (((uint32_t)post - GX_PTTEXMTX0) & 63) | (uint32_t)(normalize != 0) << 8;
    if (c < 4) field(sdk.mtx[0], 6 + c * 6, 6, (uint32_t)mtx);
    else field(sdk.mtx[1], (c - 4) * 6, 6, (uint32_t)mtx);
    sdk.late |= L_GENS << c | L_MTX;
}
void GXSetNumTexGens(u8 n) {
    field(sdk.gen, 0, 4, n);
    sdk.late |= L_TEXGENS | L_GEN;
}
void GXSetTexCoordScaleManually(GXTexCoordID coord, GXBool enable, u16 s, u16 t) {
    const unsigned c = coord & 7;
    sdk.su_manual = (uint8_t)((sdk.su_manual & ~(1u << c)) | (unsigned)(enable != 0) << c);
    if (!enable) return;
    field(sdk.su[c][0], 0, 16, s - 1u), field(sdk.su[c][1], 0, 16, t - 1u);
    reg(0x30 + c * 2, sdk.su[c][0]);
    reg(0x31 + c * 2, sdk.su[c][1]);
}

/* ---- lighting ---- */

void GXInitLightAttn(GXLightObj* o, f32 a0, f32 a1, f32 a2, f32 k0, f32 k1, f32 k2) {
    Light& l = light(o);
    l.a[0] = a0, l.a[1] = a1, l.a[2] = a2, l.k[0] = k0, l.k[1] = k1, l.k[2] = k2;
}
void GXInitLightSpot(GXLightObj* o, f32 cutoff, GXSpotFn fn) {
    if (cutoff <= 0 || cutoff > 90) fn = (GXSpotFn)GX_SP_OFF;
    const float c = __builtin_cosf(cutoff * 3.14159265358979323846f / 180.0f), d = 1 / ((1 - c) * (1 - c));
    float a[3] = {1, 0, 0};
    switch ((int)fn) {
    case GX_SP_FLAT: a[0] = -1000 * c, a[1] = 1000; break;
    case GX_SP_COS: a[1] = 1 / (1 - c), a[0] = -c * a[1]; break;
    case GX_SP_COS2: a[2] = 1 / (1 - c), a[0] = 0, a[1] = -c * a[2]; break;
    case GX_SP_SHARP: a[0] = c * (c - 2) * d, a[1] = 2 * d, a[2] = -d; break;
    case GX_SP_RING1: a[2] = -4 * d, a[0] = a[2] * c, a[1] = 4 * (1 + c) * d; break;
    case GX_SP_RING2: a[0] = 1 - 2 * c * c * d, a[1] = 4 * c * d, a[2] = -2 * d; break;
    }
    memcpy(light(o).a, a, sizeof a);
}
void GXInitLightDistAttn(GXLightObj* o, f32 dist, f32 bright, GXDistAttnFn fn) {
    float k[3] = {1, 0, 0};
    if (dist >= 0 && bright > 0 && bright < 1) {
        const float x = (1 - bright) / (bright * dist);
        if (fn == GX_DA_GENTLE) k[1] = x;
        else if (fn == GX_DA_MEDIUM) k[1] = 0.5f * x, k[2] = 0.5f * x / dist;
        else if (fn == GX_DA_STEEP) k[2] = x / dist;
    }
    memcpy(light(o).k, k, sizeof k);
}
void GXInitLightPos(GXLightObj* o, f32 x, f32 y, f32 z) { Light& l = light(o); l.pos[0] = x, l.pos[1] = y, l.pos[2] = z; }
void GXInitLightDir(GXLightObj* o, f32 x, f32 y, f32 z) { Light& l = light(o); l.dir[0] = -x, l.dir[1] = -y, l.dir[2] = -z; }
void GXInitSpecularDirHA(GXLightObj* o, f32 nx, f32 ny, f32 nz, f32 hx, f32 hy, f32 hz) {
    Light& l = light(o);
    l.dir[0] = hx, l.dir[1] = hy, l.dir[2] = hz;
    l.pos[0] = nx * -1048576.0f, l.pos[1] = ny * -1048576.0f, l.pos[2] = nz * -1048576.0f;      /* far away */
}
void GXInitSpecularDir(GXLightObj* o, f32 x, f32 y, f32 z) {
    const float hx = -x, hy = -y, hz = 1 - z, d = hx * hx + hy * hy + hz * hz;                 /* halfway to the viewer */
    const float s = d != 0 ? 1 / __builtin_sqrtf(d) : 0;
    GXInitSpecularDirHA(o, x, y, z, hx * s, hy * s, hz * s);
}
void GXInitLightColor(GXLightObj* o, GXColor c) { light(o).color = rgba(c); }
void GXLoadLightObjImm(const GXLightObj* o, GXLightID id) {
    const uint32_t mask = (uint32_t)id & 0xFF;
    const unsigned n = mask ? (unsigned)__builtin_ctz(mask) : 0;
    uint32_t v[16] = {};
    memcpy(v + 3, (const uint8_t*)o + 12, 52);
    xf(0x600 + n * 16, v, 16);
}
static void channel_color(uint32_t* v, uint32_t late, GXChannelID chan, GXColor color) {
    if ((unsigned)chan > GX_COLOR1A1) return;
    const unsigned c = chan & 1;
    const uint32_t x = rgba(color);
    if (chan >= GX_COLOR0A0) v[c] = x;
    else if (chan >= GX_ALPHA0) v[c] = (v[c] & ~0xFFu) | (x & 0xFF);
    else v[c] = (v[c] & 0xFF) | (x & ~0xFFu);
    sdk.late |= late << c;
}
void GXSetChanAmbColor(GXChannelID chan, GXColor c) { channel_color(sdk.amb, L_AMB, chan, c); }
void GXSetChanMatColor(GXChannelID chan, GXColor c) { channel_color(sdk.mat, L_MAT, chan, c); }
void GXSetNumChans(u8 n) {
    field(sdk.gen, 4, 3, n);
    sdk.late |= L_CHANS | L_GEN;
}
void GXSetChanCtrl(GXChannelID chan, GXBool enable, GXColorSrc amb, GXColorSrc mat, u32 lights, GXDiffuseFn diff, GXAttnFn attn) {
    if ((unsigned)chan > GX_COLOR1A1) return;
    const uint32_t v = (uint32_t)mat | (uint32_t)(enable != 0) << 1 | ((uint32_t)lights & 15) << 2 | (uint32_t)amb << 6 |
                       (attn == GX_AF_SPEC ? 0u : (uint32_t)diff) << 7 | (uint32_t)(attn != GX_AF_NONE) << 9 |
                       (uint32_t)(attn != GX_AF_SPEC) << 10 | ((uint32_t)lights >> 4 & 15) << 11;
    const unsigned c = chan >= GX_COLOR0A0 ? (unsigned)chan - GX_COLOR0A0 : (unsigned)chan;
    sdk.ctrl[c] = v;
    sdk.late |= L_CTRL << c;
    if (chan >= GX_COLOR0A0) sdk.ctrl[c + 2] = v, sdk.late |= L_CTRL << (c + 2);
}

/* ---- textures ---- */

void GXInitTexObj(GXTexObj* o, void* image, u16 w, u16 h, GXTexFmt format, GXTexWrapMode ws, GXTexWrapMode wt, GXBool mipmap) {
    TexObj& t = tex(o);
    t = TexObj{};
    t.mode0 = (uint32_t)ws | (uint32_t)wt << 2 | 1u << 4 | (mipmap ? 6u : 4u) << 5;
    if (mipmap) {
        const uint32_t side = w > h ? w : h;
        t.mode1 = (side ? 31u - (unsigned)__builtin_clz(side) : 0u) * 16 << 8;
    }
    t.size = ((w - 1u) & 0x3FF) | ((h - 1u) & 0x3FF) << 10 | ((uint32_t)format & 15) << 20;
    t.image[0] = (uint32_t)(uintptr_t)image;
    t.image[1] = (uint32_t)((uint64_t)(uintptr_t)image >> 32);
    t.format = (uint8_t)format;
    t.mipmap = mipmap != 0;
}
void GXInitTexObjCI(GXTexObj* o, void* image, u16 w, u16 h, GXCITexFmt format, GXTexWrapMode ws, GXTexWrapMode wt, GXBool mipmap,
                    u32 tlut) {
    GXInitTexObj(o, image, w, h, (GXTexFmt)format, ws, wt, mipmap);
    TexObj& t = tex(o);
    if (mipmap) field(t.mode0, 5, 3, 5);      /* palettes can't be mixed between levels */
    t.indexed = 1;
    t.tlut = (uint32_t)tlut;
}
void GXInitTexObjTlut(GXTexObj* o, u32 tlut) { tex(o).tlut = (uint32_t)tlut; }
void GXInitTexObjLOD(GXTexObj* o, GXTexFilter min, GXTexFilter mag, f32 min_lod, f32 max_lod, f32 bias, GXBool bias_clamp,
                     GXBool edge_lod, GXAnisotropy aniso) {
    TexObj& t = tex(o);
    const auto lod = [](float v) { return (uint32_t)((v < 0 ? 0 : v > 10 ? 10 : v) * 16); };
    const float b = bias < -4 ? -4 : bias >= 4 ? 3.99f : bias;
    field(t.mode0, 4, 1, mag == GX_LINEAR);
    field(t.mode0, 5, 3, kFilter[(unsigned)min < 6 ? min : 1]);
    field(t.mode0, 8, 1, !edge_lod);
    field(t.mode0, 9, 8, (uint32_t)(int32_t)(b * 32));
    field(t.mode0, 19, 2, (uint32_t)aniso);
    field(t.mode0, 21, 1, bias_clamp);
    t.mode1 = lod(min_lod) | lod(max_lod) << 8;
}
void GXGetTexObjAll(const GXTexObj* o, void** image, u16* w, u16* h, GXTexFmt* format, GXTexWrapMode* ws, GXTexWrapMode* wt,
                    GXBool* mipmap) {
    const TexObj& t = tex(o);
    *image = image_of(t);
    *w = (u16)(bits(t.size, 0, 10) + 1);
    *h = (u16)(bits(t.size, 10, 10) + 1);
    *format = (GXTexFmt)t.format;
    *ws = (GXTexWrapMode)(t.mode0 & 3);
    *wt = (GXTexWrapMode)bits(t.mode0, 2, 2);
    *mipmap = t.mipmap;
}
void GXGetTexObjLODAll(const GXTexObj* o, GXTexFilter* min, GXTexFilter* mag, f32* min_lod, f32* max_lod, f32* bias,
                       GXBool* bias_clamp, GXBool* edge_lod, GXAnisotropy* aniso) {
    const TexObj& t = tex(o);
    static const uint8_t back[8] = {0, 2, 4, 0, 1, 3, 5, 1};
    *min = (GXTexFilter)back[bits(t.mode0, 5, 3)];
    *mag = (GXTexFilter)bits(t.mode0, 4, 1);
    *min_lod = (float)(t.mode1 & 0xFF) / 16;
    *max_lod = (float)bits(t.mode1, 8, 8) / 16;
    *bias = (float)(int8_t)bits(t.mode0, 9, 8) / 32;
    *bias_clamp = (GXBool)bits(t.mode0, 21, 1);
    *edge_lod = !bits(t.mode0, 8, 1);
    *aniso = (GXAnisotropy)bits(t.mode0, 19, 2);
}
GXTexFmt GXGetTexObjFmt(const GXTexObj* o) { return (GXTexFmt)tex(o).format; }
GXBool GXGetTexObjMipMap(const GXTexObj* o) { return tex(o).mipmap; }
u32 GXGetTexObjTlut(const GXTexObj* o) { return tex(o).tlut; }
void GXLoadTexObj(const GXTexObj* o, GXTexMapID id) {
    const TexObj& t = tex(o);
    const unsigned m = id & 7;
    void* const image = image_of(t);
    reg(map_reg(0x80, m), t.mode0);
    reg(map_reg(0x84, m), t.mode1);
    reg(map_reg(0x88, m), t.size);
    reg(map_reg(0x94, m), physical(image) >> 5);
    if (!rec.on) hw_image(m, image);
    if (t.indexed) {
        const unsigned n = t.tlut < 20 ? t.tlut : 0;
        reg(map_reg(0x98, m), (TLUT_PLACE + n) | (uint32_t)tlut_format[n] << 10);
    }
    sdk.tex_size[m] = t.size;
    sdk.tex_mode[m] = t.mode0;
    sdk.late |= L_SU;
}
void GXInitTlutObj(GXTlutObj* o, void* colors, GXTlutFmt format, u16 entries) {
    TlutObj& t = *(TlutObj*)o;
    t = TlutObj{{(uint32_t)(uintptr_t)colors, (uint32_t)((uint64_t)(uintptr_t)colors >> 32)}, entries, (uint8_t)format, 0};
}
void GXLoadTlut(const GXTlutObj* o, u32 name) {
    if (name >= 20) return;
    const TlutObj& t = *(const TlutObj*)o;
    const void* const p = (const void*)(uintptr_t)(t.image[0] | (uint64_t)t.image[1] << 32);
    tlut_format[name] = t.format;
    reg(0x64, physical(p) >> 5);
    reg(0x65, (uint32_t)(TLUT_PLACE + name) | (uint32_t)((t.entries + 15) / 16) << 10);
    if (!rec.on) hw_palette(p, (unsigned)(TLUT_PLACE + name), t.entries);
}
void GXInvalidateTexAll(void) {                       /* pointers may hold other textures now */
    if (rec.on) return;
    hw.tex_dirty = 0xFF;
    hw.dirty |= D_TEX;
}
void GXTexModeSync(void) {}                           /* the GPU orders texture changes and draws itself */
void GXInitTexCacheRegion(GXTexRegion* region, GXBool, u32, GXTexCacheSize, u32, GXTexCacheSize) {
    memset(region, 0, sizeof *region);                /* the NV2A's cache isn't divided */
}
u32 GXGetTexBufferSize(u16 w, u16 h, u32 format, GXBool mipmap, u8 max_lod) {
    unsigned sx = 2, sy = 2;                          /* a block's sides, as powers of two */
    switch ((unsigned)format) {
    case 0x00: case 0x08: case 0x0E: case 0x20: case 0x30: sx = 3, sy = 3; break;                    /* 4 bits */
    case 0x01: case 0x02: case 0x09: case 0x11: case 0x22: case 0x27: case 0x28: case 0x29: case 0x2A: case 0x39: case 0x3A:
        sx = 3;                                                                                      /* 8 bits */
    }
    const u32 block = format == GX_TF_RGBA8 || format == GX_TF_Z24X8 ? 64 : 32;
    u32 size = 0;
    for (unsigned l = 0; l < (mipmap ? max_lod : 1u); l++) {
        size += (u32)(((w + (1u << sx) - 1) >> sx) * ((h + (1u << sy) - 1) >> sy)) * block;
        if (w <= 1 && h <= 1) break;
        w = w > 1 ? w >> 1 : 1;
        h = h > 1 ? h >> 1 : 1;
    }
    return size;
}

/* ---- TEV ---- */

static void stage_env(unsigned s) { reg(0xC0 + s * 2, sdk.tevc[s]); }
static void stage_alpha(unsigned s) { reg(0xC1 + s * 2, sdk.teva[s]); }
static void set_op(uint32_t& v, GXTevOp op, GXTevBias bias, GXTevScale scale, GXBool clamp, GXTevRegID out) {
    field(v, 18, 1, (uint32_t)op & 1);
    field(v, 16, 2, op <= GX_TEV_SUB ? (uint32_t)bias : 3);
    field(v, 20, 2, op <= GX_TEV_SUB ? (uint32_t)scale : (uint32_t)op >> 1 & 3);
    field(v, 19, 1, clamp != 0);
    field(v, 22, 2, (uint32_t)out);
}
void GXSetTevColorIn(GXTevStageID s, GXTevColorArg a, GXTevColorArg b, GXTevColorArg c, GXTevColorArg d) {
    field(sdk.tevc[s & 15], 0, 16, (uint32_t)a << 12 | (uint32_t)b << 8 | (uint32_t)c << 4 | (uint32_t)d);
    stage_env(s & 15);
}
void GXSetTevAlphaIn(GXTevStageID s, GXTevAlphaArg a, GXTevAlphaArg b, GXTevAlphaArg c, GXTevAlphaArg d) {
    field(sdk.teva[s & 15], 4, 12, (uint32_t)a << 9 | (uint32_t)b << 6 | (uint32_t)c << 3 | (uint32_t)d);
    stage_alpha(s & 15);
}
void GXSetTevColorOp(GXTevStageID s, GXTevOp op, GXTevBias bias, GXTevScale scale, GXBool clamp, GXTevRegID out) {
    set_op(sdk.tevc[s & 15], op, bias, scale, clamp, out);
    stage_env(s & 15);
}
void GXSetTevAlphaOp(GXTevStageID s, GXTevOp op, GXTevBias bias, GXTevScale scale, GXBool clamp, GXTevRegID out) {
    set_op(sdk.teva[s & 15], op, bias, scale, clamp, out);
    stage_alpha(s & 15);
}
void GXSetTevOp(GXTevStageID s, GXTevMode mode) {
    const bool first = s == GX_TEVSTAGE0;
    const GXTevColorArg color = (GXTevColorArg)(first ? GX_CC_RASC : GX_CC_CPREV), zero = (GXTevColorArg)GX_CC_ZERO,
                        texc = (GXTevColorArg)GX_CC_TEXC;
    const GXTevAlphaArg alpha = (GXTevAlphaArg)(first ? GX_CA_RASA : GX_CA_APREV), none = (GXTevAlphaArg)GX_CA_ZERO,
                        texa = (GXTevAlphaArg)GX_CA_TEXA;
    switch ((int)mode) {
    case GX_MODULATE: GXSetTevColorIn(s, zero, texc, color, zero), GXSetTevAlphaIn(s, none, texa, alpha, none); break;
    case GX_DECAL: GXSetTevColorIn(s, color, texc, (GXTevColorArg)GX_CC_TEXA, zero), GXSetTevAlphaIn(s, none, none, none, alpha); break;
    case GX_BLEND: GXSetTevColorIn(s, color, (GXTevColorArg)GX_CC_ONE, texc, zero), GXSetTevAlphaIn(s, none, texa, alpha, none); break;
    case GX_REPLACE: GXSetTevColorIn(s, zero, zero, zero, texc), GXSetTevAlphaIn(s, none, none, none, texa); break;
    case GX_PASSCLR: GXSetTevColorIn(s, zero, zero, zero, color), GXSetTevAlphaIn(s, none, none, none, alpha); break;
    }
    const GXTevOp add = (GXTevOp)GX_TEV_ADD;
    GXSetTevColorOp(s, add, (GXTevBias)GX_TB_ZERO, (GXTevScale)GX_CS_SCALE_1, 1, (GXTevRegID)GX_TEVPREV);
    GXSetTevAlphaOp(s, add, (GXTevBias)GX_TB_ZERO, (GXTevScale)GX_CS_SCALE_1, 1, (GXTevRegID)GX_TEVPREV);
}
static void color_register(unsigned r, uint32_t kind, uint32_t cr, uint32_t cg, uint32_t cb, uint32_t ca) {
    reg(0xE0 + r * 2, (cr & 0x7FF) | (ca & 0x7FF) << 12 | kind);
    reg(0xE1 + r * 2, (cb & 0x7FF) | (cg & 0x7FF) << 12 | kind);
}
void GXSetTevColor(GXTevRegID r, GXColor c) { color_register(r & 3, 0, c.r, c.g, c.b, c.a); }
void GXSetTevColorS10(GXTevRegID r, GXColorS10 c) {
    color_register(r & 3, 0, (uint32_t)c.r, (uint32_t)c.g, (uint32_t)c.b, (uint32_t)c.a);
}
void GXSetTevKColor(GXTevKColorID r, GXColor c) { color_register(r & 3, 1u << 23, c.r, c.g, c.b, c.a); }
void GXSetTevKColorSel(GXTevStageID s, GXTevKColorSel sel) {
    uint32_t& v = sdk.ksel[(s & 15) / 2];
    field(v, s & 1 ? 14 : 4, 5, (uint32_t)sel);
    reg(0xF6 + (s & 15) / 2, v);
}
void GXSetTevKAlphaSel(GXTevStageID s, GXTevKAlphaSel sel) {
    uint32_t& v = sdk.ksel[(s & 15) / 2];
    field(v, s & 1 ? 19 : 9, 5, (uint32_t)sel);
    reg(0xF6 + (s & 15) / 2, v);
}
void GXSetTevSwapMode(GXTevStageID s, GXTevSwapSel ras, GXTevSwapSel tex_) {
    field(sdk.teva[s & 15], 0, 4, (uint32_t)ras | (uint32_t)tex_ << 2);
    stage_alpha(s & 15);
}
void GXSetTevSwapModeTable(GXTevSwapSel table, GXTevColorChan r, GXTevColorChan g, GXTevColorChan b, GXTevColorChan a) {
    const unsigned t = (table & 3) * 2u;
    field(sdk.ksel[t], 0, 4, (uint32_t)r | (uint32_t)g << 2);
    field(sdk.ksel[t + 1], 0, 4, (uint32_t)b | (uint32_t)a << 2);
    reg(0xF6 + t, sdk.ksel[t]);
    reg(0xF7 + t, sdk.ksel[t + 1]);
}
void GXSetTevOrder(GXTevStageID stage, GXTexCoordID coord, GXTexMapID map, GXChannelID color) {
    static const uint8_t channel[9] = {0, 1, 0, 1, 0, 1, 7, 5, 6};
    const unsigned s = stage & 15, m = (unsigned)map & ~(unsigned)GX_TEX_DISABLE;
    sdk.map[s] = (uint16_t)map;
    sdk.coord_used = (uint16_t)((sdk.coord_used & ~(1u << s)) | (unsigned)((unsigned)coord < 8) << s);
    const uint32_t v = (m < 8 ? m : 0) | ((unsigned)coord < 8 ? (uint32_t)coord : 0u) << 3 |
                       (uint32_t)(map != GX_TEXMAP_NULL && !(map & GX_TEX_DISABLE)) << 6 |
                       ((unsigned)color < 9 ? channel[color] : 7u) << 7;
    field(sdk.order[s / 2], s & 1 ? 12 : 0, 12, v);
    reg(0x28 + s / 2, sdk.order[s / 2]);
    sdk.late |= L_SU;
}
void GXSetNumTevStages(u8 n) {
    field(sdk.gen, 10, 4, n - 1u);
    sdk.late |= L_GEN;
}
void GXSetAlphaCompare(GXCompare c0, u8 r0, GXAlphaOp op, GXCompare c1, u8 r1) {
    reg(0xF3, r0 | (uint32_t)r1 << 8 | (uint32_t)c0 << 16 | (uint32_t)c1 << 19 | (uint32_t)op << 22);
}
void GXSetZTexture(GXZTexOp op, GXTexFmt format, u32 bias) {
    reg(0xF4, (uint32_t)bias);
    reg(0xF5, (format == GX_TF_Z8 ? 0u : format == GX_TF_Z16 ? 1u : 2u) | (uint32_t)op << 2);
}

/* indirect stages: kept in the registers, so the TEV compiler knows of them and says what it leaves out */
void GXSetNumIndStages(u8 n) {
    field(sdk.gen, 16, 3, n);
    sdk.late |= L_GEN | L_SU;
}
void GXSetTevIndirect(GXTevStageID s, GXIndTexStageID ind, GXIndTexFormat format, GXIndTexBiasSel bias, GXIndTexMtxID mtx, GXIndTexWrap ws,
                      GXIndTexWrap wt, GXBool add, GXBool lod, GXIndTexAlphaSel alpha) {
    reg(0x10 + (s & 15), (uint32_t)ind | (uint32_t)format << 2 | (uint32_t)bias << 4 | (uint32_t)alpha << 7 | (uint32_t)mtx << 9 |
                             (uint32_t)ws << 13 | (uint32_t)wt << 16 | (uint32_t)(lod != 0) << 19 | (uint32_t)(add != 0) << 20);
}
void GXSetTevDirect(GXTevStageID s) { reg(0x10 + (s & 15), 0); }
void GXSetTevIndWarp(GXTevStageID s, GXIndTexStageID ind, GXBool is_signed, GXBool replace, GXIndTexMtxID mtx) {
    const uint32_t wrap = replace ? 6 : 0;            /* GX_ITW_0 */
    reg(0x10 + (s & 15), (uint32_t)ind | (is_signed ? 7u : 0u) << 4 | (uint32_t)mtx << 9 | wrap << 13 | wrap << 16);
}
void GXSetIndTexMtx(GXIndTexMtxID id, const f32 m[2][3], s8 exponent) {
    const unsigned n = id >= 9 ? (unsigned)id - 9 : id >= 5 ? (unsigned)id - 5 : id ? (unsigned)id - 1 : 0;
    const uint32_t e = (uint32_t)(exponent + 17);
    for (unsigned c = 0; c < 3; c++)
        reg(6 + n * 3 + c, ((uint32_t)(int32_t)(m[0][c] * 1024) & 0x7FF) | ((uint32_t)(int32_t)(m[1][c] * 1024) & 0x7FF) << 11 |
                               (e >> c * 2 & 3) << 22);
}
void GXSetIndTexCoordScale(GXIndTexStageID ind, GXIndTexScale s, GXIndTexScale t) {
    uint32_t& v = sdk.ind_scale[ind >> 1 & 1];
    field(v, (ind & 1) * 8, 8, (uint32_t)s | (uint32_t)t << 4);
    reg(0x25 + (ind >> 1 & 1), v);
}
void GXSetIndTexOrder(GXIndTexStageID ind, GXTexCoordID coord, GXTexMapID map) {
    field(sdk.iref, (ind & 3) * 6, 6, (map == GX_TEXMAP_NULL ? 0u : (uint32_t)map & 7) | (coord == GX_TEXCOORD_NULL ? 0u : (uint32_t)coord & 7) << 3);
    reg(0x27, sdk.iref);
    sdk.late |= L_SU;
}

/* ---- pixels ---- */

void GXSetCullMode(GXCullMode mode) {
    static const uint8_t chip[4] = {0, 2, 1, 3};
    field(sdk.gen, 14, 2, chip[mode & 3]);
    sdk.late |= L_GEN;
}
void GXSetCoPlanar(GXBool enable) {
    if (enable) note(N_coplanar);
    field(sdk.gen, 19, 1, enable);
    reg(0xFE, 1u << 19);
    reg(0x00, sdk.gen);
}
void GXSetFog(GXFogType type, f32 start, f32 end, f32 near, f32 far, GXColor color) {
    uint32_t w[4];
    fog_registers((unsigned)type, start, end, near, far, w);
    for (unsigned i = 0; i < 4; i++) reg(0xEE + i, w[i]);
    reg(0xF2, color.b | (uint32_t)color.g << 8 | (uint32_t)color.r << 16);
    if (!rec.on) hw_fog((uint8_t)type, start, end, near, far);
}
void GXSetFogRangeAdj(GXBool enable, u16 center, const GXFogAdjTable* table) {
    if (enable)
        for (unsigned i = 0; i < 5; i++) reg(0xE9 + i, (table->r[i * 2] & 0xFFFu) | (table->r[i * 2 + 1] & 0xFFFu) << 12);
    reg(0xE8, ((center + 342u) & 0x3FF) | (uint32_t)(enable != 0) << 10);
}
void GXSetBlendMode(GXBlendMode mode, GXBlendFactor src, GXBlendFactor dst, GXLogicOp op) {
    uint32_t& v = sdk.cmode0;
    field(v, 0, 2, (uint32_t)(mode & 1) | (uint32_t)(mode == GX_BM_LOGIC) << 1);
    field(v, 11, 1, mode == GX_BM_SUBTRACT);
    field(v, 5, 6, (uint32_t)dst | (uint32_t)src << 3);
    field(v, 12, 4, (uint32_t)op);
    reg(0x41, v);
}
void GXSetColorUpdate(GXBool on) { field(sdk.cmode0, 3, 1, on), reg(0x41, sdk.cmode0); }
void GXSetAlphaUpdate(GXBool on) { field(sdk.cmode0, 4, 1, on), reg(0x41, sdk.cmode0); }
void GXSetDither(GXBool on) { field(sdk.cmode0, 2, 1, on), reg(0x41, sdk.cmode0); }
void GXSetZMode(GXBool test, GXCompare func, GXBool update) {
    sdk.zmode = (uint32_t)(test != 0) | (uint32_t)func << 1 | (uint32_t)(update != 0) << 4;
    reg(0x40, sdk.zmode);
}
void GXSetZCompLoc(GXBool before) { field(sdk.pe, 6, 1, before), reg(0x43, sdk.pe); }
void GXSetPixelFmt(GXPixelFmt pixel, GXZFmt16 z) {
    static const uint8_t chip[8] = {0, 1, 2, 3, 4, 4, 4, 5};
    field(sdk.pe, 0, 3, chip[pixel & 7]);
    field(sdk.pe, 3, 3, (uint32_t)z);
    reg(0x43, sdk.pe);
    field(sdk.gen, 9, 1, pixel == GX_PF_RGB565_Z16);
    sdk.late |= L_GEN;
}
void GXSetDstAlpha(GXBool enable, u8 alpha) {
    field(sdk.cmode1, 0, 9, alpha | (uint32_t)(enable != 0) << 8);
    reg(0x42, sdk.cmode1);
}

void GXSetMisc(GXMiscToken token, u32 value) {
    /* GX_MT_XF_FLUSH and the abort's wait work around faults of the GX chip */
    if (token == GX_MT_DL_SAVE_CONTEXT) sdk.save_context = value != 0;
}

} /* extern "C" */

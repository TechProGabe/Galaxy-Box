/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GD: the calls that write GX commands into a list the game keeps. The game mixes them with GD's inline functions,
 * which write to the same place through __GDCurrentDL, big-endian like these. They touch no state: the list does,
 * when it is called. */
#include "hw.h"

using namespace gxb::gx;

extern "C" GDLObj* __GDCurrentDL;
GDLObj* __GDCurrentDL;
extern "C" {
void GDOverflowed(void) { stub("GDOverflowed"); }
}

namespace {

void put(uint32_t v, unsigned bytes) {
    GDLObj& l = *__GDCurrentDL;
    if (l.ptr + bytes > l.top) return GDOverflowed();       /* the SDK calls the game back and writes on; we stop */
    while (bytes--) *l.ptr++ = (u8)(v >> bytes * 8);
}
void put_bp(uint32_t v) { put(0x61, 1), put(v, 4); }
void put_bp(unsigned r, uint32_t v) { put_bp(r << 24 | (v & 0xFFFFFF)); }
void put_cp(unsigned r, uint32_t v) { put(8, 1), put(r, 1), put(v, 4); }
void put_xf(unsigned addr, uint32_t v) { put(0x10, 1), put(0, 2), put(addr, 2), put(v, 4); }
void mask(uint32_t m) { put_bp(0xFE, m); }                  /* the next write changes only these bits */

uint32_t physical(const void* p) { return (uint32_t)(uintptr_t)p & 0x1FFFFFFF; }
uint32_t rgba(GXColor c) { return (uint32_t)c.r << 24 | (uint32_t)c.g << 16 | (uint32_t)c.b << 8 | c.a; }
unsigned map_reg(unsigned base, unsigned m) { return base + (m & 3) + (m >> 2 & 1) * 0x20; }
const uint8_t kCull[4] = {0, 2, 1, 3};

uint32_t gen(u8 texgens, u8 chans, u8 stages, u8 cull, u8 ind) {
    return texgens | (uint32_t)chans << 4 | ((stages - 1u) & 15) << 10 | (uint32_t)cull << 14 | (uint32_t)ind << 16;
}
uint32_t blend(GXBlendMode m, GXBlendFactor s, GXBlendFactor d, GXLogicOp op) {
    return (uint32_t)(m == GX_BM_BLEND || m == GX_BM_SUBTRACT) | (uint32_t)(m == GX_BM_LOGIC) << 1 | (uint32_t)d << 5 | (uint32_t)s << 8 |
           (uint32_t)(m == GX_BM_SUBTRACT) << 11 | (uint32_t)op << 12;
}
uint32_t env(GXTevOp op, GXTevBias bias, GXTevScale scale, GXBool clamp, GXTevRegID out) {
    const bool plain = op <= GX_TEV_SUB;
    return (plain ? (uint32_t)bias : 3u) << 16 | ((uint32_t)op & 1) << 18 | (uint32_t)(clamp != 0) << 19 |
           (plain ? (uint32_t)scale : (uint32_t)op >> 1 & 3) << 20 | (uint32_t)out << 22;
}
uint32_t order(GXTexCoordID coord, GXTexMapID map, GXChannelID color) {
    static const uint8_t channel[16] = {0, 1, 0, 1, 0, 1, 7, 5, 6, 0, 0, 0, 0, 0, 0, 7};
    return ((uint32_t)map & 7) | ((uint32_t)coord & 7) << 3 | (uint32_t)(map != GX_TEXMAP_NULL && !(map & GX_TEX_DISABLE)) << 6 |
           (uint32_t)channel[color & 15] << 7;
}

} /* namespace */

extern "C" {

void GDInitGDLObj(GDLObj* l, void* start, u32 length) {
    l->start = l->ptr = (u8*)start;
    l->top = l->start + length;
    l->length = length;
}
void GDFlushCurrToMem(void) {}                              /* our lists are read by the CPU */
void GDPadCurr32(void) {
    for (uint32_t n = (uint32_t)(uintptr_t)__GDCurrentDL->ptr & 31; n && n < 32; n++) put(0, 1);
}

void GDSetVtxDescv(const GXVtxDescList* list) {
    uint32_t lo = 0, hi = 0, nrm = 0;
    for (; list->attr != GX_VA_NULL; list++) {
        const uint32_t a = (uint32_t)list->attr, t = (uint32_t)list->type;
        if (a <= GX_VA_TEX7MTXIDX) lo |= (uint32_t)(t != 0) << a;
        else if (a == GX_VA_NBT) lo |= t << 11, nrm = t ? 2 : 0;
        else if (a == GX_VA_NRM) lo |= t << 11, nrm = t ? 1 : 0;
        else if (a <= GX_VA_CLR1) lo |= t << (9 + (a - GX_VA_POS) * 2);
        else if (a <= GX_VA_TEX7) hi |= t << (a - GX_VA_TEX0) * 2;
    }
    uint32_t tex = 0;
    for (unsigned i = 0; i < 8; i++) tex += bits(hi, i * 2, 2) != 0;
    put_cp(0x50, lo);
    put_cp(0x60, hi);
    put_xf(0x1008, (uint32_t)(bits(lo, 13, 2) != 0) + (bits(lo, 15, 2) != 0) + (nrm << 2) + (tex << 4));
}
void GDSetArrayRaw(GXAttr attr, u32 base, u8 stride) {
    const unsigned i = attr == GX_VA_NBT ? 1u : (unsigned)(attr - GX_VA_POS);
    put_cp(0xA0 + i, (uint32_t)base);
    put_cp(0xB0 + i, stride);
}
void GDSetArray(GXAttr attr, const void* base, u8 stride) { GDSetArrayRaw(attr, physical(base), stride); }
void GDSetCurrentMtx(u32 pn, u32 t0, u32 t1, u32 t2, u32 t3, u32 t4, u32 t5, u32 t6, u32 t7) {
    const uint32_t a = (uint32_t)(pn | t0 << 6 | t1 << 12 | t2 << 18 | t3 << 24), b = (uint32_t)(t4 | t5 << 6 | t6 << 12 | t7 << 18);
    put_cp(0x30, a);
    put_cp(0x40, b);
    put(0x10, 1), put(1, 2), put(0x1018, 2), put(a, 4), put(b, 4);
}
void GDSetTexCoordGen(GXTexCoordID coord, GXTexGenType func, GXTexGenSrc src, GXBool normalize, u32 post) {
    static const uint8_t rows[21] = {0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 5, 5, 5, 5, 5, 5, 5, 2, 2};
    const unsigned s = src > GX_TG_COLOR1 ? 0u : (unsigned)src;
    uint32_t v = (uint32_t)rows[s] << 7 | (uint32_t)(s <= GX_TG_TANGENT) << 2 | 5u << 12;
    if (s >= GX_TG_TEXCOORD0 && s <= GX_TG_TEXCOORD6) v = (v & ~(7u << 12)) | (s - GX_TG_TEXCOORD0) << 12;
    if (func == GX_TG_MTX3x4) v |= 1u << 1;
    else if (func >= GX_TG_BUMP0 && func <= GX_TG_BUMP7) v |= 1u << 4 | (uint32_t)(func - GX_TG_BUMP0) << 15;
    else if (func == GX_TG_SRTG) v |= (src == GX_TG_COLOR0 ? 2u : 3u) << 4;
    put_xf(0x1040 + (unsigned)coord, v);
    put_xf(0x1050 + (unsigned)coord, (uint32_t)(post - GX_PTTEXMTX0) | (uint32_t)(normalize != 0) << 8);
}
void GDSetCullMode(GXCullMode mode) {
    mask(3u << 14);
    put_bp(0x00, (uint32_t)kCull[mode & 3] << 14);
}
void GDSetGenMode(u8 texgens, u8 chans, u8 stages) {
    mask(0xFu | 3u << 4 | 0xFu << 10);
    put_bp(0x00, gen(texgens, chans, stages, 0, 0));
    put_xf(0x1009, chans);
    put_xf(0x103F, texgens);
}
void GDSetGenMode2(u8 texgens, u8 chans, u8 stages, u8 ind, GXCullMode cull) {
    mask(0xFu | 3u << 4 | 0xFu << 10 | 3u << 14 | 7u << 16);
    put_bp(0x00, gen(texgens, chans, stages, kCull[cull & 3], ind));
    put_xf(0x1009, chans);
    put_xf(0x103F, texgens);
}
void GDSetTevDirect(GXTevStageID s) { put_bp(0x10 + ((unsigned)s & 15), 0); }
void GDSetChanAmbColor(GXChannelID c, GXColor color) { put_xf(0x100A + (c & 1), rgba(color)); }
void GDSetChanMatColor(GXChannelID c, GXColor color) { put_xf(0x100C + (c & 1), rgba(color)); }
void GDSetChanCtrl(GXChannelID c, GXBool enable, GXColorSrc amb, GXColorSrc mat, u32 lights, GXDiffuseFn diff, GXAttnFn attn) {
    const uint32_t v = (uint32_t)mat | (uint32_t)(enable != 0) << 1 | ((uint32_t)lights & 15) << 2 | (uint32_t)amb << 6 |
                       (attn == GX_AF_SPEC ? 0u : (uint32_t)diff) << 7 | (uint32_t)(attn != GX_AF_NONE) << 9 |
                       (uint32_t)(attn != GX_AF_SPEC) << 10 | ((uint32_t)lights >> 4 & 15) << 11;
    put_xf(0x100E + (c & 3), v);
    if (c == GX_COLOR0A0 || c == GX_COLOR1A1) put_xf(0x100E + ((unsigned)c - 2), v);
}
void GDSetFog(GXFogType type, f32 start, f32 end, f32 near, f32 far, GXColor color) {
    uint32_t w[4];
    fog_registers((unsigned)type, start, end, near, far, w);
    for (unsigned i = 0; i < 4; i++) put_bp(0xEE + i, w[i]);
    put_bp(0xF2, color.b | (uint32_t)color.g << 8 | (uint32_t)color.r << 16);
}
void GDSetBlendMode(GXBlendMode m, GXBlendFactor s, GXBlendFactor d, GXLogicOp op) {
    mask(3u | 0xFFE0u);
    put_bp(0x41, blend(m, s, d, op));
}
void GDSetBlendModeEtc(GXBlendMode m, GXBlendFactor s, GXBlendFactor d, GXLogicOp op, GXBool color, GXBool alpha, GXBool dither) {
    put_bp(0x41, blend(m, s, d, op) | (uint32_t)(dither != 0) << 2 | (uint32_t)(color != 0) << 3 | (uint32_t)(alpha != 0) << 4);
}
void GDSetZMode(GXBool test, GXCompare func, GXBool update) {
    put_bp(0x40, (uint32_t)(test != 0) | (uint32_t)func << 1 | (uint32_t)(update != 0) << 4);
}
void GDSetDstAlpha(GXBool enable, u8 alpha) { put_bp(0x42, alpha | (uint32_t)(enable != 0) << 8); }
void GDSetTevColorCalc(GXTevStageID s, GXTevColorArg a, GXTevColorArg b, GXTevColorArg c, GXTevColorArg d, GXTevOp op, GXTevBias bias,
                       GXTevScale scale, GXBool clamp, GXTevRegID out) {
    put_bp(0xC0 + (unsigned)s * 2, (uint32_t)d | (uint32_t)c << 4 | (uint32_t)b << 8 | (uint32_t)a << 12 | env(op, bias, scale, clamp, out));
}
void GDSetTevAlphaCalcAndSwap(GXTevStageID s, GXTevAlphaArg a, GXTevAlphaArg b, GXTevAlphaArg c, GXTevAlphaArg d, GXTevOp op, GXTevBias bias,
                              GXTevScale scale, GXBool clamp, GXTevRegID out, GXTevSwapSel ras, GXTevSwapSel tex) {
    put_bp(0xC1 + (unsigned)s * 2, (uint32_t)ras | (uint32_t)tex << 2 | (uint32_t)d << 4 | (uint32_t)c << 7 | (uint32_t)b << 10 |
                                       (uint32_t)a << 13 | env(op, bias, scale, clamp, out));
}
void GDSetTevColor(GXTevRegID r, GXColor c) {
    put_bp(0xE0 + (unsigned)r * 2, c.r | (uint32_t)c.a << 12);
    for (int i = 0; i < 3; i++) put_bp(0xE1 + (unsigned)r * 2, c.b | (uint32_t)c.g << 12);    /* three times: lists have fixed sizes */
}
void GDSetAlphaCompare(GXCompare c0, u8 r0, GXAlphaOp op, GXCompare c1, u8 r1) {
    put_bp(0xF3, r0 | (uint32_t)r1 << 8 | (uint32_t)c0 << 16 | (uint32_t)c1 << 19 | (uint32_t)op << 22);
}
void GDSetTevOrder(GXTevStageID even, GXTexCoordID coord0, GXTexMapID map0, GXChannelID color0, GXTexCoordID coord1, GXTexMapID map1,
                   GXChannelID color1) {
    put_bp(0x28 + (unsigned)even / 2, order(coord0, map0, color0) | order(coord1, map1, color1) << 12);
}
void GDSetTexLookupMode(GXTexMapID m, GXTexWrapMode ws, GXTexWrapMode wt, GXTexFilter min, GXTexFilter mag, f32 min_lod, f32 max_lod,
                        f32 bias, GXBool bias_clamp, GXBool edge_lod, GXAnisotropy aniso) {
    static const uint8_t filter[8] = {0, 4, 1, 5, 2, 6, 0, 0};
    put_bp(map_reg(0x80, (unsigned)m), (uint32_t)ws | (uint32_t)wt << 2 | (uint32_t)(mag == GX_LINEAR) << 4 | (uint32_t)filter[min & 7] << 5 |
                                           (uint32_t)(!edge_lod) << 8 | ((uint32_t)(int32_t)(bias * 32) & 0xFF) << 9 | (uint32_t)aniso << 19 |
                                           (uint32_t)(bias_clamp != 0) << 21);
    put_bp(map_reg(0x84, (unsigned)m), ((uint32_t)(min_lod * 16) & 0xFF) | ((uint32_t)(max_lod * 16) & 0xFF) << 8);
}
void GDSetTexImgAttr(GXTexMapID m, u16 w, u16 h, GXTexFmt format) {
    put_bp(map_reg(0x88, (unsigned)m), ((w - 1u) & 0x3FF) | ((h - 1u) & 0x3FF) << 10 | ((uint32_t)format & 15) << 20);
}
void GDSetTexImgPtr(GXTexMapID m, void* image) { put_bp(map_reg(0x94, (unsigned)m), physical(image) >> 5); }

} /* extern "C" */

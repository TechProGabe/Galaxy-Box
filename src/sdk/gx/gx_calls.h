/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every GX and GD call this folder defines, for code that doesn't use Petari's headers. tests/gx/run.py checks that
 * calls.def lists them all. */
#ifndef GXB_GX_CALLS_H
#define GXB_GX_CALLS_H
#include "gx_sdk.h"
#ifndef GXB_GX_PETARI
extern "C" {
/* api.cpp: state */
void GXSetVtxDesc(GXAttr attr, GXAttrType type);
void GXClearVtxDesc(void);
void GXSetVtxAttrFmt(GXVtxFmt fmt, GXAttr attr, GXCompCnt cnt, GXCompType type, u8 frac);
void GXSetVtxAttrFmtv(GXVtxFmt fmt, const GXVtxAttrFmtList* list);
void GXSetArray(GXAttr attr, const void* base, u8 stride);
void GXInvalidateVtxCache(void);
void GXBegin(GXPrimitive type, GXVtxFmt fmt, u16 count);
void GXSetLineWidth(u8 width, GXTexOffset offsets);
void GXSetPointSize(u8 size, GXTexOffset offsets);
void GXEnableTexOffsets(GXTexCoordID coord, GXBool line, GXBool point);
void GXBeginDisplayList(void* list, u32 size);
u32 GXEndDisplayList(void);
void GXCallDisplayList(const void* list, u32 bytes);
void GXSetProjection(const f32 m[4][4], GXProjectionType type);
void GXSetProjectionv(const f32* p);
void GXGetProjectionv(f32* p);
void GXSetViewport(f32 x, f32 y, f32 w, f32 h, f32 near, f32 far);
void GXGetViewportv(f32* v);
void GXSetZScaleOffset(f32 scale, f32 offset);
void GXSetScissor(u32 x, u32 y, u32 w, u32 h);
void GXGetScissor(u32* x, u32* y, u32* w, u32* h);
void GXSetScissorBoxOffset(s32 x, s32 y);
void GXSetClipMode(GXClipMode mode);
void GXProject(f32 x, f32 y, f32 z, const f32 m[3][4], const f32* p, const f32* v, f32* sx, f32* sy, f32* sz);
void GXLoadPosMtxImm(const f32 m[3][4], u32 id);
void GXLoadPosMtxIndx(u16 index, u32 id);
void GXLoadNrmMtxImm(const f32 m[3][4], u32 id);
void GXLoadNrmMtxImm3x3(const f32 m[3][3], u32 id);
void GXLoadNrmMtxIndx3x3(u16 index, u32 id);
void GXLoadTexMtxImm(const f32 m[][4], u32 id, GXTexMtxType type);
void GXLoadTexMtxIndx(u16 index, u32 id, GXTexMtxType type);
void GXSetCurrentMtx(u32 id);
void GXSetTexCoordGen2(GXTexCoordID coord, GXTexGenType func, GXTexGenSrc src, u32 mtx, GXBool normalize, u32 post);
void GXSetNumTexGens(u8 n);
void GXSetTexCoordScaleManually(GXTexCoordID coord, GXBool enable, u16 s, u16 t);
void GXInitLightAttn(GXLightObj* o, f32 a0, f32 a1, f32 a2, f32 k0, f32 k1, f32 k2);
void GXInitLightSpot(GXLightObj* o, f32 cutoff, GXSpotFn fn);
void GXInitLightDistAttn(GXLightObj* o, f32 dist, f32 bright, GXDistAttnFn fn);
void GXInitLightPos(GXLightObj* o, f32 x, f32 y, f32 z);
void GXInitLightDir(GXLightObj* o, f32 x, f32 y, f32 z);
void GXInitSpecularDirHA(GXLightObj* o, f32 nx, f32 ny, f32 nz, f32 hx, f32 hy, f32 hz);
void GXInitSpecularDir(GXLightObj* o, f32 x, f32 y, f32 z);
void GXInitLightColor(GXLightObj* o, GXColor c);
void GXLoadLightObjImm(const GXLightObj* o, GXLightID id);
void GXSetChanAmbColor(GXChannelID chan, GXColor c);
void GXSetChanMatColor(GXChannelID chan, GXColor c);
void GXSetNumChans(u8 n);
void GXSetChanCtrl(GXChannelID chan, GXBool enable, GXColorSrc amb, GXColorSrc mat, u32 lights, GXDiffuseFn diff, GXAttnFn attn);
void GXInitTexObj(GXTexObj* o, void* image, u16 w, u16 h, GXTexFmt format, GXTexWrapMode ws, GXTexWrapMode wt, GXBool mipmap);
void GXInitTexObjCI(GXTexObj* o, void* image, u16 w, u16 h, GXCITexFmt format, GXTexWrapMode ws, GXTexWrapMode wt, GXBool mipmap, u32 tlut);
void GXInitTexObjTlut(GXTexObj* o, u32 tlut);
void GXInitTexObjLOD(GXTexObj* o, GXTexFilter min, GXTexFilter mag, f32 min_lod, f32 max_lod, f32 bias, GXBool bias_clamp, GXBool edge_lod, GXAnisotropy aniso);
void GXGetTexObjAll(const GXTexObj* o, void** image, u16* w, u16* h, GXTexFmt* format, GXTexWrapMode* ws, GXTexWrapMode* wt, GXBool* mipmap);
void GXGetTexObjLODAll(const GXTexObj* o, GXTexFilter* min, GXTexFilter* mag, f32* min_lod, f32* max_lod, f32* bias, GXBool* bias_clamp, GXBool* edge_lod, GXAnisotropy* aniso);
GXTexFmt GXGetTexObjFmt(const GXTexObj* o);
GXBool GXGetTexObjMipMap(const GXTexObj* o);
u32 GXGetTexObjTlut(const GXTexObj* o);
void GXLoadTexObj(const GXTexObj* o, GXTexMapID id);
void GXInitTlutObj(GXTlutObj* o, void* colors, GXTlutFmt format, u16 entries);
void GXLoadTlut(const GXTlutObj* o, u32 name);
void GXInvalidateTexAll(void);
void GXTexModeSync(void);
void GXInitTexCacheRegion(GXTexRegion* region, GXBool, u32, GXTexCacheSize, u32, GXTexCacheSize);
u32 GXGetTexBufferSize(u16 w, u16 h, u32 format, GXBool mipmap, u8 max_lod);
void GXSetTevColorIn(GXTevStageID s, GXTevColorArg a, GXTevColorArg b, GXTevColorArg c, GXTevColorArg d);
void GXSetTevAlphaIn(GXTevStageID s, GXTevAlphaArg a, GXTevAlphaArg b, GXTevAlphaArg c, GXTevAlphaArg d);
void GXSetTevColorOp(GXTevStageID s, GXTevOp op, GXTevBias bias, GXTevScale scale, GXBool clamp, GXTevRegID out);
void GXSetTevAlphaOp(GXTevStageID s, GXTevOp op, GXTevBias bias, GXTevScale scale, GXBool clamp, GXTevRegID out);
void GXSetTevOp(GXTevStageID s, GXTevMode mode);
void GXSetTevColor(GXTevRegID r, GXColor c);
void GXSetTevColorS10(GXTevRegID r, GXColorS10 c);
void GXSetTevKColor(GXTevKColorID r, GXColor c);
void GXSetTevKColorSel(GXTevStageID s, GXTevKColorSel sel);
void GXSetTevKAlphaSel(GXTevStageID s, GXTevKAlphaSel sel);
void GXSetTevSwapMode(GXTevStageID s, GXTevSwapSel ras, GXTevSwapSel tex_);
void GXSetTevSwapModeTable(GXTevSwapSel table, GXTevColorChan r, GXTevColorChan g, GXTevColorChan b, GXTevColorChan a);
void GXSetTevOrder(GXTevStageID stage, GXTexCoordID coord, GXTexMapID map, GXChannelID color);
void GXSetNumTevStages(u8 n);
void GXSetAlphaCompare(GXCompare c0, u8 r0, GXAlphaOp op, GXCompare c1, u8 r1);
void GXSetZTexture(GXZTexOp op, GXTexFmt format, u32 bias);
void GXSetNumIndStages(u8 n);
void GXSetTevIndirect(GXTevStageID s, GXIndTexStageID ind, GXIndTexFormat format, GXIndTexBiasSel bias, GXIndTexMtxID mtx, GXIndTexWrap ws, GXIndTexWrap wt, GXBool add, GXBool lod, GXIndTexAlphaSel alpha);
void GXSetTevDirect(GXTevStageID s);
void GXSetTevIndWarp(GXTevStageID s, GXIndTexStageID ind, GXBool is_signed, GXBool replace, GXIndTexMtxID mtx);
void GXSetIndTexMtx(GXIndTexMtxID id, const f32 m[2][3], s8 exponent);
void GXSetIndTexCoordScale(GXIndTexStageID ind, GXIndTexScale s, GXIndTexScale t);
void GXSetIndTexOrder(GXIndTexStageID ind, GXTexCoordID coord, GXTexMapID map);
void GXSetCullMode(GXCullMode mode);
void GXSetCoPlanar(GXBool enable);
void GXSetFog(GXFogType type, f32 start, f32 end, f32 near, f32 far, GXColor color);
void GXSetFogRangeAdj(GXBool enable, u16 center, const GXFogAdjTable* table);
void GXSetBlendMode(GXBlendMode mode, GXBlendFactor src, GXBlendFactor dst, GXLogicOp op);
void GXSetColorUpdate(GXBool on);
void GXSetAlphaUpdate(GXBool on);
void GXSetDither(GXBool on);
void GXSetZMode(GXBool test, GXCompare func, GXBool update);
void GXSetZCompLoc(GXBool before);
void GXSetPixelFmt(GXPixelFmt pixel, GXZFmt16 z);
void GXSetDstAlpha(GXBool enable, u8 alpha);
void GXSetMisc(GXMiscToken token, u32 value);

/* stream.cpp: vertices */
void GXCmd1u8(const u8 x);
void GXCmd1u16(const u16 x);
void GXCmd1u32(const u32 x);
void GXCmd1f32(const f32 x);
void GXPosition3f32(const f32 x, const f32 y, const f32 z);
void GXPosition3s16(const s16 x, const s16 y, const s16 z);
void GXPosition3u16(const u16 x, const u16 y, const u16 z);
void GXPosition3u8(const u8 x, const u8 y, const u8 z);
void GXPosition3s8(const s8 x, const s8 y, const s8 z);
void GXPosition2f32(const f32 x, const f32 y);
void GXPosition2u16(const u16 x, const u16 y);
void GXPosition2s16(const s16 x, const s16 y);
void GXPosition2u8(const u8 x, const u8 y);
void GXPosition2s8(const s8 x, const s8 y);
void GXPosition1x8(const u8 x);
void GXNormal3f32(const f32 x, const f32 y, const f32 z);
void GXNormal1x8(const u8 x);
void GXColor4u8(const u8 r, const u8 g, const u8 b, const u8 a);
void GXColor1u32(const u32 x);
void GXTexCoord2f32(const f32 s, const f32 t);
void GXTexCoord2s16(const s16 s, const s16 t);
void GXTexCoord2u16(const u16 s, const u16 t);
void GXTexCoord2u8(const u8 s, const u8 t);
void GXTexCoord1x8(const u8 x);

/* frame.cpp: frame, copies, waiting */
GXFifoObj* GXInit(void* base, u32 size);
void GXSetDispCopySrc(u16 x, u16 y, u16 w, u16 h);
void GXSetTexCopySrc(u16 x, u16 y, u16 w, u16 h);
void GXSetDispCopyDst(u16 w, u16 h);
void GXSetTexCopyDst(u16 w, u16 h, GXTexFmt format, GXBool half);
void GXSetDispCopyFrame2Field(GXCopyMode mode);
void GXSetCopyClamp(GXFBClamp);
u16 GXGetNumXfbLines(u16 height, f32 y);
f32 GXGetYScaleFactor(u16 efb, u16 xfb);
u32 GXSetDispCopyYScale(f32 y);
void GXSetCopyClear(GXColor c, u32 z);
void GXSetCopyFilter(GXBool, const u8[12][2], GXBool on, const u8 v[7]);
void GXSetDispCopyGamma(GXGamma g);
void GXCopyDisp(void* dest, GXBool clear);
void GXCopyTex(void* dest, GXBool clear);
void GXClearBoundingBox(void);
void GXFlush(void);
void GXPixModeSync(void);
void GXAbortFrame(void);
void GXSetDrawSync(u16 token);
GXDrawSyncCallback GXSetDrawSyncCallback(GXDrawSyncCallback f);
GXDrawDoneCallback GXSetDrawDoneCallback(GXDrawDoneCallback f);
void GXSetDrawDone(void);
void GXWaitDrawDone(void);
void GXDrawDone(void);
void GXPokeAlphaRead(GXAlphaReadMode);
void GXPeekZ(u16 x, u16 y, u32* z);
void GXPeekARGB(u16 x, u16 y, u32* color);
GXBool GXGetCPUFifo(GXFifoObj* out);
void GXGetFifoPtrs(const GXFifoObj* fifo_, void** read, void** write);
void GXGetGPStatus(GXBool* over, GXBool* under, GXBool* read_idle, GXBool* command_idle, GXBool* break_point);
void GXEnableBreakPt(void*);
void GXDisableBreakPt(void);
void GXReadXfRasMetric(u32* xf_in, u32* xf_out, u32* ras, u32* clocks);

/* gd.cpp: writing display lists */
void GDOverflowed(void);
void GDInitGDLObj(GDLObj* l, void* start, u32 length);
void GDFlushCurrToMem(void);
void GDPadCurr32(void);
void GDSetVtxDescv(const GXVtxDescList* list);
void GDSetArrayRaw(GXAttr attr, u32 base, u8 stride);
void GDSetArray(GXAttr attr, const void* base, u8 stride);
void GDSetCurrentMtx(u32 pn, u32 t0, u32 t1, u32 t2, u32 t3, u32 t4, u32 t5, u32 t6, u32 t7);
void GDSetTexCoordGen(GXTexCoordID coord, GXTexGenType func, GXTexGenSrc src, GXBool normalize, u32 post);
void GDSetCullMode(GXCullMode mode);
void GDSetGenMode(u8 texgens, u8 chans, u8 stages);
void GDSetGenMode2(u8 texgens, u8 chans, u8 stages, u8 ind, GXCullMode cull);
void GDSetTevDirect(GXTevStageID s);
void GDSetChanAmbColor(GXChannelID c, GXColor color);
void GDSetChanMatColor(GXChannelID c, GXColor color);
void GDSetChanCtrl(GXChannelID c, GXBool enable, GXColorSrc amb, GXColorSrc mat, u32 lights, GXDiffuseFn diff, GXAttnFn attn);
void GDSetFog(GXFogType type, f32 start, f32 end, f32 near, f32 far, GXColor color);
void GDSetBlendMode(GXBlendMode m, GXBlendFactor s, GXBlendFactor d, GXLogicOp op);
void GDSetBlendModeEtc(GXBlendMode m, GXBlendFactor s, GXBlendFactor d, GXLogicOp op, GXBool color, GXBool alpha, GXBool dither);
void GDSetZMode(GXBool test, GXCompare func, GXBool update);
void GDSetDstAlpha(GXBool enable, u8 alpha);
void GDSetTevColorCalc(GXTevStageID s, GXTevColorArg a, GXTevColorArg b, GXTevColorArg c, GXTevColorArg d, GXTevOp op, GXTevBias bias, GXTevScale scale, GXBool clamp, GXTevRegID out);
void GDSetTevAlphaCalcAndSwap(GXTevStageID s, GXTevAlphaArg a, GXTevAlphaArg b, GXTevAlphaArg c, GXTevAlphaArg d, GXTevOp op, GXTevBias bias, GXTevScale scale, GXBool clamp, GXTevRegID out, GXTevSwapSel ras, GXTevSwapSel tex);
void GDSetTevColor(GXTevRegID r, GXColor c);
void GDSetAlphaCompare(GXCompare c0, u8 r0, GXAlphaOp op, GXCompare c1, u8 r1);
void GDSetTevOrder(GXTevStageID even, GXTexCoordID coord0, GXTexMapID map0, GXChannelID color0, GXTexCoordID coord1, GXTexMapID map1, GXChannelID color1);
void GDSetTexLookupMode(GXTexMapID m, GXTexWrapMode ws, GXTexWrapMode wt, GXTexFilter min, GXTexFilter mag, f32 min_lod, f32 max_lod, f32 bias, GXBool bias_clamp, GXBool edge_lod, GXAnisotropy aniso);
void GDSetTexImgAttr(GXTexMapID m, u16 w, u16 h, GXTexFmt format);
void GDSetTexImgPtr(GXTexMapID m, void* image);

extern GXRenderModeObj GXNtsc480Int;
} /* extern "C" */
#endif
#endif

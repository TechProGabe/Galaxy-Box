// The parts of GX that the main loop calls and tests/video doesn't look at. No header, so that a name is enough.
#define NOTHING(name) extern "C" void name() {}
NOTHING(C_MTXOrtho) NOTHING(GXAbortFrame) NOTHING(GXBegin) NOTHING(GXClearVtxDesc) NOTHING(GXCmd1u32) NOTHING(GXCmd1u8)
NOTHING(GXDisableBreakPt) NOTHING(GXGetGPStatus) NOTHING(GXInitTexObj) NOTHING(GXInitTexObjLOD) NOTHING(GXInvalidateTexAll)
NOTHING(GXInvalidateVtxCache) NOTHING(GXLoadPosMtxImm) NOTHING(GXLoadTexObj) NOTHING(GXPosition2u16) NOTHING(GXReadXfRasMetric)
NOTHING(GXSetAlphaCompare) NOTHING(GXSetAlphaUpdate) NOTHING(GXSetBlendMode) NOTHING(GXSetChanCtrl) NOTHING(GXSetCopyClamp)
NOTHING(GXSetCopyClear) NOTHING(GXSetCopyFilter) NOTHING(GXSetCullMode) NOTHING(GXSetCurrentMtx) NOTHING(GXSetDispCopyDst)
NOTHING(GXSetDispCopyGamma) NOTHING(GXSetDispCopySrc) NOTHING(GXSetDispCopyYScale) NOTHING(GXSetDither)
NOTHING(GXSetDrawDoneCallback) NOTHING(GXSetDstAlpha) NOTHING(GXSetNumChans) NOTHING(GXSetNumTevStages) NOTHING(GXSetNumTexGens)
NOTHING(GXSetPixelFmt) NOTHING(GXSetProjection) NOTHING(GXSetScissor) NOTHING(GXSetTevAlphaIn) NOTHING(GXSetTevAlphaOp)
NOTHING(GXSetTevColor) NOTHING(GXSetTevColorIn) NOTHING(GXSetTevColorOp) NOTHING(GXSetTevOrder) NOTHING(GXSetTexCoordGen2)
NOTHING(GXSetViewport) NOTHING(GXSetVtxAttrFmt) NOTHING(GXSetVtxDesc) NOTHING(GXSetZCompLoc) NOTHING(GXSetZMode)
NOTHING(GXSetZTexture) NOTHING(GXTexCoord2u8) NOTHING(OSCreateAlarm) NOTHING(OSCancelAlarm) NOTHING(OSSetAlarm)
NOTHING(gxb_clear_picture)
extern "C" float GXGetYScaleFactor() { return 1; }
extern "C" unsigned short GXGetNumXfbLines() { return 456; }
// J2DOrthoGraph, which only the debug console draws with: its constructor and setPort().
NOTHING(_ZN13J2DOrthoGraphC1Effffff) NOTHING(_ZN13J2DOrthoGraph7setPortEv)

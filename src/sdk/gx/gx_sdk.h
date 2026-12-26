/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The GX types and names this folder uses. In the Xbox and host builds they come from Petari's headers, which
 * also proves that every function here has the signature the game calls. In the tests they come from below, so
 * those need no Petari.
 * Values are GX's; sizes are the console's. */
#ifndef GXB_GX_SDK_H
#define GXB_GX_SDK_H

#include "libc.h"

#ifdef GXB_GX_PETARI
#include <revolution/gd.h>
#include <revolution/gx.h>
#undef gx                          /* Petari's name for a struct of its own */
#else

#include <stdint.h>

typedef uint8_t u8;
typedef int8_t s8;
typedef uint16_t u16;
typedef int16_t s16;
#if UINTPTR_MAX == 0xFFFFFFFFu
typedef unsigned long u32;
typedef long s32;
#else
typedef uint32_t u32;
typedef int32_t s32;
#endif
typedef float f32;
typedef u8 GXBool;

/* enums are 4 bytes in the game's build */
typedef int GXAttr, GXVtxFmt, GXAttrType, GXTexCoordID, GXTexGenType, GXTexGenSrc, GXCompType, GXCompCnt, GXChannelID,
    GXColorSrc, GXTexMapID, GXIndTexFormat, GXIndTexBiasSel, GXIndTexAlphaSel, GXIndTexMtxID, GXIndTexWrap, GXIndTexScale,
    GXIndTexStageID, GXTevStageID, GXTexFmt, GXCITexFmt, GXCullMode, GXClipMode, GXTexWrapMode, GXTexFilter, GXLightID,
    GXDiffuseFn, GXAttnFn, GXSpotFn, GXDistAttnFn, GXTevRegID, GXTevOp, GXTevColorArg, GXTevAlphaArg, GXTevBias, GXTevScale,
    GXTevKColorID, GXTevKColorSel, GXTevKAlphaSel, GXTevSwapSel, GXTevColorChan, GXTevMode, GXAlphaOp, GXFogType, GXBlendMode,
    GXBlendFactor, GXCompare, GXLogicOp, GXPixelFmt, GXZFmt16, GXGamma, GXProjectionType, GXFBClamp, GXAnisotropy, GXZTexOp,
    GXAlphaReadMode, GXTexMtxType, GXPrimitive, GXTexOffset, GXCopyMode, GXMiscToken, GXTlutFmt, GXTexCacheSize;

typedef struct { u8 r, g, b, a; } GXColor;
typedef struct { s16 r, g, b, a; } GXColorS10;
typedef struct { u32 dummy[8]; } GXTexObj;
typedef struct { u32 dummy[3]; } GXTlutObj;
typedef struct { u32 dummy[16]; } GXLightObj;
typedef struct { u32 dummy[4]; } GXTexRegion;
typedef struct { u16 r[10]; } GXFogAdjTable;
typedef struct { u8 pad[128]; } GXFifoObj;
typedef struct { GXAttr attr; GXAttrType type; } GXVtxDescList;
typedef struct { GXAttr attr; GXCompCnt cnt; GXCompType type; u8 frac; } GXVtxAttrFmtList;
typedef struct {
    int viTVmode;
    u16 fbWidth, efbHeight, xfbHeight, viXOrigin, viYOrigin, viWidth, viHeight;
    int xFBmode;
    u8 field_rendering;
    GXBool aa;
    u8 sample_pattern[12][2];
    u8 vfilter[7];
} GXRenderModeObj;
typedef void (*GXDrawSyncCallback)(u16 token);
typedef void (*GXDrawDoneCallback)(void);

typedef struct {
    u8* start;
    u32 length;
    u8* ptr;
    u8* top;
} GDLObj;
extern "C" GDLObj* __GDCurrentDL;

enum { GX_FALSE, GX_TRUE };
enum {
    GX_VA_PNMTXIDX, GX_VA_TEX0MTXIDX, GX_VA_TEX7MTXIDX = 8, GX_VA_POS, GX_VA_NRM, GX_VA_CLR0, GX_VA_CLR1, GX_VA_TEX0,
    GX_VA_TEX7 = 20, GX_POS_MTX_ARRAY, GX_NRM_MTX_ARRAY, GX_TEX_MTX_ARRAY, GX_LIGHT_ARRAY, GX_VA_NBT, GX_VA_NULL = 255
};
enum { GX_NONE, GX_DIRECT, GX_INDEX8, GX_INDEX16 };
enum { GX_VTXFMT0, GX_VTXFMT7 = 7 };
enum { GX_U8, GX_S8, GX_U16, GX_S16, GX_F32 };
enum { GX_RGB565, GX_RGB8, GX_RGBX8, GX_RGBA4, GX_RGBA6, GX_RGBA8 };
enum { GX_POS_XY, GX_POS_XYZ };
enum { GX_NRM_XYZ, GX_NRM_NBT, GX_NRM_NBT3 };
enum { GX_CLR_RGB, GX_CLR_RGBA };
enum { GX_TEX_S, GX_TEX_ST };
enum { GX_QUADS = 0x80, GX_TRIANGLES = 0x90, GX_TRIANGLESTRIP = 0x98, GX_TRIANGLEFAN = 0xA0, GX_LINES = 0xA8,
       GX_LINESTRIP = 0xB0, GX_POINTS = 0xB8 };
enum { GX_TEXCOORD0, GX_TEXCOORD1, GX_TEXCOORD_NULL = 255 };
enum { GX_TEXMAP0, GX_TEXMAP1, GX_TEXMAP2, GX_TEXMAP_NULL = 255, GX_TEX_DISABLE = 256 };
enum { GX_TG_MTX3x4, GX_TG_MTX2x4, GX_TG_BUMP0, GX_TG_BUMP7 = 9, GX_TG_SRTG };
enum { GX_TG_POS, GX_TG_NRM, GX_TG_BINRM, GX_TG_TANGENT, GX_TG_TEX0, GX_TG_TEX1, GX_TG_TEX7 = 11, GX_TG_TEXCOORD0,
       GX_TG_TEXCOORD6 = 18, GX_TG_COLOR0, GX_TG_COLOR1 };
enum { GX_PNMTX0 = 0, GX_PNMTX1 = 3, GX_TEXMTX0 = 30, GX_TEXMTX1 = 33, GX_IDENTITY = 60, GX_PTTEXMTX0 = 64, GX_PTIDENTITY = 125 };
enum { GX_MTX3x4, GX_MTX2x4 };
enum { GX_COLOR0, GX_COLOR1, GX_ALPHA0, GX_ALPHA1, GX_COLOR0A0, GX_COLOR1A1, GX_COLOR_ZERO, GX_ALPHA_BUMP, GX_ALPHA_BUMPN,
       GX_COLOR_NULL = 255 };
enum { GX_SRC_REG, GX_SRC_VTX };
enum { GX_DF_NONE, GX_DF_SIGN, GX_DF_CLAMP };
enum { GX_AF_SPEC, GX_AF_SPOT, GX_AF_NONE };
enum { GX_SP_OFF, GX_SP_FLAT, GX_SP_COS, GX_SP_COS2, GX_SP_SHARP, GX_SP_RING1, GX_SP_RING2 };
enum { GX_DA_OFF, GX_DA_GENTLE, GX_DA_MEDIUM, GX_DA_STEEP };
enum { GX_LIGHT_NULL = 0, GX_LIGHT0 = 1 };
enum { GX_TF_I4, GX_TF_I8, GX_TF_IA4, GX_TF_IA8, GX_TF_RGB565, GX_TF_RGB5A3, GX_TF_RGBA8, GX_TF_CMPR = 0xE, GX_TF_Z8 = 0x11,
       GX_TF_Z16 = 0x13, GX_TF_Z24X8 = 0x16, GX_CTF_YUVA8 = 0x26,
       GX_CTF_A8 = 0x27, GX_CTF_R8 = 0x28, GX_CTF_G8 = 0x29, GX_CTF_B8 = 0x2A };
enum { GX_TF_C4 = 8, GX_TF_C8, GX_TF_C14X2 };
enum { GX_CLAMP, GX_REPEAT, GX_MIRROR };
enum { GX_NEAR, GX_LINEAR, GX_NEAR_MIP_NEAR, GX_LIN_MIP_NEAR, GX_NEAR_MIP_LIN, GX_LIN_MIP_LIN };
enum { GX_ANISO_1 };
enum { GX_CULL_NONE, GX_CULL_FRONT, GX_CULL_BACK, GX_CULL_ALL };
enum { GX_CLIP_ENABLE, GX_CLIP_DISABLE };
enum { GX_TEVSTAGE0, GX_TEVSTAGE1 };
enum { GX_TEVPREV, GX_TEVREG0, GX_TEVREG1, GX_TEVREG2 };
enum { GX_TEV_ADD, GX_TEV_SUB, GX_TEV_COMP_R8_GT = 8, GX_TEV_COMP_R8_EQ };
enum { GX_TB_ZERO, GX_TB_ADDHALF, GX_TB_SUBHALF };
enum { GX_CS_SCALE_1, GX_CS_SCALE_2, GX_CS_SCALE_4, GX_CS_DIVIDE_2 };
enum { GX_CC_CPREV, GX_CC_APREV, GX_CC_C0, GX_CC_A0, GX_CC_C1, GX_CC_A1, GX_CC_C2, GX_CC_A2, GX_CC_TEXC, GX_CC_TEXA,
       GX_CC_RASC, GX_CC_RASA, GX_CC_ONE, GX_CC_HALF, GX_CC_KONST, GX_CC_ZERO };
enum { GX_CA_APREV, GX_CA_A0, GX_CA_A1, GX_CA_A2, GX_CA_TEXA, GX_CA_RASA, GX_CA_KONST, GX_CA_ZERO };
enum { GX_KCOLOR0, GX_KCOLOR1, GX_KCOLOR2, GX_KCOLOR3 };
enum { GX_TEV_KCSEL_1 = 0, GX_TEV_KCSEL_1_4 = 6, GX_TEV_KCSEL_K0 = 12, GX_TEV_KASEL_1 = 0, GX_TEV_KASEL_1_8 = 7, GX_TEV_KASEL_K0_A = 0x1C };
enum { GX_TEV_SWAP0, GX_TEV_SWAP1, GX_TEV_SWAP2, GX_TEV_SWAP3 };
enum { GX_CH_RED, GX_CH_GREEN, GX_CH_BLUE, GX_CH_ALPHA };
enum { GX_MODULATE, GX_DECAL, GX_BLEND, GX_REPLACE, GX_PASSCLR };
enum { GX_AOP_AND, GX_AOP_OR, GX_AOP_XOR, GX_AOP_XNOR };
enum { GX_NEVER, GX_LESS, GX_EQUAL, GX_LEQUAL, GX_GREATER, GX_NEQUAL, GX_GEQUAL, GX_ALWAYS };
enum { GX_FOG_NONE = 0, GX_FOG_PERSP_LIN = 2, GX_FOG_PERSP_EXP = 4, GX_FOG_ORTHO_LIN = 10 };
enum { GX_BM_NONE, GX_BM_BLEND, GX_BM_LOGIC, GX_BM_SUBTRACT };
enum { GX_BL_ZERO, GX_BL_ONE, GX_BL_SRCCLR, GX_BL_INVSRCCLR, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_BL_DSTALPHA, GX_BL_INVDSTALPHA };
enum { GX_LO_CLEAR, GX_LO_COPY = 3, GX_LO_NOOP = 5 };
enum { GX_PF_RGB8_Z24, GX_PF_RGBA6_Z24, GX_PF_RGB565_Z16, GX_PF_Z24, GX_PF_Y8 };
enum { GX_ZC_LINEAR };
enum { GX_ZT_DISABLE, GX_ZT_ADD, GX_ZT_REPLACE };
enum { GX_PERSPECTIVE, GX_ORTHOGRAPHIC };
enum { GX_TO_ZERO };
enum { GX_COPY_PROGRESSIVE };
enum { GX_CLAMP_TOP = 1, GX_CLAMP_BOTTOM = 2 };
enum { GX_GM_1_0 };
enum { GX_READ_00, GX_READ_FF, GX_READ_NONE };
enum { GX_MT_NULL, GX_MT_XF_FLUSH, GX_MT_DL_SAVE_CONTEXT, GX_MT_ABORT_WAIT_COPYOUT };
#endif

static_assert(sizeof(GXAttr) == 4, "the game's enums are 4 bytes");
static_assert(sizeof(GXTexObj) == 32 && sizeof(GXTlutObj) == 12 && sizeof(GXLightObj) == 64 && sizeof(GXColor) == 4,
              "GX objects live inside the game's own structs");
static_assert(sizeof(GXRenderModeObj) == 60 && sizeof(GXFifoObj) == 128, "GX structs");
#endif

// tev.h - GX TEV state -> NV2A register combiner passes.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The caller fills a State, looks its hash up in a cache, and calls compile() when it is new. No heap, no
// globals, no platform headers. How the compiler works and what it cannot do: docs/renderer.md.
#ifndef GXB_GX_TEV_H
#define GXB_GX_TEV_H
#include <stddef.h>
#include <stdint.h>

namespace gxb {
namespace tev {

enum { kMaxStages = 16, kMaxPasses = 4, kMaxCombiners = 8, kMaxUnits = 4 };

// ---- input ----
// Numbers are GX's own (GXTevColorArg, GXTevOp, GXTevKColorSel, GXCompare, ...). Everything is bytes, so the
// struct can be written to a file and read back on any machine.

enum { kNoTex = 0xFF };
enum { kSwapId = 0xE4 };          // r g b a = 0 1 2 3, two bits each from bit 0
enum { kStageIndirect = 1 };      // the stage's texture coordinate goes through an indirect stage

struct Stage {                    // 16 bytes
    uint8_t c_ab, c_cd;           // color inputs: a | b << 4, c | d << 4
    uint8_t a_ab, a_cd;           // alpha inputs, the same
    uint8_t op;                   // color op | alpha op << 4: 0 add, 1 sub, 8..15 compares
    uint8_t c_out, a_out;         // bias | scale << 2 | clamp << 4 | output register << 5
    uint8_t kcsel, kasel;         // GXTevKColorSel, GXTevKAlphaSel
    uint8_t tex;                  // texture map | coordinate << 4, kNoTex: none
    uint8_t ras;                  // GX_COLOR0A0 4, GX_COLOR1A1 5, GX_COLOR_ZERO 6, 7 and 8 bump alpha, 0xFF null
    uint8_t tex_swz, ras_swz;     // the swap tables themselves, not their numbers
    uint8_t flags;
    uint8_t ind;                  // kStageIndirect: the offsets' texture map | coordinate << 4
    uint8_t bend;                 // kStageIndirect: GXIndTexMtxID 1..3 | kBend* bits; 0: nothing here can do it
};
enum {
    kBendMatrix = 3,
    kBendDot = 4,                 // three separate offsets: two dot products. Without it texels give two, b and g
    kBendOffS = 8, kBendOffT = 16, kBendOffU = 32,   // GX doesn't subtract 128 from this one
    kBendReplace = 64             // GX_ITW_0 for both: the stage's own coordinate counts as 0
};

enum {
    kFog = 1,                     // fog is on: the final combiner is kept free for fog_words()
    kZTest = 2,
    kZWrite = 4,
    kColorWrite = 8,
    kAlphaWrite = 16              // something reads the frame buffer's alpha later
};
enum { kBlendNone = 0, kBlendBlend = 1, kBlendLogic = 2, kBlendSubtract = 3 };

// What the TEV registers hold before the first stage. A combiner constant has no sign, so the program depends on it where a register is
// read as input d. As a, b or c GX takes a register's low 8 bits, and so does load_const(): canonicalize() makes those kRegUnsigned.
enum {
    kRegUnsigned = 0,             // every component in 0..255, or only the low 8 bits count
    kRegNegative = 1,             // every component in -255..0
    kRegMixed = 2                 // anything else; past -255..255 it saturates
};

struct State {                    // 16 bytes and 16 per stage
    uint8_t nstages;
    uint8_t flags;
    uint8_t acomp, alogic;        // GXSetAlphaCompare: comp0 | comp1 << 4; the operator
    uint8_t aref0, aref1;
    uint8_t blend, blend_fac;     // GXBlendMode; source | destination << 4
    uint8_t zfunc;
    uint8_t logic;                // GXLogicOp, passed through
    uint8_t reg[4];               // PREV, REG0..2: class of rgb | class of alpha << 2
    uint8_t pad[2];
    Stage st[kMaxStages];
};

inline size_t state_size(const State& s) {
    return offsetof(State, st) + (s.nstages > kMaxStages ? kMaxStages : s.nstages) * sizeof(Stage);
}
void canonicalize(State* s);      // clears what the state does not use, so equal materials share a cache slot
uint32_t hash(const State& s);    // over state_size() bytes
bool equal(const State& a, const State& b);

// ---- output ----

// Where a combiner constant comes from; load_const() turns it into bytes for each draw.
enum {
    kRefNone = 0,
    kRefRegRgb = 1,               // register | class << 2
    kRefKonstRgb = 2,             // kcsel
    kRefMask = 3,                 // 255 in each channel whose bit is set
    kRefRegOne = 4,               // register | class << 2 | channel << 4   (from here on: one number)
    kRefKonstOne = 5,             // kasel, or a kcsel that broadcasts one number
    kRefLiteral = 6               // this number itself
};
inline bool ref_is_alpha(uint16_t ref) { return (ref >> 8) >= kRefRegOne; }
// Writes out[0..2] for a color reference and out[3] for a single number.
void load_const(uint16_t ref, const int16_t reg[4][4], const uint8_t konst[4][4], uint8_t out[4]);

enum { kFogNormal, kFogBlack, kFogScaled, kFogWhite };

// What a texture unit does, as SET_SHADER_STAGE_PROGRAM numbers it.
enum { kUnitOff = 0, kUnitPlain = 1, kUnitBent = 6, kUnitDotEnd = 9, kUnitDot = 0x11 };

struct Pass {
    uint32_t color_icw[kMaxCombiners], color_ocw[kMaxCombiners];
    uint32_t alpha_icw[kMaxCombiners], alpha_ocw[kMaxCombiners];
    uint32_t control;                     // SET_COMBINER_CONTROL
    uint32_t cw0, cw1;                    // SET_COMBINER_SPECULAR_FOG_CW0, CW1
    uint16_t cref[kMaxCombiners][4];      // C0.rgb C0.a C1.rgb C1.a
    uint16_t fref[4];                     // the final combiner's own
    uint8_t unit[kMaxUnits];              // texture map | coordinate << 4 for each unit, kNoTex: off
    uint8_t mode[kMaxUnits];              // kUnit*. kUnitDot has no texture of its own
    uint8_t from[kMaxUnits];              // the unit whose texels move this one; otherwise 0
    uint8_t bend[kMaxUnits];              // Stage.bend of a bent unit. A unit of offsets has kBendDot or nothing
    uint8_t ncombiners;
    uint8_t ras_used;                     // bit 0, 1: color channel 0, 1 is read
    uint8_t fog;                          // kFog*, for fog_words()
    uint8_t afunc, aref;                  // GXCompare; 7 (always): alpha test off
    uint8_t blend, blend_fac;             // as in State
    uint8_t zfunc;
    uint8_t flags;                        // kZTest, kZWrite, kColorWrite, kAlphaWrite
    uint8_t pad[3];
};

enum { kExact = 0, kApprox = 1, kFallback = 2 };

enum {                            // reasons a result is not exact
    kWhyPrecision = 1,            // rounding can add up to more than 2/255
    kWhyRange = 2,                // an unclamped value can leave -1..1, all a combiner register holds
    kWhyWrap = 4,                 // GX would wrap a signed value to 8 bits, the combiners clamp it
    kWhyCompare = 8,              // a compare on a computed value: one step of rounding can flip it
    kWhyAlphaTest = 16,           // two alpha compares that no single test equals
    kWhySplitClamp = 32,          // a sum that clamps in GX is split over two passes
    kWhyFogSplit = 64,            // fog over a multiplying pass
    kWhyIndirect = 128            // bump alpha, or an indirect stage of a kind that nothing can do here: left out
};
enum {                            // why there is a fallback
    kOk = 0,
    kErrStages = 1,               // more than 8 combiner stages (or their constants) in one pass
    kErrTextures = 2,             // more than 4 textures in one pass
    kErrRegisters = 3,
    kErrTooComplex = 4,           // the compiler's own node limit
    kErrBadState = 5
};
enum {                            // why it could not be split
    kSplitOk = 0,
    kSplitBlend = 1,              // the blend mode leaves no way to add passes
    kSplitNonlinear = 2,          // no stage to cut at: the running color goes through more than add and multiply
    kSplitPasses = 3              // it would take more than kMaxPasses
};

struct Program {
    uint8_t npasses;
    uint8_t status;               // kExact..kFallback
    uint8_t error, split_error;   // set with kFallback
    uint8_t why;                  // kWhy* bits
    uint8_t max_error;            // worst case against GX, in 1/255 steps (255: unbounded)
    uint8_t overlap;              // passes read the frame buffer: wrong where the draw overlaps itself
    uint8_t pad;
    Pass pass[kMaxPasses];
};

void compile(const State& s, Program* out);

// The final combiner of a pass with fog on. FOG.a is 1 for no fog and FOG.rgb the fog color.
void fog_words(const Pass& p, uint32_t* cw0, uint32_t* cw1);

// GXSetAlphaCompare's two tests as one GXCompare and reference. False: no single test equals them.
bool alpha_test(uint8_t acomp, uint8_t alogic, uint8_t ref0, uint8_t ref1, uint8_t* func, uint8_t* ref);

}  // namespace tev
}  // namespace gxb
#endif

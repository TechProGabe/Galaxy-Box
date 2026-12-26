// SPDX-License-Identifier: GPL-3.0-or-later
//
// Bloom, screen blur and depth of field for the NV2A. See gxb/post.h; docs/renderer.md has the costs.
//
// What each looks like is the game's: its sizes, rings, thresholds and strengths. What differs is where the work happens. The
// game draws its small pictures into corners of the frame buffer, copies them out and puts the corner back. Here they are drawn
// straight into the pool of screen copies, four samples of a texture at a time instead of one.
//
// Depth is never read. The chip keeps it compressed, and nobody has shown that its texture units can undo that. Instead the
// depth test sorts the pixels: a quad at a depth passes where the picture is further away, and marks that in the frame buffer's
// alpha, which nothing else uses at this point. The game only ever tells a few depths apart, so a few quads do.
#include "gxb/post.h"

#include <math.h>
#include <string.h>

#include "gxb/frame.h"
#include "gxb/gpu.h"
#include "sdk/gx/gx_calls.h"

namespace {

enum { kWide = 640, kHigh = 456 };        // the game's picture. Where it lies in the target is the layer's to know

// Names for our own small pictures: the pool goes by address, and wants to look at the first word
alignas(8) uint32_t names[6][2];
void* const kHalf = names[0];
void* const kSmall = names[1];
void* const kMask = names[2];
void* const kBright = names[3];
void* const kRing = names[4];
void* const kFar = names[5];

struct Tap {
    const void* image;
    float s, t;               // of the whole
    uint8_t weight;
};
enum Mix { kReplace, kAdd, kByAlpha };

// Everything of GX's state that the quads here depend on. w x h: the target in GX's pixels.
void setup(int w, int h) {
    const f32 ortho[4][4] = {{2.0f / static_cast<float>(w), 0, 0, -1}, {0, -2.0f / static_cast<float>(h), 0, 1}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    static const f32 same[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    GXSetProjection(ortho, GX_ORTHOGRAPHIC);
    GXSetViewport(0, 0, static_cast<f32>(w), static_cast<f32>(h), 0, 1);
    GXSetScissor(0, 0, static_cast<u32>(w), static_cast<u32>(h));
    GXLoadPosMtxImm(same, GX_PNMTX0);
    GXSetCurrentMtx(GX_PNMTX0);
    GXSetCullMode(GX_CULL_NONE);
    GXSetClipMode(GX_CLIP_ENABLE);
    GXSetNumChans(0);
    GXSetNumIndStages(0);
    GXSetTevSwapModeTable(GX_TEV_SWAP0, GX_CH_RED, GX_CH_GREEN, GX_CH_BLUE, GX_CH_ALPHA);
    for (int i = 0; i < 4; i++) {
        GXSetTevDirect(static_cast<GXTevStageID>(GX_TEVSTAGE0 + i));
        GXSetTevSwapMode(static_cast<GXTevStageID>(GX_TEVSTAGE0 + i), GX_TEV_SWAP0, GX_TEV_SWAP0);
    }
    GXSetFog(GX_FOG_NONE, 0, 1, 1, 100, GXColor{0, 0, 0, 0});
    GXSetZTexture(GX_ZT_DISABLE, GX_TF_Z24X8, 0);
    GXSetZCompLoc(GX_TRUE);
    GXSetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    GXSetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0);
    GXSetDstAlpha(GX_FALSE, 0);
    GXSetColorUpdate(GX_TRUE);
    GXSetAlphaUpdate(GX_FALSE);
    GXSetDither(GX_FALSE);
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
    GXSetVtxDesc(GX_VA_TEX0, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
}

// The whole target, at a depth of 0 (near) to 1
void quad(int w, int h, float depth = 0) {
    GXBegin(GX_TRIANGLESTRIP, GX_VTXFMT0, 4);
    for (int i = 0; i < 4; i++) {
        GXPosition3f32(i & 1 ? static_cast<f32>(w) : 0, i & 2 ? static_cast<f32>(h) : 0, depth - 1);
        GXTexCoord2f32(i & 1 ? 1.0f : 0.0f, i & 2 ? 1.0f : 0.0f);
    }
}

void mix(Mix m) {
    if (m == kReplace) GXSetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_COPY);
    else if (m == kAdd) GXSetBlendMode(GX_BM_BLEND, GX_BL_ONE, GX_BL_ONE, GX_LO_COPY);
    else GXSetBlendMode(GX_BM_BLEND, GX_BL_DSTALPHA, GX_BL_INVDSTALPHA, GX_LO_COPY);
}

// unit: 0 to 3, a stage, a coordinate and a texture of its own
void load(int unit, const Tap& tap) {
    GXTexObj o;
    GXInitTexObj(&o, const_cast<void*>(tap.image), 256, 256, GX_TF_RGB565, GX_CLAMP, GX_CLAMP, GX_FALSE);   // the pool knows better
    GXInitTexObjLOD(&o, GX_LINEAR, GX_LINEAR, 0, 0, 0, GX_FALSE, GX_FALSE, GX_ANISO_1);
    GXLoadTexObj(&o, static_cast<GXTexMapID>(GX_TEXMAP0 + unit));
    const f32 m[2][4] = {{1, 0, 0, tap.s}, {0, 1, 0, tap.t}};
    GXLoadTexMtxImm(m, static_cast<u32>(GX_TEXMTX0 + unit * 3), GX_MTX2x4);
    GXSetTexCoordGen2(static_cast<GXTexCoordID>(GX_TEXCOORD0 + unit), GX_TG_MTX2x4, GX_TG_TEX0, static_cast<u32>(GX_TEXMTX0 + unit * 3), GX_FALSE, GX_PTIDENTITY);
    GXSetTevOrder(static_cast<GXTevStageID>(GX_TEVSTAGE0 + unit), static_cast<GXTexCoordID>(GX_TEXCOORD0 + unit), static_cast<GXTexMapID>(GX_TEXMAP0 + unit), GX_COLOR_NULL);
}
void stage(int n, GXTevColorArg a, GXTevColorArg b, GXTevColorArg c, GXTevColorArg d, GXTevOp op = GX_TEV_ADD) {
    const GXTevStageID s = static_cast<GXTevStageID>(GX_TEVSTAGE0 + n);
    GXSetTevColorIn(s, a, b, c, d);
    GXSetTevColorOp(s, op, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
    GXSetTevAlphaIn(s, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO);
    GXSetTevAlphaOp(s, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
}
void gray(int k, uint8_t v) {
    GXSetTevKColor(static_cast<GXTevKColorID>(GX_KCOLOR0 + k), GXColor{v, v, v, v});
    GXSetTevKColorSel(static_cast<GXTevStageID>(GX_TEVSTAGE0 + k), static_cast<GXTevKColorSel>(GX_TEV_KCSEL_K0 + k));
}

// The sum of the samples, four in a pass. The first pass is mixed as `first` says, the others are added.
void sum(const Tap* taps, int n, int w, int h, Mix first) {
    mix(first);
    for (int at = 0; at < n; at += 4) {
        const int k = n - at < 4 ? n - at : 4;
        for (int i = 0; i < k; i++) {
            load(i, taps[at + i]);
            gray(i, taps[at + i].weight);
            stage(i, GX_CC_ZERO, GX_CC_TEXC, GX_CC_KONST, i ? GX_CC_CPREV : GX_CC_ZERO);
        }
        GXSetNumTexGens(static_cast<u8>(k));
        GXSetNumTevStages(static_cast<u8>(k));
        quad(w, h);
        if (!at) mix(kAdd);
    }
}

// Drawing goes to a small picture from here on. False: there is no room for it, and the effect ends.
bool into(void* name, int w, int h) {
    if (!gxb_draw_into(name, static_cast<unsigned>(w), static_cast<unsigned>(h), GX_TF_RGB565)) return false;
    setup(w, h);
    return true;
}
bool shrink(const void* from, void* to, int w, int h) {
    if (!into(to, w, h)) return false;
    const Tap whole = {from, 0, 0, 255};
    sum(&whole, 1, w, h, kReplace);
    return true;
}
void half_screen(void* name, GXTexFmt format) {
    GXSetTexCopySrc(0, 0, kWide, kHigh);
    GXSetTexCopyDst(kWide / 2, kHigh / 2, format, GX_TRUE);
    GXCopyTex(name, GX_FALSE);
    GXPixModeSync();
}
template <class... Names> void done(Names... name) { (gxb_copy_done(name), ...); }

// kBright: a quarter of the screen each way, black where it isn't brighter than the threshold
bool bright_parts(int filter, uint8_t threshold) {
    static const GXTexFmt formats[4] = {GX_TF_I8, GX_CTF_R8, GX_CTF_G8, GX_CTF_B8};
    const int w = kWide / 4, h = kHigh / 4;
    half_screen(kHalf, GX_TF_RGB565);
    if (!shrink(kHalf, kSmall, w, h)) return false;
    gxb_draw_back();
    gxb_copy_again(kSmall, kMask, w, h, formats[filter & 3]);
    if (!into(kBright, w, h)) return false;
    load(0, {kMask, 0, 0, 0});
    load(1, {kSmall, 0, 0, 0});
    gray(0, threshold);
    stage(0, GX_CC_TEXC, GX_CC_KONST, GX_CC_ONE, GX_CC_ZERO, GX_TEV_COMP_R8_GT);
    stage(1, GX_CC_ZERO, GX_CC_TEXC, GX_CC_CPREV, GX_CC_ZERO);
    GXSetNumTexGens(2);
    GXSetNumTevStages(2);
    mix(kReplace);
    quad(w, h);
    done(kHalf, kSmall, kMask);
    return true;
}

void ring(Tap* taps, const void* image, int n, float s, float t, float turn, uint8_t weight) {
    for (int i = 0; i < n; i++) {
        const float a = turn + static_cast<float>(i) * 6.2831853f / static_cast<float>(n);
        taps[i] = {image, s * cosf(a), t * sinf(a), weight};
    }
}

// How much blur each of the 256 depths gets, in a few levels, because each but the first costs a quad over the whole picture. As
// fine as `kLevels` allow; what is sharp stays sharp, and full stays full. The game's own distances, 242 and 248, make six values
// of which two pairs are 21 of 255 apart, and those become one.
enum { kLevels = 5 };
struct Level { uint8_t from, value; };
int sort_into_levels(const uint8_t* values, Level* levels) {
    for (int width = 0;; width++) {
        int n = 0, low = 0, high = -1;
        for (int depth = 0; depth < 256; depth++) {
            const int v = values[depth], l = v < low ? v : low, h = v > high ? v : high;
            if (high >= 0 && h - l <= width) {
                low = l, high = h;
            } else {
                if (n == kLevels) { n++; break; }
                levels[n++].from = static_cast<uint8_t>(depth);
                low = high = v;
            }
            const int full = values[0] > values[255] ? values[0] : values[255];
            levels[n - 1].value = static_cast<uint8_t>(!low ? 0 : high == full ? full : (low + high) / 2);
        }
        if (n <= kLevels) return n;
    }
}

// Alpha becomes `value` where the picture is as far as `step`, in 256ths of the depth buffer's range, or further
void mark_far(int step, uint8_t value) {
    GXSetZMode(GX_TRUE, GX_LEQUAL, GX_FALSE);
    GXSetColorUpdate(GX_FALSE);
    GXSetAlphaUpdate(GX_TRUE);
    GXSetTevKColor(GX_KCOLOR0, GXColor{value, value, value, value});
    GXSetTevKAlphaSel(GX_TEVSTAGE0, GX_TEV_KASEL_K0_A);
    stage(0, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO);
    GXSetTevAlphaIn(GX_TEVSTAGE0, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_KONST);
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR_NULL);
    GXSetNumTexGens(0);
    GXSetNumTevStages(1);
    mix(kReplace);
    quad(kWide, kHigh, static_cast<float>(step) / 256);
}

}  // namespace

int gxb_bloom;

void gxb_fx_bloom(const GxbBloom* b) {
    const int w = kWide / 4, h = kHigh / 4;
    const float s = 1 / b->aspect;
    Tap taps[36];
    if (!bright_parts(0, b->threshold)) return gxb_draw_back();
    // Two rings of six. The game's offsets point the other way, which for these numbers of samples is the same ring for the
    // large ones and matters by half a turn for the second small one.
    ring(taps, kBright, 6, -0.01f * s, -0.01f, 0, b->ring[0]);
    ring(taps + 6, kBright, 6, -0.02f * s, -0.02f, 0.52f, b->ring[0]);
    if (!into(kRing, w, h)) return gxb_draw_back();
    sum(taps, 12, w, h, kReplace);
    if (!shrink(kRing, kSmall, w / 2, h / 2)) return gxb_draw_back();
    static const float large[3] = {0.04f, 0.07f, 0.09f};
    for (int i = 0; i < 3; i++) ring(taps + i * 12, kSmall, 12, large[i] * s, large[i], 0, b->ring[1]);
    if (!into(kFar, w / 2, h / 2)) return gxb_draw_back();
    sum(taps, 36, w / 2, h / 2, kReplace);
    gxb_draw_back();
    setup(kWide, kHigh);
    const Tap all[3] = {{b->saved, 0, 0, 255}, {kRing, 0, 0, b->strength}, {kFar, 0, 0, b->strength}};
    sum(all, 3, kWide, kHigh, kReplace);
    done(kBright, kRing, kSmall, kFar);
}

void gxb_fx_bloom_simple(int filter, unsigned char threshold, unsigned char strength, int wide) {
    const int w = kWide / 8, h = kHigh / 8;
    Tap taps[8];
    if (!bright_parts(filter, threshold) || !shrink(kBright, kSmall, w, h) || !into(kRing, w, h)) return gxb_draw_back();
    ring(taps, kSmall, 8, 0.009f, wide ? 0.009f * 1.333f : 0.009f, 0, 255 / 8);
    sum(taps, 8, w, h, kReplace);
    gxb_draw_back();
    setup(kWide, kHigh);
    const Tap glow = {kRing, 0, 0, strength};
    sum(&glow, 1, kWide, kHigh, kAdd);
    done(kBright, kSmall, kRing);
}

void gxb_fx_depth_of_field(int sharp, int soft, float strength, int wide) {
    const int w = kWide / 4, h = kHigh / 4;
    Tap taps[4];
    half_screen(kHalf, GX_TF_RGB565);
    if (!shrink(kHalf, kSmall, w, h) || !into(kRing, w, h)) return gxb_draw_back();
    const float radius = strength * 0.005f;
    ring(taps, kSmall, 4, radius, wide ? radius * 1.333f : radius, 0, 255 / 4);
    sum(taps, 4, w, h, kReplace);
    gxb_draw_back();

    // The game draws a line of 128 texels from sharp / 2 to soft / 2 and looks up depth's top 8 bits in it through an indirect
    // texture, whose bias of -128 leaves texel edge depth - 128. The two texels at that edge are mixed.
    const auto line = [&](float x) {
        const float a = static_cast<float>(sharp) * 0.5f, b = static_cast<float>(soft) * 0.5f;
        const float v = sharp == soft ? (x < a ? 0.0f : 1.0f) : (x - a) / (b - a);
        return v < 0 ? 0 : v > 1 ? 1 : v;
    };
    const auto blurred = [&](int depth) {
        const float x = static_cast<float>(depth < 128 ? 0 : depth - 128);
        const float left = x < 1 ? 0.5f : x - 0.5f;
        return static_cast<int>((line(left) + line(x + 0.5f)) * 0.5f * strength * 255 + 0.5f);
    };
    uint8_t values[256];
    for (int depth = 0; depth < 256; depth++) values[depth] = static_cast<uint8_t>(blurred(depth));
    Level levels[kLevels];
    const int n = sort_into_levels(values, levels);
    gxb_clear_alpha(levels[0].value);
    setup(kWide, kHigh);
    for (int i = 1; i < n; i++) mark_far(levels[i].from, levels[i].value);
    GXSetColorUpdate(GX_TRUE);
    GXSetAlphaUpdate(GX_FALSE);
    GXSetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    const Tap all = {kRing, 0, 0, 255};
    sum(&all, 1, kWide, kHigh, kByAlpha);
    done(kHalf, kSmall, kRing);
}

void gxb_fx_far_mask(void* image, int above) {
    gxb_clear_alpha(0);
    setup(kWide, kHigh);
    mark_far(above + 1, 255);
    half_screen(image, GX_CTF_A8);
}

int gxb_fx_trail(int alpha) {
    const int steps = gxb_frame_last_steps();
    float left = static_cast<float>(alpha) / 255;
    for (int i = 1; i < steps && i < 8; i++) left *= static_cast<float>(alpha) / 255;
    return static_cast<int>(left * 255 + 0.5f);
}

// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reads single pixels of the picture by visibility counts. See gxb/query.h; docs/renderer.md has the costs.
//
// The chip only says how many pixels passed, so the points are drawn such that a number says it all:
//   Which points are seen: the first is drawn once, the second twice, the third 4 times and so on, in groups with a count each.
//     The bits of the count are the points.
//   How deep a pixel is: planes one behind the other, all at that pixel. As many pass as are in front of what is there.
#include "gxb/query.h"

#include <math.h>

#include "sdk/gx/backend.h"
#include "sdk/gx/gx_calls.h"

using namespace gxb;

namespace {

enum {
    kGroup = 6,                  // points with one count: 63 are drawn for 6. More would draw more, fewer count more often
    kPlanes = 128,               // of each look
    kSteps = 4                   // game steps in a picture, at most (D-27)
};
constexpr float kReach = 1.15f;  // the closer look goes from the last distance divided by this to the last times this
constexpr float kDepthMost = 16777215;

void setup() {
    static const f32 same[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    GXLoadPosMtxImm(same, GX_PNMTX0);
    GXSetCurrentMtx(GX_PNMTX0);
    GXSetCullMode(GX_CULL_NONE);
    GXSetClipMode(GX_CLIP_ENABLE);
    GXSetCoPlanar(GX_FALSE);
    GXSetNumChans(0);
    GXSetNumTexGens(0);
    GXSetNumIndStages(0);
    GXSetNumTevStages(1);
    GXSetTevDirect(GX_TEVSTAGE0);
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR_NULL);
    GXSetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
    GXSetFog(GX_FOG_NONE, 0, 1, 1, 100, GXColor{0, 0, 0, 0});
    GXSetZTexture(GX_ZT_DISABLE, GX_TF_Z24X8, 0);
    GXSetZCompLoc(GX_TRUE);
    GXSetZMode(GX_TRUE, GX_LEQUAL, GX_FALSE);
    GXSetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0);
    GXSetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_COPY);
    GXSetDstAlpha(GX_FALSE, 0);
    GXSetColorUpdate(GX_FALSE);
    GXSetAlphaUpdate(GX_FALSE);
    GXSetPointSize(6, GX_TO_ZERO);        // one pixel
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
}

int answer_of(gx::Counted c) { return c == gx::COUNT_THERE ? 1 : c == gx::COUNT_LATER ? 0 : -1; }

// kPlanes points on the line (x, y, -1) * distance, from `first` on, each `ratio` times as far as the one before. The number of
// planes that are in front of the picture there is what is counted.
void planes(float x, float y, float first, float ratio) {
    GXBegin(GX_POINTS, GX_VTXFMT0, kPlanes);
    for (int i = 0; i < kPlanes; i++, first *= ratio) GXPosition3f32(x * first, y * first, -first);
}
float ratio_of(float from, float to) { return powf(to / from, 1.0f / static_cast<float>(kPlanes)); }

// How far the picture is where `seen` planes passed. The first is half a step behind `from`.
float distance_of(float from, float ratio, unsigned seen) { return from * powf(ratio, static_cast<float>(seen)); }

}  // namespace

extern "C" {

unsigned gxb_points_ask(const float (*points)[3], unsigned n) {
    if (!n || n > GXB_QUERY_POINTS) return 0;
    setup();
    unsigned first = 0;
    for (unsigned at = 0; at < n; at += kGroup) {
        const unsigned here = n - at < kGroup ? n - at : static_cast<unsigned>(kGroup);
        if (!gx::gx_count_begin()) break;
        GXBegin(GX_POINTS, GX_VTXFMT0, static_cast<u16>((1u << here) - 1));
        for (unsigned i = 0; i < here; i++)
            for (unsigned k = 0; k < 1u << i; k++) GXPosition3f32(points[at + i][0], points[at + i][1], points[at + i][2]);
        const unsigned number = gx::gx_count_end();
        if (!at) first = number;
    }
    GXSetColorUpdate(GX_TRUE);
    return first;
}

int gxb_points_answer(unsigned question, unsigned n, unsigned* seen) {
    unsigned all = 0;
    for (unsigned at = 0, i = 0; at < n; at += kGroup, i++) {
        uint32_t pixels = 0;
        const int there = answer_of(question ? gx::gx_counted(question + i, &pixels) : gx::COUNT_LOST);
        if (there != 1) return there;
        all |= pixels << at;
    }
    *seen = all;
    return 1;
}

void gxb_depth_ask(GxbDepth* d, float x, float y, const float* p, const float* v) {
    if (p[0] != 0 || !(v[2] > 0) || !(v[3] > 0)) return;
    // z' = (p5 * z + p6) / -z is -1 at the closest plane and 0 at the farthest
    const float closest = p[6] / (p[5] - 1), farthest = p[6] / p[5];
    if (!(closest > 0) || !(farthest > closest)) return;
    // The middle of the pixel, as a direction in the camera's space
    const float at_x = ((floorf(x) + 0.5f - v[0]) / v[2] * 2 - 1 + p[2]) / p[1];
    const float at_y = (1 - (floorf(y) + 0.5f - v[1]) / v[3] * 2 + p[4]) / p[3];
    setup();
    auto& a = d->asked[d->next];
    a.question = 0;
    if (gx::gx_count_begin()) {
        const float step = ratio_of(closest, farthest);
        planes(at_x, at_y, closest * sqrtf(step), step);
        a.question = gx::gx_count_end();
        a.closest = closest, a.farthest = farthest;
        a.scale = p[6] * (v[5] - v[4]) * kDepthMost, a.offset = (v[5] - p[5] * (v[5] - v[4])) * kDepthMost;
        a.fine = d->distance / kReach;
        if (!(a.fine > closest) || !(d->distance * kReach < farthest)) a.fine = 0;
        if (a.fine != 0) {
            const float fine = ratio_of(1, kReach * kReach);
            gx::gx_count_begin();
            planes(at_x, at_y, a.fine * sqrtf(fine), fine);
            gx::gx_count_end();
        }
        d->next ^= 1;
    }
    GXSetColorUpdate(GX_TRUE);
}

int gxb_depth_answer(GxbDepth* d, unsigned* depth) {
    if (d->age < 255) d->age++;
    for (int i = 0; i < 2; i++) {
        auto& a = d->asked[d->next ^ i];           // the older one first
        uint32_t seen = 0, closer = 0;
        if (!a.question) continue;
        const gx::Counted there = gx::gx_counted(a.question, &seen);
        if (there == gx::COUNT_LATER) continue;
        const unsigned question = a.question;
        a.question = 0;
        if (there != gx::COUNT_THERE) continue;
        if (a.fine != 0 && gx::gx_counted(question + 1, &closer) == gx::COUNT_THERE && closer && closer < kPlanes)
            d->distance = distance_of(a.fine, ratio_of(1, kReach * kReach), closer);
        else
            d->distance = distance_of(a.closest, ratio_of(a.closest, a.farthest), seen);
        const float z = seen >= kPlanes ? kDepthMost : a.offset + a.scale / d->distance;
        d->depth = z > 0 ? z < kDepthMost ? static_cast<unsigned>(z) : static_cast<unsigned>(kDepthMost) : 0;
        d->age = 0;
    }
    if (d->distance == 0 || d->age >= kSteps) return 0;
    *depth = d->depth;
    return 1;
}

}  // extern "C"

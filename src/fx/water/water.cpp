// SPDX-License-Identifier: GPL-3.0-or-later
//
// Points in the ring and lists of indices for the game's water. See gxb/water.h.
#include "gxb/water.h"

#include "sdk/gx/hw.h"  // first: its integer types

#include "sdk/gx/gx_calls.h"

namespace {
using namespace gxb::gx;

uint32_t points_at;            // GPU address of the last points

// position, a word more, one pair of texture coordinates
const uint8_t formats[3][16] = {
#define SLOTS(normal, color) \
    {GXB_NV_F32X3, GXB_NV_OFF, normal, color, GXB_NV_OFF, GXB_NV_OFF, GXB_NV_OFF, GXB_NV_OFF, \
     GXB_NV_OFF, GXB_NV_F32X2, GXB_NV_OFF, GXB_NV_OFF, GXB_NV_OFF, GXB_NV_OFF, GXB_NV_OFF, GXB_NV_OFF}
    SLOTS(GXB_NV_OFF, GXB_NV_OFF),
    SLOTS(GXB_NV_OFF, GXB_NV_RGBA8),
    SLOTS(GXB_NV_CMP, GXB_NV_OFF),
#undef SLOTS
};
const uint8_t offsets[16] = {0, 0, 12, 12, 0, 0, 0, 0, 0, 16};
const uint32_t attributes[3] = {GXB_GX_POS | GXB_GX_TEX(0), GXB_GX_POS | GXB_GX_CLR(0) | GXB_GX_TEX(0), GXB_GX_POS | GXB_GX_NRM | GXB_GX_TEX(0)};
static_assert(sizeof(GxbWaterPoint) == 24, "the formats above");

Source points(int more) {
    Source s = {};
    s.format = formats[more], s.offset = offsets, s.stride = sizeof(GxbWaterPoint);
    s.attrs = attributes[more];
    s.gpu = points_at;
    s.slots = 1;
    return s;
}
void add(GxbWaterStrips* s, uint32_t point) {
    // words: begin (2), then a header for every 2,047 pairs
    const uint32_t pair = s->count / 2, at = 2 + pair + pair / GXB_CMD_MAX_WORDS + 1;
    if (at + 4 > s->room) s->room = 0;   // nothing will be drawn, rather than a part
    if (!s->room) return;
    if (s->count & 1) {
        s->words[at] |= point << 16;
    } else {
        if (pair % GXB_CMD_MAX_WORDS == 0) s->words[at - 1] = GXB_CMD_ELEMENT16 | GXB_CMD_MAX_WORDS << 18;
        s->words[at] = point;
    }
    s->count++;
    s->last = point;
}
}  // namespace

extern "C" {

void gxb_water_strips(GxbWaterStrips* s, unsigned* words, unsigned room) {
    s->words = words, s->room = room, s->count = 0, s->last = 0, s->start = 1;
    if (room >= 2) words[0] = GXB_CMD_BEGIN_END, words[1] = GXB_PRIM_TRIANGLE_STRIP;
}
void gxb_water_strip(GxbWaterStrips* s) { s->start = 1; }
void gxb_water_index(GxbWaterStrips* s, unsigned point) {
    if (s->start && s->count) {
        // One long strip: triangles without a surface lead to the next one. An even place keeps its front where it was
        add(s, s->last);
        if (s->count & 1) add(s, point);
        else add(s, point), add(s, point);
    }
    s->start = 0;
    add(s, point);
}
unsigned gxb_water_end(GxbWaterStrips* s) {
    const uint32_t pairs = s->count / 2;
    uint32_t at = 2 + pairs + (pairs + GXB_CMD_MAX_WORDS - 1) / GXB_CMD_MAX_WORDS;
    if (s->count < 3 || at + 4 > s->room) return 0;
    if (const uint32_t rest = pairs % GXB_CMD_MAX_WORDS) s->words[2 + pairs / GXB_CMD_MAX_WORDS * (GXB_CMD_MAX_WORDS + 1)] = GXB_CMD_ELEMENT16 | rest << 18;
    if (s->count & 1) s->words[at++] = GXB_CMD_ELEMENT32, s->words[at++] = s->last;
    s->words[at++] = GXB_CMD_BEGIN_END, s->words[at++] = 0;
    return at;
}
unsigned gxb_water_grid(unsigned* words, unsigned room, unsigned columns, unsigned rows, int swap) {
    GxbWaterStrips s;
    gxb_water_strips(&s, words, room);
    for (uint32_t c = 0; c + 1 < columns; c++) {
        gxb_water_strip(&s);
        for (uint32_t r = 0; r < rows; r++) {
            gxb_water_index(&s, (c + (swap ? 1 : 0)) * rows + r);
            gxb_water_index(&s, (c + (swap ? 0 : 1)) * rows + r);
        }
    }
    return gxb_water_end(&s);
}

GxbWaterPoint* gxb_water_points(unsigned count) {
    RingSpan span;
    sdk_flush();
    if (!count || !draw_ready() || !ring_get(count * sizeof(GxbWaterPoint), sizeof(GxbWaterPoint), &span)) return nullptr;
    points_at = span.gpu;
    return reinterpret_cast<GxbWaterPoint*>(span.cpu);
}
void gxb_water_draw(int more, const unsigned* words, unsigned count) { gxb_water_draw_from(more, 0, words, count); }
void gxb_water_draw_from(int more, unsigned first, const unsigned* words, unsigned count) {
    sdk_flush();
    if (!count || !draw_ready()) return;
    Source s = points(more);
    s.gpu += first * static_cast<uint32_t>(sizeof(GxbWaterPoint));
    s.words = words, s.nwords = count;
    draw(s);
}
void gxb_water_quads(int more, unsigned count) {
    sdk_flush();
    if (!count || !draw_ready()) return;
    Source s = points(more);
    s.prim = GX_QUADS, s.count = count;
    draw(s);
}

void gxb_water_coord(int coord, int mtx, float s_step, float t_step, float u, float v) {
    const f32 m[2][4] = {{s_step, 0, u, 0}, {0, t_step, v, 0}};
    const u32 at = static_cast<u32>(GX_TEXMTX0 + mtx * 3);
    GXLoadTexMtxImm(m, at, GX_MTX2x4);
    GXSetTexCoordGen2(static_cast<GXTexCoordID>(coord), GX_TG_MTX2x4, GX_TG_TEX0, at, GX_FALSE, GX_PTIDENTITY);
}
void gxb_water_unit_normals(int mtx, int lit) {
    const auto twice = [](unsigned address, unsigned at, unsigned rows, unsigned columns) {
        uint32_t v[12];
        for (unsigned i = 0; i < rows * columns; i++) {
            v[i] = hw.xfm[at + i];
            if (i % columns < 3) v[i] = as_word(as_float(v[i]) * 2);
        }
        hw_xf(address, v, rows * columns);
    };
    const unsigned at = static_cast<unsigned>(GX_TEXMTX0 + mtx * 3) * 4;
    twice(at, XF_MTX + at, 2, 4);
    if (lit) twice(0x400, XF_NRM, 3, 3);
}

}  // extern "C"

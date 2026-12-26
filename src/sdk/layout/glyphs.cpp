// gxb/layout2d.h: characters gathered into one GXBegin. The patched CharWriter fills this.
//
// The GX layer joins small draws with equal state by itself, so this saves no draws on the GPU. It saves the CPU's work for
// each GXBegin, which for four vertices is more than the vertices.
#include <revolution/gx.h>

#include "gxb/layout2d.h"

namespace {

struct Glyph {
    f32 left, top, right, bottom, z, s0, t0, s1, t1;
    u32 color[4];  // as in CharWriter::VertexColor: left top, right top, left bottom, right bottom
};
constexpr unsigned kRoom = 32;  // 1664 bytes. Few lines are longer, and joining makes one draw of those too
Glyph waiting[kRoom];
unsigned count;

inline void vertex(f32 x, f32 y, f32 z, u32 color, f32 s, f32 t) {
    GXPosition3f32(x, y, z);
    const u8* const c = reinterpret_cast<const u8*>(&color);
    GXColor4u8(c[0], c[1], c[2], c[3]);
    GXTexCoord2f32(s, t);
}

}  // namespace

extern "C" {

void gxb_glyphs_flush() {
    if (!count) return;
    GXBegin(GX_QUADS, GX_VTXFMT0, static_cast<u16>(count * 4));
    for (const Glyph* g = waiting; g != waiting + count; ++g) {
        vertex(g->left, g->top, g->z, g->color[0], g->s0, g->t0);
        vertex(g->right, g->top, g->z, g->color[1], g->s1, g->t0);
        vertex(g->right, g->bottom, g->z, g->color[3], g->s1, g->t1);
        vertex(g->left, g->bottom, g->z, g->color[2], g->s0, g->t1);
    }
    GXEnd();
    count = 0;
}

void gxb_glyph(f32 left, f32 top, f32 right, f32 bottom, f32 z, f32 s0, f32 t0, f32 s1, f32 t1, const void* colors) {
    if (count == kRoom) gxb_glyphs_flush();
    Glyph& g = waiting[count++];
    g = {left, top, right, bottom, z, s0, t0, s1, t1, {}};
    __builtin_memcpy(g.color, colors, sizeof g.color);
}

}  // extern "C"

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GXBM: a converted J3D model's shapes, as the NV2A reads them.
 * Written by prep (card P05), drawn by the J3D patch (G06), read by the
 * vertex programs (G04). The rules for filling it in are in
 * docs/mesh-format.md; change the two together and raise GXB_MESH_VERSION.
 *
 * Three sections, each used in place where it was loaded:
 *   CPU  these structs, in ordinary memory
 *   GPU  vertices, in contiguous memory
 *   CMD  index data, already encoded as push-buffer words
 * Every offset is in bytes from the start of the section it names. */
#ifndef GXB_MESH_H
#define GXB_MESH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define GXB_MESH_ASSERT(c, m) static_assert(c, m)
#else
#define GXB_MESH_ASSERT(c, m) _Static_assert(c, m)
#endif

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "GXBM is little-endian and is never swapped at load"
#endif

#define GXB_MESH_MAGIC 0x4D425847u /* "GXBM" */
#define GXB_MESH_VERSION 1u

enum {
    GXB_MESH_ALIGN = 32,             /* sections, section sizes, each shape's vertices */
    GXB_MESH_PALETTE_MAX = 16,       /* matrices per batch; GX has 10 */
    GXB_MESH_MAX_VERTICES = 0xFFFF,  /* per shape */
    GXB_MESH_MAX_INDICES = 0x1FFFE,  /* per batch */
    GXB_MESH_SLOTS = 16              /* NV2A vertex attributes */
};

/* GxbMesh.flags */
enum { GXB_MESH_HAS_SRC_POS = 1u << 0 };

/* NV2A attribute slot of each input (v0..v15 in a vertex program). The
 * numbers are Prime-X's, so its program generator moves over unchanged. */
enum {
    GXB_SLOT_POS = 0,
    GXB_SLOT_SHELL = 1,    /* no mesh has it: fur adds a stream of its own (src/fx/misc/fur.cpp) */
    GXB_SLOT_NRM = 2,
    GXB_SLOT_COL0 = 3,
    GXB_SLOT_COL1 = 4,
    GXB_SLOT_BINRM = 5,
    GXB_SLOT_TAN = 6
};
/* TEX0..TEX6 are slots 9..15, TEX7 is slot 8 */
#define GXB_SLOT_TEX(n) ((n) < 7 ? 9 + (n) : 8)

/* GxbMeshLayout.nv_format: the low byte of NV097_SET_VERTEX_DATA_ARRAY_FORMAT,
 * type | components << 4 */
enum {
    GXB_NV_OFF = 0x02,
    GXB_NV_S16X4 = 0x45,   /* position; w is the matrix row */
    GXB_NV_F32X3 = 0x32,   /* position without a matrix row, or a long normal */
    GXB_NV_F32X4 = 0x42,   /* position; w is the matrix row */
    GXB_NV_CMP = 0x16,     /* x 11, y 11, z 10 bits, signed, from bit 0 up */
    GXB_NV_RGBA8 = 0x44,   /* bytes R, G, B, A in memory, as GXColor */
    GXB_NV_S16X2 = 0x25,   /* texture coordinate */
    GXB_NV_F32X2 = 0x22    /* texture coordinate */
};

/* GxbMeshBatch.prim: NV097_SET_BEGIN_END's value */
enum { GXB_PRIM_TRIANGLES = 5, GXB_PRIM_TRIANGLE_STRIP = 6 };

/* GxbMeshShape.mtx_type: J3DShapeInitData's */
enum { GXB_MTX_SINGLE = 0, GXB_MTX_BILLBOARD = 1, GXB_MTX_Y_BILLBOARD = 2, GXB_MTX_MULTI = 3 };

/* Bits of GxbMeshShape.gx_attrs are GXAttr numbers, but for NBT: 21 here, 25 in GX */
#define GXB_GX_PNMTXIDX (1u << 0)
#define GXB_GX_POS (1u << 9)
#define GXB_GX_NRM (1u << 10)
#define GXB_GX_CLR(n) (1u << (11 + (n)))
#define GXB_GX_TEX(n) (1u << (13 + (n)))
#define GXB_GX_NBT (1u << 21)

/* Push-buffer words in the CMD section */
#define GXB_CMD_BEGIN_END 0x000417FCu   /* one word follows: the primitive, 0 to end */
#define GXB_CMD_ELEMENT16 0x40001800u   /* | words << 18; two indices a word, low half first */
#define GXB_CMD_ELEMENT32 0x00041808u   /* one word follows: the odd last index */
#define GXB_CMD_RETURN 0x00020000u
#define GXB_CMD_MAX_WORDS 2047u         /* one header's count field */

/* Start of the CPU section */
typedef struct GxbMesh {
    uint32_t magic;
    uint16_t version;
    uint16_t header_size;    /* sizeof(GxbMesh) */
    uint32_t flags;
    uint32_t cpu_size;       /* section sizes, multiples of 32 */
    uint32_t gpu_size;
    uint32_t cmd_size;
    uint32_t shapes_off;     /* GxbMeshShape[shape_count], indexed by J3D shape number */
    uint32_t layouts_off;    /* GxbMeshLayout[layout_count], no two alike */
    uint32_t batches_off;    /* GxbMeshBatch[batch_count], in shape order */
    uint32_t palette_off;    /* uint16_t[palette_count]: draw-matrix (DRW1) indices */
    uint32_t palette_count;
    uint16_t shape_count;
    uint16_t layout_count;
    uint16_t batch_count;
    uint16_t draw_mtx_count; /* entries in DRW1 after J3D drops the duplicates */
    uint32_t src_pos_off;    /* uint16_t[vertex_count]: source position index, or 0 */
    uint32_t vertex_count;   /* of all shapes */
    uint32_t src_pos_count;  /* the source model's mVtxNum */
    float first_pos[3];      /* source position 0 and normal 0, decoded (MirrorCamera) */
    float first_nrm[3];
    uint32_t rt_gpu_base;    /* 0 in the file. The loader puts the GPU address here */
    uint32_t rt_cmd_base;    /* 0 in the file */
} GxbMesh;

/* How one vertex is laid out. Two shapes with the same layout index need no
 * attribute format change between them. */
typedef struct GxbMeshLayout {
    uint8_t stride;
    uint8_t attr_count;
    uint16_t attr_mask;                /* bit n: slot n is present */
    uint8_t nv_format[GXB_MESH_SLOTS]; /* GXB_NV_OFF when absent */
    uint8_t offset[GXB_MESH_SLOTS];    /* 0 when absent */
    uint8_t pos_frac;                  /* value = raw * 2^-frac; 0 for floats */
    uint8_t tex_frac[8];
    uint8_t reserved[3];
} GxbMeshLayout;

typedef struct GxbMeshShape {
    uint32_t vtx_off;         /* GPU section */
    uint32_t first_vertex;    /* vertices in the shapes before this one */
    uint16_t vertex_count;
    uint16_t layout;
    uint16_t first_batch;
    uint16_t batch_count;     /* 0: nothing to draw */
    uint32_t gx_attrs;        /* what the source shape had */
    uint8_t mtx_type;
    uint8_t reserved;
    uint16_t src_group_count; /* the source's mMtxGroupNum */
    float cull_center[3];     /* sphere in the space of the shape's one matrix */
    float cull_radius;        /* -1: don't cull (more than one matrix) */
} GxbMeshShape;

/* One draw: load a palette, run a command segment. Takes the place of a J3D
 * matrix group (J3DShapeMtx + J3DShapeDraw). */
typedef struct GxbMeshBatch {
    uint32_t cmd_off;         /* CMD section */
    uint32_t index_count;
    uint32_t palette_first;   /* into the palette table */
    uint16_t src_group_first; /* the matrix groups merged into this */
    uint16_t src_group_count;
    uint16_t palette_count;   /* 1..16 */
    uint8_t prim;
    uint8_t reserved;
} GxbMeshBatch;

#define GXB_MESH_AT(t, f, o) GXB_MESH_ASSERT(offsetof(t, f) == (o), #t "." #f)
GXB_MESH_ASSERT(sizeof(float) == 4, "float");
GXB_MESH_ASSERT(sizeof(GxbMesh) == 96, "GxbMesh");
GXB_MESH_AT(GxbMesh, magic, 0);
GXB_MESH_AT(GxbMesh, version, 4);
GXB_MESH_AT(GxbMesh, header_size, 6);
GXB_MESH_AT(GxbMesh, flags, 8);
GXB_MESH_AT(GxbMesh, cpu_size, 12);
GXB_MESH_AT(GxbMesh, gpu_size, 16);
GXB_MESH_AT(GxbMesh, cmd_size, 20);
GXB_MESH_AT(GxbMesh, shapes_off, 24);
GXB_MESH_AT(GxbMesh, layouts_off, 28);
GXB_MESH_AT(GxbMesh, batches_off, 32);
GXB_MESH_AT(GxbMesh, palette_off, 36);
GXB_MESH_AT(GxbMesh, palette_count, 40);
GXB_MESH_AT(GxbMesh, shape_count, 44);
GXB_MESH_AT(GxbMesh, layout_count, 46);
GXB_MESH_AT(GxbMesh, batch_count, 48);
GXB_MESH_AT(GxbMesh, draw_mtx_count, 50);
GXB_MESH_AT(GxbMesh, src_pos_off, 52);
GXB_MESH_AT(GxbMesh, vertex_count, 56);
GXB_MESH_AT(GxbMesh, src_pos_count, 60);
GXB_MESH_AT(GxbMesh, first_pos, 64);
GXB_MESH_AT(GxbMesh, first_nrm, 76);
GXB_MESH_AT(GxbMesh, rt_gpu_base, 88);
GXB_MESH_AT(GxbMesh, rt_cmd_base, 92);
GXB_MESH_ASSERT(sizeof(GxbMeshLayout) == 48, "GxbMeshLayout");
GXB_MESH_AT(GxbMeshLayout, stride, 0);
GXB_MESH_AT(GxbMeshLayout, attr_count, 1);
GXB_MESH_AT(GxbMeshLayout, attr_mask, 2);
GXB_MESH_AT(GxbMeshLayout, nv_format, 4);
GXB_MESH_AT(GxbMeshLayout, offset, 20);
GXB_MESH_AT(GxbMeshLayout, pos_frac, 36);
GXB_MESH_AT(GxbMeshLayout, tex_frac, 37);
GXB_MESH_AT(GxbMeshLayout, reserved, 45);
GXB_MESH_ASSERT(sizeof(GxbMeshShape) == 40, "GxbMeshShape");
GXB_MESH_AT(GxbMeshShape, vtx_off, 0);
GXB_MESH_AT(GxbMeshShape, first_vertex, 4);
GXB_MESH_AT(GxbMeshShape, vertex_count, 8);
GXB_MESH_AT(GxbMeshShape, layout, 10);
GXB_MESH_AT(GxbMeshShape, first_batch, 12);
GXB_MESH_AT(GxbMeshShape, batch_count, 14);
GXB_MESH_AT(GxbMeshShape, gx_attrs, 16);
GXB_MESH_AT(GxbMeshShape, mtx_type, 20);
GXB_MESH_AT(GxbMeshShape, reserved, 21);
GXB_MESH_AT(GxbMeshShape, src_group_count, 22);
GXB_MESH_AT(GxbMeshShape, cull_center, 24);
GXB_MESH_AT(GxbMeshShape, cull_radius, 36);
GXB_MESH_ASSERT(sizeof(GxbMeshBatch) == 20, "GxbMeshBatch");
GXB_MESH_AT(GxbMeshBatch, cmd_off, 0);
GXB_MESH_AT(GxbMeshBatch, index_count, 4);
GXB_MESH_AT(GxbMeshBatch, palette_first, 8);
GXB_MESH_AT(GxbMeshBatch, src_group_first, 12);
GXB_MESH_AT(GxbMeshBatch, src_group_count, 14);
GXB_MESH_AT(GxbMeshBatch, palette_count, 16);
GXB_MESH_AT(GxbMeshBatch, prim, 18);
GXB_MESH_AT(GxbMeshBatch, reserved, 19);

/* ---- access ---- */

static inline const void* gxb_mesh_ptr(const GxbMesh* m, uint32_t off) { return (const uint8_t*)m + off; }
static inline const GxbMeshShape* gxb_mesh_shapes(const GxbMesh* m) {
    return (const GxbMeshShape*)gxb_mesh_ptr(m, m->shapes_off);
}
static inline const GxbMeshLayout* gxb_mesh_layouts(const GxbMesh* m) {
    return (const GxbMeshLayout*)gxb_mesh_ptr(m, m->layouts_off);
}
static inline const GxbMeshBatch* gxb_mesh_batches(const GxbMesh* m) {
    return (const GxbMeshBatch*)gxb_mesh_ptr(m, m->batches_off);
}
static inline const uint16_t* gxb_mesh_palette(const GxbMesh* m) {
    return (const uint16_t*)gxb_mesh_ptr(m, m->palette_off);
}
/* the source position index of each of a shape's vertices, or NULL */
static inline const uint16_t* gxb_mesh_src_pos(const GxbMesh* m, const GxbMeshShape* s) {
    return m->src_pos_off ? (const uint16_t*)gxb_mesh_ptr(m, m->src_pos_off) + s->first_vertex : NULL;
}

/* the whole NV097_SET_VERTEX_DATA_ARRAY_FORMAT word of a slot */
static inline uint32_t gxb_mesh_format_word(const GxbMeshLayout* l, unsigned slot) {
    uint32_t f = l->nv_format[slot];
    return f == GXB_NV_OFF ? f : f | (uint32_t)l->stride << 8;
}

/* words from BEGIN to END, without the RETURN after them: what to copy into the push buffer. The GPU
 * can't call them where they lie (docs/renderer.md) */
static inline uint32_t gxb_mesh_cmd_words(uint32_t index_count) {
    uint32_t pairs = index_count / 2;
    return 4 + pairs + (pairs + GXB_CMD_MAX_WORDS - 1) / GXB_CMD_MAX_WORDS + (index_count & 1) * 2;
}

/* bytes of one attribute, 0 for a format this file doesn't use */
static inline uint32_t gxb_mesh_format_bytes(uint32_t f) {
    switch (f) {
        case GXB_NV_CMP: case GXB_NV_RGBA8: case GXB_NV_S16X2: return 4;
        case GXB_NV_S16X4: case GXB_NV_F32X2: return 8;
        case GXB_NV_F32X3: return 12;
        case GXB_NV_F32X4: return 16;
        default: return 0;
    }
}

/* ---- checks: no heap, no exceptions ---- */

typedef enum GxbMeshError {
    GXB_MESH_OK = 0,
    GXB_MESH_E_ALIGN,    /* a section is not 32-byte aligned */
    GXB_MESH_E_SIZE,     /* section sizes don't match what was loaded */
    GXB_MESH_E_MAGIC,
    GXB_MESH_E_VERSION,
    GXB_MESH_E_TABLE,    /* a table leaves the CPU section or is misaligned */
    GXB_MESH_E_LAYOUT,
    GXB_MESH_E_SHAPE,
    GXB_MESH_E_VERTICES, /* a shape's vertices leave the GPU section */
    GXB_MESH_E_BATCH,
    GXB_MESH_E_PALETTE,
    GXB_MESH_E_COMMAND,  /* a segment leaves the CMD section, or its words are wrong */
    GXB_MESH_E_INDEX,    /* an index past the shape's vertices */
    GXB_MESH_E_MATRIX,   /* a vertex's matrix row is outside its batch's palette */
    GXB_MESH_E_SOURCE    /* a source position index is too large */
} GxbMeshError;

/* does [off, off + n * size) lie in a section? No step can overflow. */
static inline int gxb_mesh_fits(uint32_t off, uint32_t n, uint32_t size, uint32_t align, uint32_t section) {
    return off % align == 0 && off <= section && n <= (section - off) / size;
}

static inline int gxb_mesh_finite(const float* v, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        uint32_t u;
        __builtin_memcpy(&u, &v[i], 4);
        if ((u & 0x7F800000u) == 0x7F800000u) return 0;
    }
    return 1;
}

/* the slots a source shape's attributes land in */
static inline uint32_t gxb_mesh_slots_of(uint32_t gx) {
    uint32_t m = 0;
    if (gx & GXB_GX_POS) m |= 1u << GXB_SLOT_POS;
    if (gx & (GXB_GX_NRM | GXB_GX_NBT)) m |= 1u << GXB_SLOT_NRM;
    if (gx & GXB_GX_NBT) m |= 1u << GXB_SLOT_BINRM | 1u << GXB_SLOT_TAN;
    if (gx & GXB_GX_CLR(0)) m |= 1u << GXB_SLOT_COL0;
    if (gx & GXB_GX_CLR(1)) m |= 1u << GXB_SLOT_COL1;
    for (unsigned n = 0; n < 8; n++)
        if (gx & GXB_GX_TEX(n)) m |= 1u << GXB_SLOT_TEX(n);
    return m;
}

static inline int gxb_mesh_layout_ok(const GxbMeshLayout* l) {
    /* the order attributes have in the vertex */
    static const uint8_t order[14] = { 0, 2, 5, 6, 3, 4, 9, 10, 11, 12, 13, 14, 15, 8 };
    uint32_t at = 0, count = 0, seen = 0;
    for (unsigned i = 0; i < 14; i++) {
        unsigned s = order[i], f = l->nv_format[s];
        int ok;
        seen |= 1u << s;
        if (!(l->attr_mask >> s & 1)) {
            if (f != GXB_NV_OFF || l->offset[s] != 0) return 0;
            continue;
        }
        if (s == GXB_SLOT_POS) ok = f == GXB_NV_S16X4 || f == GXB_NV_F32X3 || f == GXB_NV_F32X4;
        else if (s == GXB_SLOT_COL0 || s == GXB_SLOT_COL1) ok = f == GXB_NV_RGBA8;
        else if (s >= 8) ok = f == GXB_NV_S16X2 || f == GXB_NV_F32X2;
        else ok = f == GXB_NV_CMP || f == GXB_NV_F32X3;
        if (!ok || l->offset[s] != at) return 0;
        at += gxb_mesh_format_bytes(f);
        count++;
    }
    for (unsigned s = 0; s < GXB_MESH_SLOTS; s++)
        if (!(seen >> s & 1) && (l->attr_mask >> s & 1 || l->nv_format[s] != GXB_NV_OFF || l->offset[s])) return 0;
    if (!(l->attr_mask & 1) || l->stride != at || l->attr_count != count) return 0;
    if (l->pos_frac > (l->nv_format[0] == GXB_NV_S16X4 ? 31 : 0)) return 0;
    for (unsigned n = 0; n < 8; n++)
        if (l->tex_frac[n] > (l->nv_format[GXB_SLOT_TEX(n)] == GXB_NV_S16X2 ? 31 : 0)) return 0;
    return 1;
}

/* Checks every count and offset. Reads the CPU section only (the other two may
 * be uncached), so it costs a pass over a few KB: call it on each load, before
 * the rt_ fields or anything else is used. */
static inline GxbMeshError gxb_mesh_validate(const void* cpu, uint32_t cpu_size, uint32_t gpu_size,
                                             uint32_t cmd_size) {
    const GxbMesh* m = (const GxbMesh*)cpu;
    uint32_t next_vertex = 0, next_batch = 0;
    if (!cpu || (uintptr_t)cpu % GXB_MESH_ALIGN) return GXB_MESH_E_ALIGN;
    if (cpu_size < sizeof(GxbMesh)) return GXB_MESH_E_SIZE;
    if (m->magic != GXB_MESH_MAGIC) return GXB_MESH_E_MAGIC;
    if (m->version != GXB_MESH_VERSION || m->header_size != sizeof(GxbMesh)) return GXB_MESH_E_VERSION;
    if (m->cpu_size != cpu_size || m->gpu_size != gpu_size || m->cmd_size != cmd_size ||
        (cpu_size | gpu_size | cmd_size) % GXB_MESH_ALIGN)
        return GXB_MESH_E_SIZE;
    if (m->flags & ~(uint32_t)GXB_MESH_HAS_SRC_POS ||
        !gxb_mesh_fits(m->shapes_off, m->shape_count, sizeof(GxbMeshShape), 4, cpu_size) ||
        !gxb_mesh_fits(m->layouts_off, m->layout_count, sizeof(GxbMeshLayout), 4, cpu_size) ||
        !gxb_mesh_fits(m->batches_off, m->batch_count, sizeof(GxbMeshBatch), 4, cpu_size) ||
        !gxb_mesh_fits(m->palette_off, m->palette_count, 2, 2, cpu_size) ||
        m->shapes_off < sizeof(GxbMesh) || m->layouts_off < sizeof(GxbMesh) ||
        m->batches_off < sizeof(GxbMesh) || m->palette_off < sizeof(GxbMesh) ||
        !gxb_mesh_finite(m->first_pos, 6))
        return GXB_MESH_E_TABLE;
    if (m->flags & GXB_MESH_HAS_SRC_POS
            ? m->src_pos_off < sizeof(GxbMesh) || !gxb_mesh_fits(m->src_pos_off, m->vertex_count, 2, 2, cpu_size)
            : m->src_pos_off != 0)
        return GXB_MESH_E_TABLE;

    for (uint32_t i = 0; i < m->layout_count; i++)
        if (!gxb_mesh_layout_ok(&gxb_mesh_layouts(m)[i])) return GXB_MESH_E_LAYOUT;
    for (uint32_t i = 0; i < m->palette_count; i++)
        if (gxb_mesh_palette(m)[i] >= m->draw_mtx_count) return GXB_MESH_E_PALETTE;

    for (uint32_t i = 0; i < m->shape_count; i++) {
        const GxbMeshShape* s = &gxb_mesh_shapes(m)[i];
        const GxbMeshLayout* l;
        uint32_t skinned = s->gx_attrs & GXB_GX_PNMTXIDX;
        if (s->layout >= m->layout_count || s->mtx_type > GXB_MTX_MULTI || s->first_vertex != next_vertex ||
            s->first_batch != next_batch || s->batch_count > m->batch_count - next_batch ||
            (s->batch_count != 0) != (s->vertex_count != 0) || !gxb_mesh_finite(s->cull_center, 4))
            return GXB_MESH_E_SHAPE;
        l = &gxb_mesh_layouts(m)[s->layout];
        if (gxb_mesh_slots_of(s->gx_attrs) != l->attr_mask ||
            l->nv_format[0] == (skinned ? GXB_NV_F32X3 : GXB_NV_F32X4))
            return GXB_MESH_E_SHAPE;
        if (!gxb_mesh_fits(s->vtx_off, s->vertex_count, l->stride, GXB_MESH_ALIGN, gpu_size))
            return GXB_MESH_E_VERTICES;
        for (uint32_t j = 0; j < s->batch_count; j++) {
            const GxbMeshBatch* b = &gxb_mesh_batches(m)[next_batch + j];
            if (b->index_count < 3 || b->index_count > GXB_MESH_MAX_INDICES ||
                !(b->prim == GXB_PRIM_TRIANGLE_STRIP ||
                  (b->prim == GXB_PRIM_TRIANGLES && b->index_count % 3 == 0)) ||
                b->src_group_count == 0 || (uint32_t)b->src_group_first + b->src_group_count > s->src_group_count)
                return GXB_MESH_E_BATCH;
            if (b->palette_count == 0 || b->palette_count > (skinned ? GXB_MESH_PALETTE_MAX : 1) ||
                b->palette_first > m->palette_count || b->palette_count > m->palette_count - b->palette_first)
                return GXB_MESH_E_PALETTE;
            if (!gxb_mesh_fits(b->cmd_off, gxb_mesh_cmd_words(b->index_count) + 1, 4, 4, cmd_size))
                return GXB_MESH_E_COMMAND;
        }
        next_vertex += s->vertex_count;
        next_batch += s->batch_count;
    }
    return next_vertex == m->vertex_count && next_batch == m->batch_count ? GXB_MESH_OK : GXB_MESH_E_SHAPE;
}

/* Checks what the GPU will read: every command word, index and matrix row.
 * Call only after gxb_mesh_validate says OK. Reads all three sections, so it
 * is for tests and prep, not for a release build on the console. */
static inline GxbMeshError gxb_mesh_validate_deep(const GxbMesh* m, const void* gpu, const void* cmd) {
    for (uint32_t i = 0; i < m->shape_count; i++) {
        const GxbMeshShape* s = &gxb_mesh_shapes(m)[i];
        const GxbMeshLayout* l = &gxb_mesh_layouts(m)[s->layout];
        const uint8_t* vtx = (const uint8_t*)gpu + s->vtx_off;
        const uint16_t* src = gxb_mesh_src_pos(m, s);
        for (uint32_t j = 0; j < s->batch_count; j++) {
            const GxbMeshBatch* b = &gxb_mesh_batches(m)[s->first_batch + j];
            const uint32_t* w = (const uint32_t*)((const uint8_t*)cmd + b->cmd_off);
            uint32_t left = b->index_count;
            if (*w++ != GXB_CMD_BEGIN_END || *w++ != b->prim) return GXB_MESH_E_COMMAND;
            while (left) {
                uint32_t pairs = left / 2 < GXB_CMD_MAX_WORDS ? left / 2 : GXB_CMD_MAX_WORDS;
                uint32_t n = pairs ? pairs * 2 : 1;
                if (*w++ != (pairs ? GXB_CMD_ELEMENT16 | pairs << 18 : GXB_CMD_ELEMENT32)) return GXB_MESH_E_COMMAND;
                for (uint32_t k = 0; k < n; k++) {
                    uint32_t v = pairs ? w[k / 2] >> (k & 1) * 16 & 0xFFFF : w[0];
                    uint32_t row = 0;
                    if (v >= s->vertex_count) return GXB_MESH_E_INDEX;
                    if (l->nv_format[0] == GXB_NV_S16X4) {
                        uint16_t r;
                        __builtin_memcpy(&r, vtx + v * l->stride + 6, 2);
                        row = r;
                    } else if (l->nv_format[0] == GXB_NV_F32X4) {
                        float r;
                        __builtin_memcpy(&r, vtx + v * l->stride + 12, 4);
                        if (!(r >= 0.0f && r < 64.0f) || r != (float)(uint32_t)r) return GXB_MESH_E_MATRIX;
                        row = (uint32_t)r;
                    }
                    if (row % 3 || row / 3 >= b->palette_count) return GXB_MESH_E_MATRIX;
                }
                w += pairs ? pairs : 1;
                left -= n;
            }
            if (w[0] != GXB_CMD_BEGIN_END || w[1] != 0 || w[2] != GXB_CMD_RETURN) return GXB_MESH_E_COMMAND;
        }
        for (uint32_t v = 0; src && v < s->vertex_count; v++)
            if (src[v] >= m->src_pos_count) return GXB_MESH_E_SOURCE;
    }
    return GXB_MESH_OK;
}

#endif /* GXB_MESH_H */

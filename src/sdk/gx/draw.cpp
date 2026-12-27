/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A draw: GX registers -> TEV program, vertex programs, constants, textures and state words -> push buffer.
 *
 * What a word costs is decided twice. The dirty bits say which parts have to be worked out again; then every
 * word is compared with what the GPU has (Sent, and the stale bits of the constants) and sent only if it differs.
 * So a wrong dirty bit can only make a draw too expensive or show old state, never mix states.
 *
 * Method numbers and most facts about the hardware: docs/renderer.md. */
#include "cache.h"
#include "gxb/gpu.h"
#include "hw.h"
#include "shader_list.h"
#include "told.h"

#ifdef GXB_DEVELOPER
extern "C" {
volatile uint32_t gxb_gx_tells = 0;
GxbGxTold gxb_gx_draw;
__attribute__((noinline)) void gxb_gx_told() { gxb_gx_tells = gxb_gx_tells; }      /* or the linker leaves the call out */
}
#endif

int (*gxb_picture_shared)(uint32_t gpu);

namespace gxb {
namespace gx {

namespace {

/* ---- push buffer ---- */

/* The state methods whose last value is remembered, packed. Everything else is a command. */
struct Range { uint16_t first, last, at; };
constexpr Range kRanges[] = {
    {0x0260, 0x03BC, 0},      /* combiner inputs, fog, clip windows, blending, depth, culling, factors, ... */
    {0x043C, 0x043C, 88},     /* point size */
    {0x09C0, 0x09C8, 89},     /* fog parameters */
    {0x0A60, 0x0ADC, 92},     /* combiner factors and more inputs */
    {0x1720, 0x179C, 124},    /* vertex arrays */
    {0x17BC, 0x17C0, 156},    /* logic operation */
    {0x1B00, 0x1BFC, 158},    /* textures */
    {0x1E20, 0x1E7C, 222},    /* final combiner factors, outputs, stage programs */
    {0x1E94, 0x1E98, 246},
};
enum { kSent = 248 };
constexpr unsigned place(unsigned method) {
    for (const Range& r : kRanges)
        if (method >= r.first && method <= r.last) return r.at + (method - r.first) / 4;
    return kSent;
}

uint32_t sent[kSent];
uint32_t known[(kSent + 31) / 32];

struct Push {
    uint32_t *p, *end, *head;
    uint32_t method, count;       /* of the open run */
    uint32_t next;                /* the method that would extend it; 1: none */
} out;

struct Pending {                  /* a draw that the next one may join */
    uint32_t prim, first, count;
} pending;

void close_run() {
    if (out.count) *out.head = out.count << 18 | out.method;
    out.count = 0;
    out.next = 1;
}
void chunk(uint32_t words) {      /* contiguous room, for words that belong together */
    if (out.p && out.p + words <= out.end) return;
    close_run();
    if (out.p) hw.drv->pushed(out.p);
    out.p = hw.drv->room(kMaxRoom);
    out.end = out.p + kMaxRoom;
}
void done() {                     /* the driver may use the push buffer again */
    if (!out.p) return;
    close_run();
    hw.drv->pushed(out.p);
    out.p = nullptr;
}
void raw(uint32_t v) {
    *out.p++ = v;
    gx_stats.words++;
}

void push_pending();

void method(uint32_t m, uint32_t v) {
    if (pending.count) push_pending();
    if (m != out.next || out.p == out.end) {
        close_run();
        chunk(2);
        out.head = out.p++;
        out.method = m;
        gx_stats.words++;
    }
    raw(v);
    out.count++;
    out.next = m + 4;
}

inline void set_at(unsigned at, uint32_t m, uint32_t v) {
    uint32_t& k = known[at >> 5];
    if (k >> (at & 31) & 1 && sent[at] == v) return;
    k |= 1u << (at & 31);
    sent[at] = v;
    method(m, v);
}
/* a constant method's place is found by the compiler */
template <unsigned M> inline void set(uint32_t v) {
    constexpr unsigned at = place(M);
    static_assert(at < kSent, "method outside kRanges");
    set_at(at, M, v);
}
template <unsigned M> inline void set_n(unsigned i, uint32_t v) {
    constexpr unsigned at = place(M);
    static_assert(at < kSent, "method outside kRanges");
    set_at(at + i, M + i * 4, v);
}

/* ---- vertices in the ring ---- */

enum { SEGMENTS = 8 };
struct Ring {
    uint32_t at;
    uint32_t fence[SEGMENTS];
    uint8_t open, waiting;        /* segments written since their fence; segments whose fence may not have passed */
    bool moved;                   /* the GPU may have cached what was there before */
    bool apart;                   /* the next vertices begin on lines of memory that the GPU can't have fetched */
} ring;

/* ---- which memory the GPU may still read ---- */

/* For each 64 KB of memory, when a draw last used something that begins there. Time counts fences, so a block that is freed
 * waits for the draws that read it and for no others: what a scene leaves behind mostly needs no wait at all. */
enum { REGION = 16, REGIONS = 1024, KEPT = 8 };
struct {
    uint32_t used[REGIONS];       /* 0: never */
    uint32_t now;                 /* the number of the next fence */
    uint32_t fence[KEPT];         /* the last ones, by number */
} reads;
void reading(uint32_t gpu) { reads.used[gpu >> REGION & (REGIONS - 1)] = reads.now; }

/* ---- what was worked out ---- */

enum { K_ALIAS, K_PROGRAM, K_VP };
Cache tev_cache, vp_cache;
ShaderList list;
uint8_t list_stage = 1;           /* counts stages, for Entry.stage. 0: made ahead of time, not needed yet */
bool list_news;
struct { uint32_t tev_clock, vp_clock; bool on; } early;
/* Records are these bytes. If one of them gets another meaning, ShaderList::LIST_VERSION has to change */
static_assert(sizeof(tev::State) == 272 && sizeof(tev::Stage) == 16 && sizeof(VpKey) == 40 && K_ALIAS == 0 && K_VP == 2, "ShaderList::LIST_VERSION");

/* What the list keeps of a program: the raw state, which leads to the canonical one, or the vertex program's key */
bool list_note(Entry* e) {
    if (e->stage == list_stage && e->kind != K_PROGRAM && list.block() && list.mark(e->hash, e->kind, e->key(), e->key_size)) list_news = true;
    return list_news;
}
VpWork* work;

struct Texture {                  /* of a map */
    uint32_t offset, format, address, control0, control1, filter, rect;
    uint32_t palette;             /* 0 without one, else the word for the chip */
    float s, t;                   /* what coordinates of 0..1 are multiplied by */
    bool blue, ok;
    uint8_t role;                 /* 1: resolved as an indirect texture */
    uint8_t source;               /* Made::source, when it was resolved */
    uint8_t offsets;              /* OFFSETS_*: what its texels are now */
    uint8_t from[3];              /* FROM_*: where GX's S, T and U are in them */
};
struct PassVp {
    VpState from;                 /* what the rest was made of, if `known` */
    bool known;
    VpKey key;
    VpUnits units;
    uint32_t hash;
    uint8_t nunits;
    Entry* entry;                 /* the program, while the cache has made as many `changes` */
    uint32_t changes;
};
struct VbLayout { uint32_t format[4], offset[4], stride, shell; };       /* a byte a slot; shell: its address */
struct Loaded { uint32_t serial; uint8_t start, n; };

/* Indirect textures. GX reads offsets S, T and U from alpha, blue and green, 128 meaning none. The NV2A's bump units read two
 * signed bytes, blue and green, its dot products three plain ones. */
enum { OFFSETS_NO, OFFSETS_SIGNED, OFFSETS_THREE };
enum { FROM_BLUE, FROM_GREEN, FROM_FULL, FROM_NOWHERE };    /* FULL: 255 in every texel */
enum { NEED_S = 1, NEED_T = 2, NEED_U = 4, NEED_CONSTANT = 8 };
/* Pixels that were rewritten; kept: NEED_* that are in them. If they are also drawn there are two forms of them, and one lies in the
 * driver's room for that */
enum { SECOND_NO, SECOND_BENDS, SECOND_DRAWN };
struct Changed { uint32_t gpu; uint8_t offsets, kept, second, how; uint32_t at, bytes; };
struct {
    Changed list[64];
    unsigned n;
} changed;

struct Made {
    tev::State raw;               /* the registers as the compiler wants them, not canonical */
    uint8_t classes[4];           /* raw.reg before textures and canonical form; same thing, kept for comparing */
    uint8_t maps;                 /* textures raw reads */
    uint8_t ind_maps;             /* those of them that are indirect ones */
    uint8_t need[8];              /* NEED_*: what the matrices read of them; CONSTANT: and what they bend doesn't move */
    bool three;                   /* some matrix reads all of S, T and U: depends on texture matrices */
    Texture tex[8];
    uint8_t source[8];            /* the map whose registers this one reads: its own, but in split_maps() */
    uint32_t state_hash;
    PassVp vp[tev::kMaxPasses];
    VpState vs;
    uint32_t attrs;               /* of the last draw */
    uint8_t pos_frac, tex_frac[8];
    uint16_t slots;
    bool fog_on, fog_flat, valid;
    bool k_dirty, units_dirty;
    bool words_dirty;             /* registers that send_pass turns into state words */
    float ztex;                   /* constant depth, < 0: off */
    uint8_t scissor_empty;
    bool setup_done;
    uint32_t vb_base;
    VbLayout vb;
    bool vb_valid;
    uint8_t vb_n, vb_slot[16];    /* the slots that have a stream */
    Loaded loaded[16];
    Loaded* last;
    uint8_t load_at;              /* next free instruction slot */
    uint32_t start;               /* TRANSFORM_PROGRAM_START as sent, ~0 unknown */
} made;

/* ---- the frame buffer's alpha, and the stencil that stands in for it ---- */

/* GXSetDstAlpha writes one number in place of the fragment's alpha, which the NV2A can't. So such a draw is up to three: color and
 * depth, then alpha alone. Most need no second one: nearly everything solid is drawn with 0 over an alpha that is 0 already.
 *   PART_ALL    as GX has it; alpha is the fragment's
 *   PART_COLOR  color and depth, and no alpha
 *   PART_ZERO   alpha becomes 0
 *   PART_VALUE  alpha becomes the constant. Without an alpha test: the program gives 1, blending multiplies it by the constant
 *   PART_ONES   with one, the program's alpha is taken: a logic operation makes it 255,
 *   PART_SCALE  and another draw multiplies that by the constant */
enum Part : uint8_t { PART_ALL, PART_COLOR, PART_ZERO, PART_VALUE, PART_ONES, PART_SCALE };
struct {
    Part part;
    bool last;                    /* of the draw's parts: it writes the depth, or the others would be hidden by themselves */
    bool zero;                    /* alpha is 0 in the whole picture */
    bool marks;                   /* there may be something in the stencil */
    bool once;                    /* each pixel gets the draw's color once, counted in the stencil: see draw() */
    uint8_t use;                  /* GXB_STENCIL_* */
} plane;

bool stores_alpha() { return bits(hw.bp[0x43], 0, 3) == GX_PF_RGBA6_Z24 && bits(hw.bp[0x41], 4, 1); }
bool constant_alpha() { return bits(hw.bp[0x42], 8, 1); }
/* six bits, as GX's frame buffer has them */
uint8_t alpha_value() { const uint32_t v = hw.bp[0x42] & 0xFC; return (uint8_t)(v | v >> 6); }
bool alpha_tested() {
    const uint32_t f = hw.bp[0xF3], a = bits(f, 16, 3), b = bits(f, 19, 3), op = bits(f, 22, 2);
    return !(op == GX_AOP_AND ? a == GX_ALWAYS && b == GX_ALWAYS : op == GX_AOP_OR && (a == GX_ALWAYS || b == GX_ALWAYS));
}
bool reads_alpha() {              /* blending with the alpha that is there */
    const uint32_t m = hw.bp[0x41];
    return m & 1 && !bits(m, 11, 1) && (bits(m, 8, 3) >= 6 || bits(m, 5, 3) >= 6);
}

/* The program the raw state led to. Its address is good until the next TEV miss, which sets it again. */
const tev::Program* program;

VpRow rows[192];                  /* vertex constants */
uint32_t stale[6];                /* rows the GPU doesn't have */

void (*census)(const char*);

/* ---- constants ---- */

bool same_row(const VpRow& a, const VpRow& b) {
    uint32_t x[4], y[4];
    memcpy(x, a, 16), memcpy(y, b, 16);
    return !((x[0] ^ y[0]) | (x[1] ^ y[1]) | (x[2] ^ y[2]) | (x[3] ^ y[3]));
}
void now_stale(unsigned row) { stale[row >> 5] |= 1u << (row & 31); }

/* Runs f, which writes rows first..first+n, and marks those that changed. */
template <class F> void put_rows(unsigned first, unsigned n, F f) {
    VpRow old[12];
    memcpy(old, rows + first, n * sizeof(VpRow));
    f();
    for (unsigned i = 0; i < n; i++)
        if (!same_row(old[i], rows[first + i])) now_stale(first + i);
}

void put_matrix(unsigned slot, const float* pos, const float* nrm) {
    for (unsigned i = 0; i < 3; i++) {
        const unsigned p = VPC_POS + slot * 3 + i, n = VPC_NRM + slot * 3 + i;
        const VpRow q = {nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2], 0};
        VpRow o;
        memcpy(o, pos + i * 4, 16);
        if (!same_row(rows[p], o)) memcpy(rows[p], o, 16), now_stale(p);
        if (!same_row(rows[n], q)) memcpy(rows[n], q, 16), now_stale(n);
    }
}

const float* xfm(unsigned at) { return (const float*)(const void*)(hw.xfm + at); }

void put_slot(unsigned slot, unsigned index) {     /* GX index, or 0xFE for the slots GX doesn't have */
    if (hw.slot_src[slot] == index) return;
    hw.slot_src[slot] = (uint8_t)index;
    if (index == 0xFE) put_matrix(slot, hw.extra_pos[slot - 10][0], hw.extra_nrm[slot - 10][0]);
    else put_matrix(slot, xfm(XF_MTX + index * 4), xfm(XF_NRM + (index & 31) * 3));
}

void projection(float p[4][4], float* far) {
    const uint32_t* const x = hw.xf + 0x20;
    memset(p, 0, 64);
    const bool ortho = x[6];
    p[0][0] = as_float(x[0]);
    p[1][1] = as_float(x[2]);
    p[2][2] = as_float(x[4]);
    p[2][3] = as_float(x[5]);
    p[0][ortho ? 3 : 2] = as_float(x[1]);
    p[1][ortho ? 3 : 2] = as_float(x[3]);
    p[3][ortho ? 3 : 2] = ortho ? 1.0f : -1.0f;
    const float f = p[2][2] != 0 ? p[2][3] / p[2][2] : 0;
    *far = f > 0 ? f : 1e30f;
}

void put_view(float* far) {
    float p[4][4];
    projection(p, far);
    const uint32_t* const v = hw.xf + 0x1A;
    const float sx = as_float(v[0]), sy = as_float(v[1]), sz = as_float(v[2]), oz = as_float(v[5]);
    const float left = (float)bits(hw.bp[0x59], 0, 10) * 2, top = (float)bits(hw.bp[0x59], 10, 10) * 2;
    const float x = as_float(v[3]) - left - sx, y = as_float(v[4]) - top + sy;
    const Target& t = hw.target;
    put_rows(VPC_PROJ, 4, [&] {
        vp_put_proj(rows, p, t.x + x * t.sx, t.y + y * t.sy, 2 * sx * t.sx, -2 * sy * t.sy, (oz - sz) * (1.0f / 16777216.0f),
                    oz * (1.0f / 16777216.0f), t.zmax);
    });
}

/* Depth from a constant texture: z / w of every vertex is that depth. */
void put_constant_depth(float z) {
    put_rows(VPC_PROJ + 2, 1, [&] {
        for (unsigned i = 0; i < 4; i++) rows[VPC_PROJ + 2][i] = rows[VPC_PROJ + 3][i] * z;
    });
}

void put_light(unsigned n) {
    const uint32_t* const w = hw.xfm + XF_LIGHT + n * 16;
    VpLight l;
    memcpy(l.a, w + 4, 12);
    memcpy(l.k, w + 7, 12);
    memcpy(l.pos, w + 10, 12);
    memcpy(l.dir, w + 13, 12);
    for (unsigned i = 0; i < 4; i++) l.color[i] = (uint8_t)(w[3] >> (24 - i * 8));
    VpRow old[3];
    memcpy(old, rows + VPC_LIGHT + n * 3, sizeof old);
    unsigned one = 0;
    put_rows(VPC_ATTN + (n >> 2) * 6, 6, [&] { one = vp_put_light(rows, (int)n, l); });
    for (unsigned i = 0; i < 3; i++)
        if (!same_row(old[i], rows[VPC_LIGHT + n * 3 + i])) now_stale(VPC_LIGHT + n * 3 + i);
    made.vs.ang_one = (uint8_t)((made.vs.ang_one & ~(1u << n)) | (one & 1) << n);
    made.vs.dist_one = (uint8_t)((made.vs.dist_one & ~(1u << n)) | (one >> 1 & 1) << n);
}

/* ---- textures ---- */

void resolve_offsets(unsigned m, const GxbTexture* r);
void resolve_drawn(Texture& t, const GxbTexture* r);

/* SET_TEXTURE_PALETTE: 256 colors, by DMA channel A like the texture */
uint32_t palette_at(unsigned which) { return (hw.drv->ring_gpu + hw.drv->ring_size - kPaletteBytes + (which - 1) * 1024) & 0x03FFFFC0; }

unsigned map_reg(unsigned base, unsigned m) { return base + (m & 3) + (m >> 2) * 0x20; }

void resolve_texture(unsigned m) {
    Texture& t = made.tex[m];
    const float old_s = t.s, old_t = t.t;
    t = Texture{};
    t.s = t.t = 1;
    t.role = made.ind_maps >> m & 1;
    const unsigned map = m;
    t.source = made.source[map], m = t.source;                     /* the registers' map from here on */
    const uint32_t mode0 = hw.bp[map_reg(0x80, m)], mode1 = hw.bp[map_reg(0x84, m)], size = hw.bp[map_reg(0x88, m)];
    const GxbTexture* r = (const GxbTexture*)hw.image[m];
    hw.tex_asked &= (uint8_t)~(1u << m);
    if (!r || ((uintptr_t)r & 3) || r->magic != GXB_TEX_MAGIC || r->version != GXB_TEX_VERSION) {
        TexQuery q = {};
        q.image = r;
        q.width = (uint16_t)(bits(size, 0, 10) + 1);
        q.height = (uint16_t)(bits(size, 10, 10) + 1);
        q.format = (uint8_t)bits(size, 20, 4);
        if (q.format >= 8 && q.format <= 10)
            if (const Palette* p = hw_palette_of(m)) {
                q.palette = p->p;
                q.palette_entries = p->entries;
                q.palette_format = (uint8_t)bits(hw.bp[map_reg(0x98, m)], 10, 2);
            }
        r = hw.drv->texture ? hw.drv->texture(q) : nullptr;
        hw.tex_asked |= (uint8_t)(1u << m);
        if (!r) note(N_tex_unknown, q.width, q.height, q.format);
    } else if (t.role && r->flags & GXB_TEX_BOTH) {
        r++;                                                      /* the converter stored it twice */
    }
    if (r && !r->rt_gpu_address) {
        note(N_tex_no_pixels, r->width, r->height);
        r = nullptr;
    }
    if (r && (r->rt_gpu_address & 127 || r->nv_control1 >> 16 & 63)) {      /* the GPU would stop, and the console with it */
        note(N_tex_place, r->rt_gpu_address, r->nv_control1 >> 16, r->nv_format);
        r = nullptr;
    }
    if (r) {
        const uint32_t ws = mode0 & 3, wt = bits(mode0, 2, 2);
        /* A padded side can't repeat, and in a linear one neither can */
        const bool odd_s = r->flags & GXB_TEX_LINEAR || (r->flags & GXB_TEX_PADDED && r->src_width != r->width);
        const bool odd_t = r->flags & GXB_TEX_LINEAR || (r->flags & GXB_TEX_PADDED && r->src_height != r->height);
        static const uint8_t wrap[4] = {3, 1, 2, 3};
        static const uint8_t min_gx[8] = {0, 2, 4, 0, 1, 3, 5, 1};      /* the register's code -> GXTexFilter */
        if ((odd_s && ws) || (odd_t && wt)) note(N_tex_repeat, ws, wt);
        if (bits(mode0, 19, 2) || bits(mode0, 21, 1)) note(N_tex_clamp, mode0);
        const unsigned f = min_gx[bits(mode0, 5, 3)];
        const unsigned min = r->levels == 1 && f >= 2 ? (f & 1) + 1 : r->flags & GXB_TEX_MIPS_MADE ? 4 : f + 1;
        const auto lod = [&](uint32_t v) { return v > r->dropped * 16u ? (v - r->dropped * 16u) * 16 : 0; };  /* 1/16 -> 1/256 */
        t.offset = r->rt_gpu_address;
        t.format = r->nv_format;
        t.address = (uint32_t)wrap[odd_s ? 0 : ws] | (uint32_t)wrap[odd_t ? 0 : wt] << 8 | 3u << 16;
        t.filter = ((uint32_t)((int32_t)(int8_t)bits(mode0, 9, 8) * 8) & 0x1FFF) | 0x2000 | min << 16 | (bits(mode0, 4, 1) + 1) << 24;
        t.control0 = 1u << 30 | lod(mode1 & 0xFF) << 18 | (r->flags & GXB_TEX_MIPS_MADE ? 0xFFFu : lod(bits(mode1, 8, 8))) << 6;
        t.control1 = r->nv_control1;
        t.rect = r->nv_image_rect;
        if (r->palette) t.palette = palette_at(r->palette);
        t.blue = r->flags & GXB_TEX_ALPHA_FROM_BLUE;
        t.ok = true;
        if (t.role) resolve_offsets(map, r);
        else resolve_drawn(t, r);
        if (r->flags & GXB_TEX_LINEAR) t.s = r->src_width, t.t = r->src_height;
        else if (r->flags & GXB_TEX_PADDED) t.s = (float)r->src_width / r->width, t.t = (float)r->src_height / r->height;
    }
    if (t.s != old_s || t.t != old_t) hw.dirty |= D_TEXGEN;
}

/* ---- indirect textures ---- */

/* GXSetIndTexMtx's matrix: [s or t][S, T, U], in texels per unit of offset */
void bend_matrix(unsigned id, float m[2][3]) {
    const uint32_t* const r = hw.bp + 6 + (id - 1) * 3;
    const uint32_t e = bits(r[0], 22, 2) | bits(r[1], 22, 2) << 2 | bits(r[2], 22, 2) << 4;
    const float scale = as_float((127u - 27u + e) << 23);         /* 11 bits with 10 after the point, times 2^(e - 17) */
    for (unsigned c = 0; c < 3; c++) {
        m[0][c] = (float)((int32_t)(r[c] << 21) >> 21) * scale;
        m[1][c] = (float)((int32_t)(r[c] << 10) >> 21) * scale;
    }
}

void change_texels(uint8_t* p, uint32_t bytes, unsigned how) {
    switch (how & 0xFF) {
    case 0x06:                                                    /* B G R A */
        for (uint32_t i = 0; i + 3 < bytes; i += 4) {
            if (how >> 8 == OFFSETS_THREE) {
                p[i + 2] = p[i + 3];                              /* S, U, T for the dot products */
                continue;
            }
            if (!(how >> 8 & NEED_U << 4)) p[i + 1] = p[i + 3];   /* S, T or U gives way to what is needed */
            else if (!(how >> 8 & NEED_T << 4)) p[i] = p[i + 3];
            p[i] ^= 0x80, p[i + 1] ^= 0x80;
        }
        break;
    case 0x05:                                                    /* 5 6 5 bits, to blue and green in a byte each */
        for (uint32_t i = 0; i + 1 < bytes; i += 2) {
            const unsigned v = p[i] | (unsigned)p[i + 1] << 8, b = v & 31, g = v >> 5 & 63;
            p[i] = (uint8_t)((b << 3 | b >> 2) ^ 0x80), p[i + 1] = (uint8_t)((g << 2 | g >> 4) ^ 0x80);
        }
        break;
    default:                                                      /* a byte is a byte */
        for (uint32_t i = 0; i < bytes; i++) p[i] ^= 0x80;
    }
}

Changed* changed_texels(uint32_t gpu) {
    for (unsigned i = 0; i < changed.n; i++)
        if (changed.list[i].gpu == gpu) return &changed.list[i];
    return nullptr;
}

/* Room for the second form of a texture, or 0 */
uint32_t second_place(uint32_t bytes) {
    const uint32_t end = hw.drv->bends_gpu + hw.drv->bends_bytes;
    uint32_t at = hw.drv->bends_gpu;
    for (unsigned i = 0; at && i < changed.n; i++) {
        const Changed& c = changed.list[i];
        if (c.second && c.at < at + bytes && at < c.at + c.bytes) at = c.at + c.bytes, i = ~0u;      /* behind it, and look again */
    }
    return at && bytes <= end - at ? at : 0;
}

/* A picture whose texels were made into offsets before it was first drawn. The GPU may be reading those, so they stay, and the picture
 * gets a copy that is turned back. */
void resolve_drawn(Texture& t, const GxbTexture* r) {
    if (!(r->flags & GXB_TEX_RT_DRAWN)) const_cast<GxbTexture*>(r)->flags |= GXB_TEX_RT_DRAWN;
    if (r->flags & GXB_TEX_ONE_WAY) note(N_ind_drawn, t.offset, r->width, r->height);
    Changed* const c = changed.n ? changed_texels(t.offset) : nullptr;
    if (!c || c->offsets == OFFSETS_NO || c->second == SECOND_BENDS) return;
    if (!c->second) {
        const bool lost = c->how == 0x05 || c->how == 0x06;       /* a color gave way in these */
        const uint32_t at = lost ? 0 : second_place(r->pixel_size);
        if (!at) return note(N_ind_shared, t.offset, c->offsets, 0);
        c->at = at, c->bytes = r->pixel_size, c->second = SECOND_DRAWN;
        done();
        hw.drv->change_texels(t.offset, at, r->pixel_size, change_texels, c->how);
    }
    t.offset = c->at;
}

/* Makes a map's texture one that offsets can be read from. The pixels are changed once, the first time they are needed. That is done
 * where they are, but for one that was drawn as a picture and that the converter didn't store twice. */
void resolve_offsets(unsigned m, const GxbTexture* r) {
    Texture& t = made.tex[m];
    if (!t.ok || !hw.drv->change_texels) return;
    static const uint8_t swizzled[][2] = {{0x13, 0x00}, {0x1B, 0x01}, {0x1F, 0x19}, {0x20, 0x1A}, {0x11, 0x05}, {0x12, 0x06}, {0x17, 0x28}};
    const uint32_t format = t.format >> 8 & 0xFF;
    uint32_t kind = format;
    for (const auto& f : swizzled)
        if (format == f[0]) kind = f[1];
    const bool linear = kind != format;
    const uint8_t need = made.need[m];
    uint8_t kept = NEED_S | NEED_T | NEED_U, offsets = OFFSETS_SIGNED;
    uint32_t to = format;
    const auto from = [&](uint8_t S, uint8_t T, uint8_t U) { t.from[0] = S, t.from[1] = T, t.from[2] = U; };
    switch (kind) {
    case 0x00: from(FROM_FULL, FROM_BLUE, FROM_BLUE); break;                                         /* Y8: alpha is 1 */
    case 0x01: from(FROM_BLUE, FROM_BLUE, FROM_BLUE); break;                                         /* AY8 */
    case 0x19: from(FROM_BLUE, FROM_FULL, FROM_FULL), to = linear ? 0x1B : 0x01; break;              /* A8, which is white */
    case 0x1A: from(FROM_GREEN, FROM_BLUE, FROM_BLUE), to = linear ? 0x17 : 0x28; break;             /* A8Y8 as G8B8 */
    case 0x05: from(FROM_FULL, FROM_BLUE, FROM_GREEN), to = linear ? 0x17 : 0x28; break;             /* R5G6B5, the same */
    case 0x28: from(FROM_FULL, FROM_BLUE, FROM_GREEN); break;                                        /* G8B8 already */
    case 0x06:
        if (need == (NEED_S | NEED_T | NEED_U | NEED_CONSTANT)) offsets = OFFSETS_THREE;
        else kept = !(need & NEED_S) || (need & 6) == 6 ? NEED_T | NEED_U : need & NEED_U ? NEED_S | NEED_U : NEED_S | NEED_T;
        break;
    default: return note(N_ind_format, format, r->width, r->height);
    }
    Changed* c = changed_texels(t.offset);
    if (!c) {
        if (changed.n == sizeof changed.list / sizeof changed.list[0]) return note(N_ind_full, t.offset);
        /* The converter marks what it sees being read for offsets. Archives share only those that every material changes in the same way
         * (GXB_TEX_ONE_WAY): the first to use one does it for all. One that isn't marked stays as it is. */
        const bool shared = !(r->flags & GXB_TEX_OFFSETS) && gxb_picture_shared && gxb_picture_shared(t.offset);
        const uint32_t at = shared || r->flags & GXB_TEX_RT_DRAWN ? second_place(r->pixel_size) : 0;
        c = &changed.list[changed.n++];
        if (shared && !at) {
            *c = Changed{t.offset, OFFSETS_NO, 0, SECOND_NO, 0, 0, 0};
            return note(N_ind_not_marked, t.offset, r->width, r->height);
        }
        *c = Changed{t.offset, offsets, kept, (uint8_t)(at ? SECOND_BENDS : SECOND_NO), (uint8_t)kind, at, at ? r->pixel_size : 0};
        done();                                                   /* the words that use them have to come after the driver's word on it */
        hw.drv->change_texels(t.offset, at ? at : t.offset, r->pixel_size, change_texels, kind | (offsets == OFFSETS_THREE ? (unsigned)offsets : kept << 4u) << 8);
    }
    if (c->offsets == OFFSETS_NO) return;
    if (kind == 0x06 && c->offsets == OFFSETS_SIGNED)
        from(c->kept & NEED_S ? (c->kept & NEED_T ? FROM_GREEN : FROM_BLUE) : FROM_NOWHERE, c->kept & NEED_T ? FROM_BLUE : FROM_NOWHERE,
             c->kept & NEED_U ? FROM_GREEN : FROM_NOWHERE);
    if (c->offsets != offsets) note(N_ind_shared, t.offset, c->offsets, offsets);
    else if ((need & 7 & ~c->kept) == NEED_S && c->kept == (NEED_T | NEED_U)) note(N_ind_three, m);
    else if (need & 7 & ~c->kept) note(N_ind_shared, t.offset, c->kept, need);
    if (c->second == SECOND_BENDS) t.offset = c->at;
    t.offsets = c->offsets;
    t.format = (t.format & ~0xFF00u) | to << 8;
    if (t.offsets == OFFSETS_SIGNED) t.filter |= 3u << 30;       /* green and blue have a sign, also between two texels */
}

/* The bump matrix takes -8 to 8, 8 itself not: D3D says so of BUMPENVMAT, and the console stopped at 12.65 (G17). That is eight times
 * a whole picture, but in the copy of the screen, whose coordinates are pixels, only 8 of them, and the game's water moves it by 13
 * and 25. So the driver is told, and makes the next copies with coordinates of 0 to 1. What is over the range even so is cut. */
void keep_bend_in_range(uint32_t picture, float to[2][2]) {
    const float most = 8 * (1 - 1.0f / 1024);
    float far = 0;
    for (unsigned i = 0; i < 4; i++) {
        float& v = to[i >> 1][i & 1];
        const float a = __builtin_fabsf(v);
        if (a > far) far = a;
        if (a > most) v = v < 0 ? -most : most;
    }
    if (far > most && !(hw.drv->bent_far && hw.drv->bent_far(picture))) note(N_ind_far, picture, as_word(far));
}

/* ---- TEV ---- */

void log_state(const tev::State& s, uint32_t count, const char* name) {
    if (!census) return;
    char line[2 * sizeof(tev::State) + 96], *p = line;
    const uint8_t* const b = (const uint8_t*)&s;
    for (size_t i = 0; i < tev::state_size(s); i++) {
        *p++ = "0123456789abcdef"[b[i] >> 4];
        *p++ = "0123456789abcdef"[b[i] & 15];
    }
    *p++ = ' ';
    char digits[10];
    int n = 0;
    do digits[n++] = (char)('0' + count % 10); while (count /= 10);
    while (n) *p++ = digits[--n];
    *p++ = ' ';
    for (int i = 0; name && name[i] && i < 80; i++) *p++ = name[i];
    *p = 0;
    census(line);
}

void tev_evicted(Entry* e) {
    list_note(e);
    if (e->kind != K_PROGRAM) return;
    gx_stats.tev_evicted++;
    tev::State s;
    memset(&s, 0, sizeof s);
    memcpy(&s, e->key(), e->key_size);
    log_state(s, e->count, e->name);
}
void vp_evicted(Entry* e) { list_note(e), gx_stats.vp_evicted++; }

uint8_t reg_class(const int16_t* v, int n) {
    bool pos = true, neg = true;
    for (int i = 0; i < n; i++) pos &= v[i] >= 0 && v[i] <= 255, neg &= v[i] <= 0 && v[i] >= -255;
    return pos ? tev::kRegUnsigned : neg ? tev::kRegNegative : tev::kRegMixed;
}

bool classes_changed() {
    bool changed = false;
    for (int r = 0; r < 4; r++) {
        const uint8_t c = (uint8_t)(reg_class(hw.reg[r], 3) | reg_class(hw.reg[r] + 3, 1) << 2);
        changed |= c != made.classes[r];
        made.classes[r] = c;
    }
    return changed;
}

unsigned tex_matrix(unsigned coord) { return bits(hw.mtx_index[coord >> 2], coord < 4 ? 6 + coord * 6 : (coord - 4) * 6, 6); }

enum { IDENTITY = 60 };

/* Whether a coordinate is the same everywhere: its matrix multiplies by 0 and only adds */
bool constant_coordinate(unsigned n) {
    if (tex_matrix(n) == IDENTITY) return false;
    const float* const m = xfm(XF_MTX + tex_matrix(n) * 4);
    for (unsigned i = 0; i < 8; i++)
        if ((i & 3) != 3 && m[i] != 0) return false;
    return !(made.attrs >> (GX_VA_TEX0MTXIDX + n) & 1);
}

/* The indirect half of a stage that reads a texture. Nothing in the game wraps coordinates, uses offsets of fewer than 8 bits,
 * a coordinate as the matrix, or the stage before (docs/renderer.md). Where a model does, its texture stays in place. */
void read_bend(unsigned stage, uint32_t ind) {
    tev::Stage& t = made.raw.st[stage];
    const unsigned mtx = bits(ind, 9, 4), wrap = bits(ind, 13, 6), bias = bits(ind, 4, 3);
    const bool add = bits(ind, 20, 1), replace = wrap == (6 | 6 << 3);
    if (!mtx && !add && !wrap) return;
    float m[2][3] = {};
    if (mtx >= 1 && mtx <= 3) bend_matrix(mtx, m);
    uint8_t need = 0;
    for (unsigned c = 0; c < 3; c++)
        if (m[0][c] != 0 || m[1][c] != 0) need |= (uint8_t)(1u << c);
    if (mtx <= 3 && !need && !wrap && !add) return;       /* an effect that is at 0 costs nothing */
    t.flags = tev::kStageIndirect;
    if (mtx < 1 || mtx > 3 || add || bits(ind, 2, 2) || (wrap && !replace)) return note(N_ind_kind, stage, ind, mtx);
    const unsigned at = bits(hw.bp[0x27], (ind & 3) * 6, 6), map = at & 7;
    if (need == 7) {
        made.three = true;
        if (replace || constant_coordinate(t.tex >> 4 & 7)) need |= NEED_CONSTANT;
    }
    made.need[map] = made.ind_maps >> map & 1 ? (uint8_t)((made.need[map] | (need & 7)) & (need | 7)) : need;
    made.ind_maps |= (uint8_t)(1u << map);
    made.maps |= (uint8_t)(1u << map);
    t.ind = (uint8_t)(map | (at >> 3) << 4);
    t.bend = (uint8_t)(mtx | (~bias & 7) << 3 | (replace ? tev::kBendReplace : 0));
}

/* A map that is drawn and also bends in the same draw, as in two layouts of the game: the chip needs a picture for the one and offsets for
 * the other. So the offsets get a map number that nothing uses, which reads the same registers. */
void split_maps(uint8_t drawn) {
    for (unsigned m = 0; m < 8; m++) {
        if (!(drawn & made.ind_maps & 1u << m) || made.maps == 0xFF) continue;
        const unsigned to = (unsigned)__builtin_ctz(~(uint32_t)made.maps);
        made.source[to] = (uint8_t)m, made.need[to] = made.need[m];
        made.maps |= (uint8_t)(1u << to), made.ind_maps ^= (uint8_t)(1u << to | 1u << m);
        for (unsigned i = 0; i < made.raw.nstages; i++) {
            tev::Stage& t = made.raw.st[i];
            if (t.bend && (t.ind & 7) == m) t.ind = (uint8_t)((t.ind & ~7u) | to);
        }
    }
}

/* Registers -> tev::State. A stage that doesn't read its texture or color doesn't name it, so textures left over
 * from another material are never looked at. */
void read_tev() {
    tev::State& s = made.raw;
    const uint32_t* const b = hw.bp;
    memset(&s, 0, sizeof s);
    s.nstages = (uint8_t)(bits(b[0], 10, 4) + 1);
    const unsigned format = bits(b[0x43], 0, 3);
    const bool alpha = format == GX_PF_RGBA6_Z24;     /* only this one stores alpha; reading it elsewhere gives 1 */
    const bool only_alpha = plane.part >= PART_ZERO;
    s.flags = (uint8_t)((made.fog_on ? tev::kFog : 0) | (b[0x40] & 1 ? tev::kZTest : 0));
    if (plane.last && bits(b[0x40], 4, 1)) s.flags |= tev::kZWrite;
    if (only_alpha) s.flags |= tev::kAlphaWrite;
    else s.flags |= (uint8_t)((bits(b[0x41], 3, 1) ? tev::kColorWrite : 0) |
                              (plane.part == PART_ALL && alpha && bits(b[0x41], 4, 1) ? tev::kAlphaWrite : 0));
    s.acomp = (uint8_t)(bits(b[0xF3], 16, 3) | bits(b[0xF3], 19, 3) << 4);
    s.alogic = (uint8_t)bits(b[0xF3], 22, 2);
    s.aref0 = (uint8_t)b[0xF3];
    s.aref1 = (uint8_t)(b[0xF3] >> 8);
    unsigned src = bits(b[0x41], 8, 3), dst = bits(b[0x41], 5, 3);
    if (!alpha) {
        static const uint8_t opaque[8] = {0, 1, 2, 3, 4, 5, 1, 0};
        src = opaque[src], dst = opaque[dst];
    }
    const bool subtract = bits(b[0x41], 11, 1), blend = b[0x41] & 1;
    s.blend = blend ? (subtract ? tev::kBlendSubtract : tev::kBlendBlend) : bits(b[0x41], 1, 1) ? tev::kBlendLogic : tev::kBlendNone;
    s.blend_fac = (uint8_t)(src | dst << 4);
    s.zfunc = (uint8_t)bits(b[0x40], 1, 3);
    s.logic = (uint8_t)bits(b[0x41], 12, 4);
    memcpy(s.reg, made.classes, 4);
    if (only_alpha) {
        s.blend = tev::kBlendNone, s.blend_fac = 1, s.logic = 0;       /* send_words() has its own for these */
    }

    uint8_t swap[4];
    for (int i = 0; i < 4; i++)
        swap[i] = (uint8_t)((b[0xF6 + i * 2] & 15) | (b[0xF7 + i * 2] & 15) << 4);
    made.maps = made.ind_maps = 0;
    for (uint8_t m = 0; m < 8; m++) made.source[m] = m;
    uint8_t drawn = 0;
    made.three = false;
    if (only_alpha && !alpha_tested()) {       /* what the material does no longer matters: alpha 1 */
        s.nstages = 1;
        s.st[0] = tev::Stage{0xFF, 0xFF, 0x77, 0x67, 0, 1 << 4, 1 << 4, 0, 0, tev::kNoTex, 6, tev::kSwapId, tev::kSwapId, 0, 0, 0};
        return;
    }
    for (unsigned i = 0; i < s.nstages; i++) {
        tev::Stage& t = s.st[i];
        const uint32_t c = b[0xC0 + i * 2], a = b[0xC1 + i * 2];
        const uint32_t order = b[0x28 + i / 2] >> (i & 1 ? 12 : 0), sel = b[0xF6 + i / 2] >> (i & 1 ? 14 : 4);
        t.c_ab = (uint8_t)(bits(c, 12, 4) | bits(c, 8, 4) << 4);
        t.c_cd = (uint8_t)(bits(c, 4, 4) | bits(c, 0, 4) << 4);
        t.a_ab = (uint8_t)(bits(a, 13, 3) | bits(a, 10, 3) << 4);
        t.a_cd = (uint8_t)(bits(a, 7, 3) | bits(a, 4, 3) << 4);
        /* bias 3 marks a compare: its scale field and subtract bit say which one */
        const auto op = [](uint32_t v) { return bits(v, 16, 2) == 3 ? 8 + bits(v, 20, 2) * 2 + bits(v, 18, 1) : bits(v, 18, 1); };
        const auto result = [](uint32_t v) {
            const uint32_t range = bits(v, 16, 2) == 3 ? 0 : bits(v, 16, 2) | bits(v, 20, 2) << 2;
            return (uint8_t)(range | bits(v, 19, 1) << 4 | bits(v, 22, 2) << 5);
        };
        t.op = (uint8_t)(op(c) | op(a) << 4);
        t.c_out = result(c);
        t.a_out = result(a);
        t.kcsel = (uint8_t)bits(sel, 0, 5);
        t.kasel = (uint8_t)bits(sel, 5, 5);
        const auto reads = [&](unsigned from, unsigned to, unsigned from_a) {   /* any input that is one of these */
            for (unsigned k = 0; k < 4; k++) {
                const unsigned x = (k < 2 ? t.c_ab : t.c_cd) >> (k & 1) * 4 & 15, y = (k < 2 ? t.a_ab : t.a_cd) >> (k & 1) * 4 & 7;
                if (x == from || x == to || y == from_a) return true;
            }
            return false;
        };
        const unsigned map = bits(order, 0, 3);
        t.tex = tev::kNoTex;
        if (bits(order, 6, 1) && reads(8, 9, 4)) t.tex = (uint8_t)(map | bits(order, 3, 3) << 4), drawn |= (uint8_t)(1u << map), made.maps |= drawn;
        static const uint8_t ras[8] = {4, 5, 6, 6, 6, 7, 8, 6};
        t.ras = reads(10, 11, 5) ? ras[bits(order, 7, 3)] : 6;
        t.ras_swz = swap[bits(a, 0, 2)];
        t.tex_swz = swap[bits(a, 2, 2)];
        /* an indirect stage moves this stage's coordinate if it has a matrix or adds the one before */
        if (bits(b[0], 16, 3) && t.tex != tev::kNoTex) read_bend(i, b[0x10 + i]);
    }
    if (drawn & made.ind_maps) split_maps(drawn);
}

/* What the textures themselves change in the state */
void apply_textures() {
    tev::State& s = made.raw;
    for (unsigned i = 0; i < s.nstages; i++) {
        tev::Stage& t = s.st[i];
        if (t.tex == tev::kNoTex) continue;
        const Texture& x = made.tex[t.tex & 7];
        if (t.bend) {
            const Texture& o = made.tex[t.ind & 7];
            if (!o.offsets) t.bend = 0;
            else if (o.offsets == OFFSETS_THREE) t.bend |= tev::kBendDot;
        }
        if (!x.ok) t.tex = tev::kNoTex;
        /* intensity in all four channels, but the unit returns alpha 1 */
        else if (x.blue) t.tex_swz = 0 | 1 << 2 | 2 << 4 | 2 << 6;
    }
}

/* From a raw state straight to its program, without the canonical one and a second lookup. Good while the cache keeps its places. */
struct Shortcut { const Entry* alias; Entry* program; uint32_t changes, hash; };
Shortcut shortcuts[128];

const tev::Program* find_program() {
    using namespace tev;
    const State& raw = made.raw;
    const uint32_t raw_hash = hash(raw), raw_size = (uint32_t)state_size(raw);
    State canon;
    Entry* const alias = tev_cache.find(raw_hash, &raw, raw_size, K_ALIAS);
    Shortcut& to = shortcuts[raw_hash % (sizeof shortcuts / sizeof *shortcuts)];
    if (Entry* const e = alias) {
        if (to.alias == e && to.changes == tev_cache.changes()) {
            tev_cache.touch(to.program);
            made.state_hash = to.hash;
            gx_stats.tev_hits++;
            return (const Program*)to.program->data();
        }
        memset(&canon, 0, sizeof canon);
        memcpy(&canon, e->data(), e->size - (uint32_t)(e->data() - (uint8_t*)e));
    } else {
        /* canonicalize() tries every alpha against the alpha compare, too slow to do for each material */
        canon = raw;
        canonicalize(&canon);
        const uint32_t n = (uint32_t)state_size(canon);
        if (Entry* const a = tev_cache.add(raw_hash, &raw, raw_size, K_ALIAS, n, nullptr)) memcpy(a->data(), &canon, n);
    }
    const uint32_t h = hash(canon), size = (uint32_t)state_size(canon);
    made.state_hash = h;
    if (Entry* const e = tev_cache.find(h, &canon, size, K_PROGRAM)) {
        gx_stats.tev_hits++;
        if (alias) to = Shortcut{alias, e, tev_cache.changes(), h};
        return (const Program*)e->data();
    }
    gx_stats.tev_misses++;
    Program p;
    compile(canon, &p);
    if (p.status == kFallback) note(N_tev_fallback, p.error, p.split_error, p.why, h);
    else if (p.status == kApprox) note(N_tev_approx, p.why, p.max_error, h);
    const uint32_t bytes = (uint32_t)(offsetof(Program, pass) + p.npasses * sizeof(Pass));
    Entry* const e = tev_cache.add(h, &canon, size, K_PROGRAM, bytes, current_name());
    if (!e) {
        note(N_tev_too_big);
        return nullptr;
    }
    memcpy(e->data(), &p, bytes);
    return (const Program*)e->data();
}

#ifdef GXB_DEVELOPER
/* Each state that the combiners don't do exactly, once, with who draws it and the numbers of that draw: what the state is made of
 * (tests/tev/run.py --states takes it), the registers and constants, the channels with their colors, the lights they use */
void tell_state(const tev::Program& p) {
    static uint32_t told[128];
    static unsigned n;
    const uint32_t h = made.state_hash;
    if (p.status == tev::kExact || n == sizeof told / sizeof *told) return;
    for (unsigned i = 0; i < n; i++)
        if (told[i] == h) return;
    told[n++] = h;
    tev::State s = made.raw;
    tev::canonicalize(&s);
    note_bytes("state", h, &s, (uint32_t)tev::state_size(s));
    const uint32_t why[2] = {p.why, p.max_error};
    note_bytes("state why, error", h, why, sizeof why);
    note_bytes("state registers", h, hw.reg, sizeof hw.reg);
    note_bytes("state constants", h, hw.konst, sizeof hw.konst);
    note_bytes("state channels", h, hw.xf + 9, 9 * 4);
    uint32_t lights = 0;
    for (unsigned i = 0; i < 4; i++)
        if (hw.xf[0x0E + i] >> 1 & 1) lights |= bits(hw.xf[0x0E + i], 2, 4) | bits(hw.xf[0x0E + i], 11, 4) << 4;
    for (unsigned i = 0; i < 8; i++)
        if (lights >> i & 1) note_bytes("state light", i, hw.xfm + XF_LIGHT + 3 + i * 16, 13 * 4);
}
#endif

/* ---- vertex programs ---- */

void read_channels() {
    for (unsigned i = 0; i < 4; i++) {
        const uint32_t v = hw.xf[0x0E + i];
        VpChanState& c = made.vs.chan[i];
        c.mat_vtx = v & 1;
        c.enable = v >> 1 & 1;
        c.light_mask = (uint8_t)(bits(v, 2, 4) | bits(v, 11, 4) << 4);
        c.amb_vtx = v >> 6 & 1;
        c.diff_fn = (uint8_t)bits(v, 7, 2);
        c.attn_fn = !(v >> 9 & 1) ? VP_AF_NONE : v >> 10 & 1 ? VP_AF_SPOT : VP_AF_SPEC;
    }
    const uint32_t n = bits(hw.xf[0x09], 0, 2);
    made.vs.nchans = (uint8_t)(n > 2 ? 2 : n);
}

enum { POST_IDENTITY = GX_PTIDENTITY - GX_PTTEXMTX0 };

const float (*post_matrix(unsigned coord))[4] {
    unsigned at = bits(hw.xf[0x50 + coord], 0, 6);
    if (at > 61) at = 61;
    return (const float(*)[4])xfm(XF_POST + at * 4);
}

void read_texgen(unsigned n) {
    const uint32_t v = hw.xf[0x40 + n], dual = hw.xf[0x50 + n];
    VpGenState& g = made.vs.gen[n];
    g = VpGenState{};
    static const uint8_t source[16] = {VP_TG_POS, VP_TG_NRM, VP_TG_COLOR0, VP_TG_BINRM, VP_TG_TANGENT, 4, 5, 6, 7, 8, 9, 10, 11, 4, 4, 4};
    switch (bits(v, 4, 3)) {
    case 1:
        g.type = (uint8_t)(VP_TG_BUMP0 + bits(v, 15, 3));
        g.src = (uint8_t)(VP_TG_TEXCOORD0 + bits(v, 12, 3));
        break;
    case 2: case 3:
        g.type = VP_TG_SRTG;
        g.src = (uint8_t)(VP_TG_COLOR0 + bits(v, 4, 1));
        break;
    default:
        g.type = v >> 1 & 1 ? VP_TG_MTX3x4 : VP_TG_MTX2x4;
        g.src = source[bits(v, 7, 4)];
    }
    if (g.src > VP_TG_TEXCOORD6) g.type = VP_TG_SRTG;     /* colors go through as they are */
    g.normalize = bits(dual, 8, 1);
    g.has_post = bits(dual, 0, 6) != POST_IDENTITY;
    if (g.has_post) g.post_q = vp_post_q(post_matrix(n));
    g.identity = tex_matrix(n) == IDENTITY;
    g.per_vertex = made.attrs >> (GX_VA_TEX0MTXIDX + n) & 1;
}

/* What a coordinate is multiplied by for one texture: the chip scales by the size in the SU registers, which is
 * normally the texture's own, and converted textures may count differently. */
void unit_scale(unsigned coord, unsigned map, float* s, float* t) {
    const uint32_t size = hw.bp[map_reg(0x88, made.source[map])];
    const uint32_t w = bits(size, 0, 10) + 1, h = bits(size, 10, 10) + 1;
    const uint32_t cw = (hw.bp[0x30 + coord * 2] & 0xFFFF) + 1, ch = (hw.bp[0x31 + coord * 2] & 0xFFFF) + 1;
    *s = made.tex[map].s, *t = made.tex[map].t;
    if (made.ind_maps >> map & 1) {           /* often on the coordinate of what it bends, and smaller, with a scale to match */
        for (unsigned i = 0; i < bits(hw.bp[0], 16, 3); i++)
            if (bits(hw.bp[0x27], i * 6, 6) == (made.source[map] | coord << 3)) {
                const uint32_t by = hw.bp[0x25 + i / 2] >> (i & 1) * 8;
                *s *= as_float((127u - (by & 15)) << 23), *t *= as_float((127u - (by >> 4 & 15)) << 23);
                break;
            }
    } else if (cw != w) {
        note(N_tex_scale, coord, cw, w);
    }
    if (cw != w) *s *= (float)cw / (float)w;
    if (ch != h) *t *= (float)ch / (float)h;
}

const tev::Pass& pass_of(unsigned i) { return program->pass[i]; }

unsigned unit_count(const tev::Pass& p) {
    unsigned n = 0;
    for (unsigned u = 0; u < tev::kMaxUnits; u++)
        if (p.unit[u] != tev::kNoTex) n = u + 1;
    return n;
}

/* The state of a pass's unit u with its scale folded in: into the matrix, or the post matrix where the program
 * needs the matrix's result unscaled (normalizing) or has no single matrix. */
bool scaled(const VpGenState& g, float s, float t) { return (s != 1 || t != 1) && g.type != VP_TG_SRTG; }

/* What bends unit u of a pass, in the units of its coordinate: s, t = m[..][S, T, U] * offset */
void bend_of(const tev::Pass& p, unsigned u, float m[2][3]) {
    const unsigned map = p.unit[u] & 7;
    const uint32_t size = hw.bp[map_reg(0x88, map)];
    bend_matrix(p.bend[u] & tev::kBendMatrix, m);
    for (unsigned c = 0; c < 3; c++) {
        m[0][c] *= made.tex[map].s / (float)(bits(size, 0, 10) + 1);
        m[1][c] *= made.tex[map].t / (float)(bits(size, 10, 10) + 1);
    }
}
/* What a bent unit's own coordinate has to be moved by, for offsets that aren't in the texels: one that is the same everywhere,
 * and the 128 that GX leaves in without a bias. False: by nothing, whatever the matrix */
bool bend_shift(const tev::Pass& p, unsigned u, float by[2]) {
    float k[3], m[2][3];
    bool any = false;
    const uint8_t* const from = made.tex[p.unit[p.from[u]] & 7].from;
    for (unsigned c = 0; c < 3; c++) {
        k[c] = (from[c] == FROM_FULL ? 127.0f : 0.0f) + (p.bend[u] & tev::kBendOffS << c ? 128.0f : 0.0f);
        any |= k[c] != 0;
    }
    if (!any) return false;
    bend_of(p, u, m);
    for (unsigned i = 0; i < 2; i++) by[i] = m[i][0] * k[0] + m[i][1] * k[1] + m[i][2] * k[2];
    return true;
}

void resolve_vp() {
    VpState vs = made.vs;
    vs.attrs = made.attrs;
    vs.xform = VPX_GX;
    vs.pos_scaled = made.pos_frac != 0;
    vs.fog_type = made.fog_on ? hw_fog_now().type : 0;
    vs.fog_flat = made.fog_flat;
    vs.fog_range = made.fog_on && bits(hw.bp[0xE8], 10, 1);
    for (unsigned i = 0; i < program->npasses; i++) {
        const tev::Pass& p = pass_of(i);
        PassVp& v = made.vp[i];
        vs.colors = p.ras_used & 3;
        v.nunits = vs.ncoords = (uint8_t)unit_count(p);
        memcpy(vs.gen, made.vs.gen, sizeof vs.gen);
        vs.divide = vs.fixed = 0;
        /* Two units can use one coordinate with different scales. The program only has to know that there is one,
         * and scaling a coordinate that didn't need it is harmless. */
        for (unsigned u = 0; u < v.nunits; u++) {
            const uint8_t unit = p.unit[u];
            const unsigned c = unit == tev::kNoTex ? 0 : unit >> 4 & 7;
            vs.coord[u] = (uint8_t)c;
            if (p.mode[u] == tev::kUnitDot || p.mode[u] == tev::kUnitDotEnd) vs.fixed |= (uint8_t)(1u << u);
            if (unit == tev::kNoTex || vs.fixed >> u & 1) continue;
            float s, t;
            unit_scale(c, unit & 7, &s, &t);
            VpGenState& g = vs.gen[c];
            if (p.mode[u] == tev::kUnitBent) {
                float by[2];
                vs.divide |= (uint8_t)(1u << u);
                if ((p.bend[u] & tev::kBendReplace || bend_shift(p, u, by)) && g.type != VP_TG_SRTG) g.has_post = 1;
            }
            if (!scaled(g, s, t)) {
                if (g.type == VP_TG_SRTG && (s != 1 || t != 1)) note(N_tex_scale, c, as_word(s), 0);
                continue;
            }
            if (g.has_post || g.normalize || g.per_vertex) g.has_post = 1;
            else g.identity = 0;
        }
        if (v.known && !memcmp(&vs, &v.from, sizeof vs)) continue;
        v.from = vs, v.known = true, v.entry = nullptr;
        const VpError err = vp_resolve(vs, &v.key, &v.units);
        if (err) note(N_vp_error, err, vs.attrs);
        if (v.units.approx) note(N_vp_approx, v.units.approx, vs.attrs);
        v.hash = vp_hash(v.key);
    }
}

/* Runs f, which writes one unit's matrix rows and maybe its post rows. */
template <class F> void put_unit_rows(unsigned u, F f) {
    VpRow post[3];
    memcpy(post, rows + VPC_POST + u * 3, sizeof post);
    put_rows(VPC_TEXGEN + u * 3, 3, f);
    for (unsigned i = VPC_POST + u * 3, n = 0; n < 3; i++, n++)
        if (!same_row(post[n], rows[i])) now_stale(i);
}

void put_units(const tev::Pass& p, const PassVp& v) {
    static const float unity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    for (unsigned u = 0; u < v.nunits; u++) {
        const uint8_t unit = p.unit[u];
        if (p.mode[u] == tev::kUnitDot) {       /* and the one after it: the matrix's two rows, over red, green, blue = S, U, T */
            float m[2][3];
            bend_of(p, u + 1, m);
            for (unsigned i = 0; i < 2; i++, u++) {
                const float row[3] = {m[i][0] * 127, m[i][2] * 127, m[i][1] * 127};
                put_unit_rows(u, [&] {
                    for (unsigned k = 0; k < 3; k++) {
                        float* const at = rows[VPC_TEXGEN + u * 3 + k];
                        at[0] = at[1] = at[2] = 0, at[3] = row[k];
                    }
                });
            }
            u--;
            continue;
        }
        if (unit == tev::kNoTex) continue;
        const unsigned n = v.units.gen[u];
        const VpGenState& g = made.vs.gen[n];
        float s, t, m[3][4], post[3][4];
        unit_scale(unit >> 4 & 7, unit & 7, &s, &t);
        memcpy(m, g.identity ? unity[0] : xfm(XF_MTX + tex_matrix(n) * 4), g.type == VP_TG_MTX2x4 && !g.identity ? 32 : 48);
        if (g.type == VP_TG_MTX2x4) m[2][0] = m[2][1] = m[2][2] = 0, m[2][3] = 1;      /* its third result is 1 */
        memcpy(post, g.has_post ? post_matrix(n)[0] : unity[0], sizeof post);
        bool has_post = g.has_post;
        if (scaled(g, s, t)) {
            const bool in_post = g.has_post || g.normalize || g.per_vertex;
            float(*const at)[4] = in_post ? post : m;
            for (unsigned i = 0; i < 4; i++) at[0][i] *= s, at[1][i] *= t;
            has_post |= in_post;
        }
        if (p.mode[u] == tev::kUnitBent && g.type != VP_TG_SRTG) {
            float by[2];
            const bool replace = p.bend[u] & tev::kBendReplace, moved = bend_shift(p, u, by);
            if (replace) memset(post, 0, 32);
            if (moved) for (unsigned i = 0; i < 2; i++)
                for (unsigned k = 0; k < 4; k++) post[i][k] += by[i] * post[2][k];
            has_post |= replace || moved;
        }
        float fraction = 1;       /* of the source's integers */
        if (g.src == VP_TG_POS) fraction = as_float((127u - made.pos_frac) << 23);
        else if (g.src >= VP_TG_TEX0 && g.src <= VP_TG_TEX7) fraction = as_float((127u - made.tex_frac[g.src - VP_TG_TEX0]) << 23);
        if (v.key.even == u + 1) put_rows(VPC_SIZE, 1, [&] { vp_put_size(rows, s, t); });
        put_unit_rows(u, [&] { vp_put_unit(rows, (int)u, v.key.unit[u], m, has_post ? post : nullptr, fraction); });
    }
}

/* ---- what the GPU is told ---- */

void setup() {                    /* once after somebody else used it; the driver sets targets and CONTROL0 */
    static const uint32_t fixed[][2] = {
        {0x0314, 0},              /* lighting: our programs do it */
        {0x03B8, 1},              /* SPECULAR_ENABLE: without it oD1 never reaches the combiners */
        {0x0294, 0x00020001},     /* LIGHT_CONTROL: separate specular, with its own alpha */
        {0x0328, 0},              /* skinning */
        {0x0318, 0},              /* point parameters: fixed size */
        {0x037C, 0x1D01},         /* smooth shading */
        {0x03A0, 0x0900},         /* front faces are clockwise, as GX's are once y points down */
        {0x02B4, 0},              /* window clip rectangles include */
        {0x029C, 0x2601},         /* fog: the factor is oFog.x, through LINEAR with (2, -1, 0), 1 for no fog */
        {0x02A0, 0},
        {0x09C0, 0x40000000}, {0x09C4, 0xBF800000}, {0x09C8, 0},
        {0x1E94, 6},              /* vertex programs, constants 0..191 */
        {0x1E98, 0},              /* which don't write constants */
    };
    for (const auto& f : fixed) set_at(place(f[0]), f[0], f[1]);
    method(0x1D78, 0x10);         /* depth past near and far is clamped, as GX's is; w still clips */
}

/* Up to 8 rows of constants from row r */
void put_constants(unsigned r, unsigned n) {
    if (pending.count) push_pending();
    close_run();
    chunk(3 + n * 4);
    out.p[0] = 1u << 18 | 0x1EA4, out.p[1] = r;
    out.p[2] = n * 4 << 18 | 0x0B80;
    memcpy(out.p + 3, rows[r], n * 16);
    out.p += 3 + n * 4;
    gx_stats.words += 3 + n * 4;
}

Entry* make_vp(const VpKey& key, uint32_t hash) {
    VpProgram made_now;
    const VpStats before = vp_stats;
    const VpError err = vp_generate(key, &made_now, work);
    if (err) note(N_vp_error, err);
    if (vp_stats.lights_dropped != before.lights_dropped) note(N_vp_lights, made_now.lights_dropped);
    const uint32_t bytes = (uint32_t)offsetof(VpProgram, words) + made_now.n * 16u;
    Entry* const e = vp_cache.add(hash, &key, sizeof key, K_VP, bytes, nullptr);
    memcpy(e->data(), &made_now, bytes);            /* fits: the block is many times the longest program */
    return e;
}

void send_program(PassVp& v) {
    const VpProgram* p;
    Entry* e = v.entry && v.changes == vp_cache.changes() ? v.entry : nullptr;
    if (e) vp_cache.touch(e);
    else e = vp_cache.find(v.hash, &v.key, sizeof v.key, K_VP);
    if (e) {
        gx_stats.vp_hits++;
    } else {
        gx_stats.vp_misses++;
        e = make_vp(v.key, v.hash);
    }
    v.entry = e, v.changes = vp_cache.changes();
    p = (const VpProgram*)e->data();

    Loaded* at = made.last && made.last->n && made.last->serial == e->serial ? made.last : nullptr;
    if (!at)
        for (Loaded& l : made.loaded)
            if (l.n && l.serial == e->serial) at = &l;
    if (!at) {
        gx_stats.vp_uploads++;
        if (made.load_at + p->n > VP_MAX_INSNS) made.load_at = 0;
        const unsigned from = made.load_at, to = from + p->n;
        for (Loaded& l : made.loaded) {
            if (l.n && l.start < to && l.start + l.n > from) l.n = 0;
            if (!l.n && !at) at = &l;
        }
        if (!at) at = &made.loaded[0];
        *at = Loaded{e->serial, (uint8_t)from, (uint8_t)p->n};
        made.load_at = (uint8_t)to;
        method(0x1E9C, from);
        for (unsigned i = 0; i < p->n * 4u; i++) {
            if (!(i & 31)) close_run();             /* 32 words of window, then from its start again */
            method(0x0B00 + (i & 31) * 4, p->words[i]);
        }
    }
    made.last = at;
    if (made.start != at->start) method(0x1EA0, made.start = at->start);

    /* constants it reads and the GPU doesn't have */
    uint32_t want[6];
    for (unsigned i = 0; i < 6; i++) want[i] = p->reads[i];
    if (v.key.xform == VPM_PALETTE) {               /* slot 0 stands for all that are in use */
        static const uint8_t bases[2] = {VPC_POS, VPC_NRM};
        for (const unsigned base : bases) {
            uint32_t read = 0;
            for (unsigned i = 0; i < 3; i++) read |= (want[(base + i) >> 5] >> ((base + i) & 31) & 1) << i, want[(base + i) >> 5] &= ~(1u << ((base + i) & 31));
            if (!read) continue;
            for (uint32_t left = made.slots; left; left &= left - 1) {
                const unsigned row = base + (unsigned)__builtin_ctz(left) * 3, bit = row & 31;
                want[row >> 5] |= read << bit;
                if (bit > 29) want[(row >> 5) + 1] |= read >> (32 - bit);
            }
        }
    }
    for (unsigned w = 0; w < 6; w++)
        for (uint32_t left = want[w] & stale[w]; left;) {
            /* rows that follow each other go in one piece, up to the 32 words of the window */
            const unsigned bit = (unsigned)__builtin_ctz(left);
            const uint32_t ones = left >> bit, gap = ~ones;
            unsigned n = gap ? (unsigned)__builtin_ctz(gap) : 32u;
            if (n > 8) n = 8;
            put_constants(w * 32 + bit, n);
            const uint32_t sent_now = ((1u << n) - 1) << bit;
            left &= ~sent_now, stale[w] &= ~sent_now;
        }
}

void send_raster() {
    const uint32_t* const b = hw.bp;
    static const uint32_t cull[4] = {0x0404, 0x0405, 0x0404, 0x0408};     /* the register's order: none, back, front, both */
    const uint32_t c = bits(b[0], 14, 2);
    set<0x0308>(c != 0);
    if (c) set<0x039C>(cull[c]);
    const Target& t = hw.target;
    /* scissor registers count from 342, like the viewport's offsets */
    const int ox = (int)bits(b[0x59], 0, 10) * 2, oy = (int)bits(b[0x59], 10, 10) * 2;
    const float x0 = t.x + (float)((int)bits(b[0x20], 12, 11) - ox) * t.sx, y0 = t.y + (float)((int)bits(b[0x20], 0, 11) - oy) * t.sy;
    const float x1 = t.x + (float)((int)bits(b[0x21], 12, 11) + 1 - ox) * t.sx, y1 = t.y + (float)((int)bits(b[0x21], 0, 11) + 1 - oy) * t.sy;
    const auto edge = [](float v, int limit) { return v <= 0 ? 0 : v >= (float)limit ? limit : (int)(v + 0.5f); };
    const int l = edge(x0, t.width), r = edge(x1, t.width), top = edge(y0, t.height), bottom = edge(y1, t.height);
    made.scissor_empty = l >= r || top >= bottom;
    if (!made.scissor_empty)
        for (unsigned i = 0; i < 8; i++) set_n<0x02C0>(i, (uint32_t)l | (uint32_t)(r - 1) << 16);   /* a pixel in any of the eight passes */
    if (!made.scissor_empty)
        for (unsigned i = 0; i < 8; i++) set_n<0x02E0>(i, (uint32_t)top | (uint32_t)(bottom - 1) << 16);
    /* both count sixths of a pixel, the NV2A eighths */
    set<0x0380>((bits(b[0x22], 0, 8) * 8 + 3) / 6);
    set<0x043C>((bits(b[0x22], 8, 8) * 8 + 3) / 6);
    set<0x0310>(t.dither && bits(b[0x41], 2, 1));
}

void send_stencil() {
    enum { KEEP = 0x1E00, REPLACE = 0x1E01, UP = 0x1E02, DOWN = 0x1E03, NONE = 1 };
    const uint32_t mode = hw.bp[0x41];
    uint32_t op = NONE;
    if (plane.once) {
        set<0x032C>(1), set<0x0360>(0xFF);
        set<0x0364>(plane.part == PART_COLOR ? 0x202 : 0x207);           /* only where it is 0 still, or always */
        set<0x0368>(0), set<0x036C>(0xFF), set<0x0370>(KEEP), set<0x0374>(KEEP);
        set<0x0378>(plane.part == PART_COLOR ? (uint32_t)UP : 0);
        return;
    }
    if (hw.away || plane.part > PART_COLOR) op = NONE;
    else if (plane.use == GXB_STENCIL_SHOW) op = 0;
    else if (stores_alpha() && (plane.use == GXB_STENCIL_MARK || (plane.marks && constant_alpha() && !alpha_value()))) {
        if (constant_alpha()) op = alpha_value() ? (uint32_t)REPLACE : 0;
        else op = bits(mode, 11, 1) ? DOWN : UP;            /* ends at 0 and at 255, as GX's sums end */
    }
    set<0x032C>(op != NONE);
    if (op == NONE) return;
    set<0x0360>(0xFF);
    set<0x0364>(plane.use == GXB_STENCIL_SHOW ? 0x205 : 0x207);          /* where there is any, or always */
    set<0x0368>(op == REPLACE ? alpha_value() : 0);
    set<0x036C>(0xFF);
    set<0x0370>(KEEP);            /* anything else here, and the chip's early depth test drops pixels it shouldn't: RXDK's Direct3D */
    const bool turned = gx_stencil_on_fail && plane.use == GXB_STENCIL_MARK && bits(hw.bp[0x40], 0, 4) == (1 | GX_GEQUAL << 1);
    set<0x0374>(turned ? op : (uint32_t)KEEP);
    set<0x0378>(turned ? (uint32_t)KEEP : op);
    if (turned) set<0x0354>(0x201);                         /* what isn't behind fails, instead of what is behind passing */
}

#ifdef GXB_DEVELOPER
void tell_draw(unsigned index, const tev::Pass& p) {
    GxbGxTold& told = gxb_gx_draw;
    told.number++;
    told.hash = made.state_hash;
    memcpy(told.reg, hw.reg, sizeof told.reg), memcpy(told.konst, hw.konst, sizeof told.konst);
    memcpy(told.channels, hw.xf + 9, sizeof told.channels);
    memcpy(told.color_icw, p.color_icw, sizeof told.color_icw), memcpy(told.alpha_icw, p.alpha_icw, sizeof told.alpha_icw);
    told.ncombiners = p.ncombiners, told.pass = (uint8_t)index, told.passes = program->npasses;
    told.why = program->why, told.max_error = program->max_error, told.fog = p.fog;
    memcpy(told.unit, p.unit, 4), memcpy(told.mode, p.mode, 4), memcpy(told.bend, p.bend, 4);
    who_draws(told.name, sizeof told.name);
    memcpy(told.state, &made.raw, sizeof told.state);
    gxb_gx_told();
    method(GXB_GX_TOLD_METHOD, told.number);
}
#endif

void send_words(unsigned index) {
    using namespace tev;
    const Pass& p = pass_of(index);
#ifdef GXB_DEVELOPER
    if (gxb_gx_tells) tell_draw(index, p);
#endif

    /* alpha compare, depth, blending */
    set<0x0300>(p.afunc != 7);
    if (p.afunc != 7) {
        set<0x033C>(0x200u + p.afunc);
        set<0x0340>(p.aref);
        if (bits(hw.bp[0x43], 6, 1) && p.flags & kZWrite) note(N_z_before_tex, hw.bp[0xF3]);
    }
    set<0x030C>(p.flags & kZTest ? 1 : 0);
    if (p.flags & kZTest) set<0x0354>(0x200u + p.zfunc);
    set<0x035C>(p.flags & kZWrite ? 1 : 0);
    set<0x0358>((p.flags & kColorWrite ? 0x00010101u : 0) | (p.flags & kAlphaWrite ? 0x01000000u : 0));
    static const uint16_t src[8] = {0, 1, 0x306, 0x307, 0x302, 0x303, 0x304, 0x305};
    static const uint16_t dst[8] = {0, 1, 0x300, 0x301, 0x302, 0x303, 0x304, 0x305};
    const bool blend = p.blend == kBlendBlend || p.blend == kBlendSubtract;
    set<0x0304>(blend);
    if (blend) {
        const bool subtract = p.blend == kBlendSubtract;         /* destination - source, factors ignored */
        set<0x0344>(subtract ? 1 : src[p.blend_fac & 7]);
        set<0x0348>(subtract ? 1 : dst[p.blend_fac >> 4 & 7]);
        set<0x0350>(subtract ? 0x800B : 0x8006);
    }
    set<0x17BC>(p.blend == kBlendLogic || plane.part == PART_ONES);
    if (plane.part == PART_ONES) set<0x17C0>(0x150F);
    else if (p.blend == kBlendLogic) set<0x17C0>(0x1500u + bits(hw.bp[0x41], 12, 4));
    if (plane.part >= PART_ZERO && plane.part != PART_ONES) {
        set<0x0304>(1);
        set<0x0344>(plane.part == PART_VALUE ? 0x8003 : 0);              /* the constant's alpha */
        set<0x0348>(plane.part == PART_SCALE ? 0x8003 : 0);
        set<0x0350>(0x8006);
        set<0x034C>((uint32_t)alpha_value() << 24);
    }
    send_stencil();

    /* combiners */
    for (unsigned i = 0; i < p.ncombiners; i++) {
        set_n<0x0260>(i, p.alpha_icw[i]);
        set_n<0x0AC0>(i, p.color_icw[i]);
        set_n<0x0AA0>(i, p.alpha_ocw[i]);
        set_n<0x1E40>(i, p.color_ocw[i]);
    }
    set<0x1E60>(p.control);
    uint32_t cw0 = p.cw0, cw1 = p.cw1;
    if (made.fog_on) fog_words(p, &cw0, &cw1);
    set<0x0288>(cw0);
    set<0x028C>(cw1);
    set<0x02A4>(made.fog_on);
    if (made.fog_on) {
        const uint32_t f = hw.bp[0xF2];                          /* blue in the low byte; the method wants red there */
        set<0x02A8>(bits(f, 16, 8) | (f & 0xFF00) | (f & 0xFF) << 16 | 0xFF000000u);
    }
    const auto constant = [](uint16_t rgb, uint16_t a) {
        uint8_t c[4] = {0, 0, 0, 0};
        if (rgb) load_const(rgb, hw.reg, hw.konst, c);
        if (a) load_const(a, hw.reg, hw.konst, c);
        return (uint32_t)c[3] << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
    };
    for (unsigned i = 0; i < p.ncombiners; i++) {
        if (p.cref[i][0] | p.cref[i][1]) set_n<0x0A60>(i, constant(p.cref[i][0], p.cref[i][1]));
        if (p.cref[i][2] | p.cref[i][3]) set_n<0x0A80>(i, constant(p.cref[i][2], p.cref[i][3]));
    }
    if (p.fref[0] | p.fref[1]) set<0x1E20>(constant(p.fref[0], p.fref[1]));
    if (p.fref[2] | p.fref[3]) set<0x1E24>(constant(p.fref[2], p.fref[3]));

    /* textures */
    uint32_t stages = 0;
    for (unsigned u = 0; u < kMaxUnits; u++) {
        stages |= (uint32_t)p.mode[u] << u * 5;
        if (p.mode[u] == kUnitBent) {
            float m[2][3], to[2][2] = {};                        /* to[s, t][blue, green] */
            bend_of(p, u, m);
            const uint8_t* const from = made.tex[p.unit[p.from[u]] & 7].from;
            for (unsigned c = 0; c < 3; c++)
                if (from[c] <= FROM_GREEN) to[0][from[c]] += m[0][c] * 128, to[1][from[c]] += m[1][c] * 128;   /* the chip divides by 128 */
            keep_bend_in_range(made.tex[p.unit[u] & 7].offset, to);
            /* its registers' order is 00, 01, 11, 10: blue to s, blue to t, green to t, green to s. The console showed both (GB21) */
            static const uint8_t order[4][2] = {{0, FROM_BLUE}, {1, FROM_BLUE}, {1, FROM_GREEN}, {0, FROM_GREEN}};
            for (unsigned i = 0; i < 4; i++) set_n<0x1B28>(u * 16 + i, as_word(to[order[i][0]][order[i][1]]));
        }
        if (p.unit[u] == kNoTex) {
            set_n<0x1B0C>(u * 16, 0);
            continue;
        }
        const Texture& t = made.tex[p.unit[u] & 7];
        if (t.palette) {
            /* the chip may keep the colors that it loaded, or lose them to another texture: each new texture names its palette again */
            const unsigned at = place(0x1B20) + u * 16;
            if (sent[place(0x1B00) + u * 16] != t.offset) known[at >> 5] &= ~(1u << (at & 31));
        }
        set_n<0x1B00>(u * 16, t.offset);
        set_n<0x1B04>(u * 16, t.format);
        set_n<0x1B08>(u * 16, t.address);
        set_n<0x1B0C>(u * 16, t.control0);
        if (t.rect) set_n<0x1B10>(u * 16, t.control1), set_n<0x1B1C>(u * 16, t.rect);
        set_n<0x1B14>(u * 16, t.filter);
        if (t.palette) set_n<0x1B20>(u * 16, t.palette);
    }
    set<0x1E70>(stages);
    set<0x1E78>((uint32_t)p.from[2] << 16 | (uint32_t)p.from[3] << 20);
    if (p.mode[1] == kUnitDot) set<0x1E74>(1 | 1 << 4);          /* units 1 and 2 read (byte - 128) / 127 */

}

void send_pass(unsigned index) {
    const bool more = program->npasses > 1;
#ifdef GXB_DEVELOPER
    made.words_dirty |= gxb_gx_tells != 0;      /* the next draw can be another material's with the same words */
#endif
    if (made.words_dirty || more) send_words(index);
    if (made.units_dirty || more) put_units(pass_of(index), made.vp[index]);
    send_program(made.vp[index]);
}

/* ---- primitives ---- */

enum { NV_POINTS = 1, NV_LINES, NV_LINE_LOOP, NV_LINE_STRIP, NV_TRIANGLES, NV_STRIP, NV_FAN, NV_QUADS };
struct Prim { uint8_t nv, each, first; };   /* each: vertices of a separate primitive, 0: connected. first: vertices of the first */
const Prim& prim_of(unsigned gx) {
    static const Prim p[8] = {{NV_QUADS, 4, 4}, {NV_QUADS, 4, 4}, {NV_TRIANGLES, 3, 3}, {NV_STRIP, 0, 3},
                              {NV_FAN, 0, 3}, {NV_LINES, 2, 2}, {NV_LINE_STRIP, 0, 2}, {NV_POINTS, 1, 1}};
    return p[gx >> 3 & 7];
}

void push_draw(uint32_t nv, uint32_t first, uint32_t count) {
    const uint32_t n = (count + 255) / 256;
    close_run();
    chunk(n + 5);
    raw(1u << 18 | 0x17FC), raw(nv);
    raw(0x40000000u | n << 18 | 0x1810);
    for (uint32_t left = count; left; first += 256) {
        const uint32_t k = left < 256 ? left : 256;
        raw((k - 1) << 24 | first);
        left -= k;
    }
    raw(1u << 18 | 0x17FC), raw(0);
}

void push_pending() {
    const Pending d = pending;
    pending.count = 0;
    push_draw(d.prim, d.first, d.count);
}

/* Primitive i of a draw by itself */
void push_one(const Prim& p, uint32_t first, uint32_t i) {
    if (p.each) return push_draw(p.nv, first + i * p.each, p.each);
    if (p.nv == NV_LINE_STRIP) return push_draw(NV_LINES, first + i, 2);
    /* odd triangles of a strip turn the other way */
    const uint32_t a = p.nv == NV_FAN ? first : first + i + (i & 1), b = p.nv == NV_FAN ? first + i + 1 : first + i + !(i & 1);
    const uint32_t c = first + i + 2;
    close_run();
    chunk(8);
    raw(1u << 18 | 0x17FC), raw(NV_TRIANGLES);
    raw(1u << 18 | 0x1800), raw(a | b << 16);
    raw(1u << 18 | 0x1808), raw(c);
    raw(1u << 18 | 0x17FC), raw(0);
}

/* A triangle list or strip that is longer than a chunk, in several. Each begins at a triangle that turns the usual way */
void push_long(const uint32_t* w, const uint32_t* end) {
    enum { PIECE = 504 };         /* pairs of indices: whole triangles, and room for the 7 words around them */
    static_assert(PIECE % 3 == 0 && PIECE + 7 <= kMaxRoom);
    const uint32_t prim = w[1];
    uint32_t left = 0, before = 0, *head = nullptr;
    const auto close = [&] {
        if (head) *head |= (uint32_t)(out.p - head - 1) << 18;
        head = nullptr;
    };
    for (w += 2; w < end;) {
        const uint32_t at = *w & 0x1FFC, *const last = w + 1 + (*w >> 18 & 0x7FF);
        if (at != 0x1800) {       /* the odd index and the end */
            close();
            while (w < last) raw(*w++);
            continue;
        }
        for (w++; w < last; w++) {
            if (!left) {
                const bool more = head != nullptr;
                close();
                if (more) raw(1u << 18 | 0x17FC), raw(0);
                chunk(kMaxRoom);
                raw(1u << 18 | 0x17FC), raw(prim);
                head = out.p;
                raw(0x40000000u | 0x1800);
                left = PIECE;
                if (more && prim == NV_STRIP) raw(before), left--;
            }
            raw(before = *w), left--;
        }
    }
}

/* Ready-made words. Copied, because the chip can call them where they lie only once in a run (docs/renderer.md). All of a primitive goes
 * into one chunk: for a new one Direct3D may first write a fence, and the GPU takes no state between a primitive's begin and end. It
 * stops with an error, and the whole console with it. */
void push_words(const uint32_t* w, uint32_t n) {
    close_run();
    for (const uint32_t* const end = w + n; w < end;) {
        const uint32_t* to = w;
        bool inside = false;
        do {
            if ((*to & 0x1FFC) == 0x17FC) inside = to[1] != 0;
            to += 1 + (*to >> 18 & 0x7FF);
        } while (inside && to < end);
        if (to - w > kMaxRoom) {
            push_long(w, to);
        } else {
            chunk((uint32_t)(to - w));
            memcpy(out.p, w, (size_t)(to - w) * 4);
            out.p += to - w, gx_stats.words += (uint32_t)(to - w);
        }
        w = to;
    }
}

/* Lines and points can add a fraction to the coordinates of their far corners, for textured sprites. */
void look_at_offsets(unsigned prim) {
    const uint32_t lp = hw.bp[0x22];
    const bool point = prim == GX_POINTS;
    if (!bits(lp, point ? 19 : 16, 3)) return;
    for (unsigned c = 0; c < 8; c++)
        if (bits(hw.bp[0x30 + c * 2], point ? 19 : 18, 1)) return note(N_tex_offsets, prim, lp, c);
}

void send_vertices(const Source& s, uint32_t* first) {
    uint32_t base = s.gpu;
    *first = 0;
    /* keep the arrays where they are and count from there, if the new vertices line up with the old ones */
    if (s.prim && made.vb_valid && s.stride == made.vb.stride && s.gpu >= made.vb_base) {
        const uint32_t off = s.gpu - made.vb_base;
        if (off % s.stride == 0 && off / s.stride + s.count <= 0xFFFF) base = made.vb_base, *first = off / s.stride;
    }
    if (ring.moved) {
        method(0x1710, 0);        /* BREAK_VERTEX_BUFFER_CACHE: it goes by address */
        ring.moved = false;
    }
    /* one shape after another mostly has the same layout, so look at all of it before each of its 16 slots */
    VbLayout now = {{}, {}, s.stride, s.shell};
    memcpy(now.format, s.format, 16), memcpy(now.offset, s.offset, 16);
    const bool same = made.vb_valid && !memcmp(&now, &made.vb, sizeof now);
    if (same && base == made.vb_base) return;
    made.vb_base = base;
    made.vb = now;
    made.vb_valid = true;
    const auto shell = [&](unsigned i) { return s.shell && i == GXB_SLOT_SHELL; };
    if (!same) {
        made.vb_n = 0;
        for (unsigned i = 0; i < 16; i++) {
            const bool on = shell(i) || s.format[i] != GXB_NV_OFF;
            set_n<0x1760>(i, shell(i) ? GXB_NV_S16X4 | 8u << 8 : on ? s.format[i] | s.stride << 8 : (uint32_t)GXB_NV_OFF);
            if (on) made.vb_slot[made.vb_n++] = (uint8_t)i;
        }
    }
    for (unsigned k = 0; k < made.vb_n; k++) {
        const unsigned i = made.vb_slot[k];
        set_n<0x1720>(i, shell(i) ? s.shell : base + s.offset[i]);
    }
}

/* ---- everything a draw needs, worked out ---- */

void read_ztexture() {
    const uint32_t f4 = hw.bp[0xF4], f5 = hw.bp[0xF5], op = bits(f5, 2, 2);
    float z = -1;
    if (op) {
        bool constant = false;
        /* the texture is the last stage's. The game has one use: a 4x4 texture of one depth, to clear with a quad */
        const unsigned last = bits(hw.bp[0], 10, 4), map = hw.bp[0x28 + last / 2] >> (last & 1 ? 12 : 0) & 7;
        const uint32_t size = hw.bp[map_reg(0x88, map)];
        const uint32_t* const w = (const uint32_t*)hw.image[map];
        if (op == GX_ZT_REPLACE && (f5 & 3) == 2 && (size & 0xFFFFFF) == (3u | 3u << 10 | 6u << 20) && w && !((uintptr_t)w & 3)) {
            constant = (w[0] & 0xFFFF) == w[0] >> 16 && (w[8] & 0xFFFF) == w[8] >> 16;
            for (unsigned i = 1; i < 8; i++) constant &= w[i] == w[0] && w[8 + i] == w[8];
            /* 16 pairs of (unused, high), then 16 of (middle, low). JFWDisplay has them as words, MR::clearZBuffer as bytes, so
             * high is on one side or the other; unused is 0 in both */
            z = (float)((((w[0] | w[0] >> 8) & 0xFF) << 16 | (w[8] & 0xFFFF)) + (f4 & 0xFFFFFF)) * (1.0f / 16777215.0f);
        }
        if (!constant) z = -1, note(N_ztexture, op, f5 & 3, f4);
    }
    if (z != made.ztex) made.ztex = z, hw.dirty |= D_VIEW | D_FOG;
}

/* Works out what changed and sends what doesn't depend on the pass. False: there is nothing to draw with. */
bool resolve(const Source& s) {
    bool passes = false;          /* the vertex programs' keys have to be made again */
    if (!made.valid) {
        memset(&made.vs, 0, sizeof made.vs);
        made.valid = true;
        made.ztex = -1;
        passes = true;
    }
    uint8_t fraction[9] = {};
    if (s.tex_frac) memcpy(fraction, s.tex_frac, 8);
    if (s.attrs != made.attrs || s.pos_frac != made.pos_frac || memcmp(fraction, made.tex_frac, 8)) {
        made.attrs = s.attrs;
        made.pos_frac = s.pos_frac;
        memcpy(made.tex_frac, fraction, 8);
        hw.dirty |= D_TEXGEN;
        made.k_dirty = passes = true;
    }
    if ((s.shell != 0) != made.vs.shell) made.vs.shell = s.shell != 0, passes = true;
    if (s.shell) put_rows(VPC_SHELL, 1, [&] { vp_put_shell(rows, s.shell_length); });
    made.slots = s.slots;
    if (hw.dirty & (D_TEV | D_REG | D_RASTER | D_FOG | D_ZTEX)) made.words_dirty = true;

    if (hw.dirty & (D_ZTEX | D_TEX)) read_ztexture();        /* D_TEX: its texture may have changed */
    if (hw.dirty & D_FOG) {
        const bool on = bits(hw.bp[0xF1], 21, 3) != 0;
        if (on != made.fog_on) made.fog_on = on, hw.dirty |= D_TEV;
        passes = true;            /* its curve and range adjustment are in the key */
    }
    if (hw.dirty & D_REG && classes_changed()) hw.dirty |= D_TEV;
    if (hw.dirty & (D_TEXMTX | D_TEXGEN) && made.three) hw.dirty |= D_TEV;       /* constant_coordinate() */

    bool textures = hw.dirty & D_TEX && hw.tex_dirty & made.maps;
    if (textures && program && !(hw.dirty & D_TEV)) {
        /* only other pictures: the program depends on three things of a texture, so mostly it stays */
        made.words_dirty = true;
        textures = false;
        const uint32_t changed_maps = hw.tex_dirty;
        for (unsigned m = 0; m < 8; m++) {
            if (!(made.maps >> m & changed_maps >> made.source[m] & 1)) continue;
            const Texture was = made.tex[m];
            resolve_texture(m), hw.tex_dirty &= (uint8_t)~(1u << made.source[m]);
            textures |= was.ok != made.tex[m].ok || was.blue != made.tex[m].blue || was.offsets != made.tex[m].offsets;
        }
    }
    if (hw.dirty & D_TEV || textures || !program) {
        made.words_dirty = true;
        const tev::Program* const old = program;
        read_tev();
        const uint32_t changed_maps = hw.tex_dirty;
        for (unsigned m = 0; m < 8; m++) {
            /* A split one every time: its registers' bit may have been taken by a draw without it */
            const bool other = made.source[m] != m || made.tex[m].source != m;
            if (made.maps >> m & 1 && (changed_maps >> m & 1 || other || made.tex[m].role != (made.ind_maps >> m & 1)))
                resolve_texture(m), hw.tex_dirty &= (uint8_t)~(1u << made.source[m]);
        }
        apply_textures();
        program = find_program();
        if (!program) return false;
#ifdef GXB_DEVELOPER
        tell_state(*program);
#endif
        if (program != old || hw.dirty & D_TEV) passes = true;
    }
    if (hw.dirty & D_TEXGEN) {
        hw.tex_rows = 0;
        for (unsigned n = 0; n < 8; n++) {
            read_texgen(n);
            if (tex_matrix(n) != IDENTITY) hw.tex_rows |= 7ull << tex_matrix(n);
        }
        made.units_dirty = passes = true;
    } else if (hw.dirty & D_TEXMTX) {        /* the program only knows what a post matrix does to q */
        for (unsigned n = 0; n < 8; n++) {
            VpGenState& g = made.vs.gen[n];
            if (!g.has_post) continue;
            const auto q = vp_post_q(post_matrix(n));
            if (q != g.post_q) g.post_q = q, passes = true;
        }
        made.units_dirty = true;
    }
    if (hw.dirty & D_CHAN) read_channels(), passes = true;
    if (hw.dirty & (0xFFu * D_LIGHT)) {
        const uint8_t a = made.vs.ang_one, k = made.vs.dist_one;
        for (unsigned n = 0; n < 8; n++)
            if (hw.dirty & D_LIGHT << n) put_light(n);
        if (a != made.vs.ang_one || k != made.vs.dist_one) passes = true;
    }
    if (hw.dirty & D_COLOR)
        put_rows(VPC_CHAN, 4, [] {
            for (unsigned c = 0; c < 2; c++)
                for (unsigned amb = 0; amb < 2; amb++) {
                    const uint32_t v = swap32(hw.xf[(amb ? 0x0A : 0x0C) + c]);        /* red first in memory */
                    vp_put_color(rows, (int)(VPC_CHAN + c * 2 + amb), (const uint8_t*)&v);
                }
        });
    if (made.k_dirty) put_rows(VPC_K, 1, [] { vp_put_k(rows, made.pos_frac, 1); }), made.k_dirty = false;
    if (hw.dirty & (D_VIEW | D_FOG)) {
        float far;
        put_view(&far);
        if (made.fog_on) {
            const Fog& f = hw_fog_now();
            put_rows(VPC_FOG, 3, [&] {
                made.fog_flat = vp_put_fog(rows, f.type, f.start, f.end, f.near, f.far, hw.target.zmax, far);
            });
        }
        if (made.ztex >= 0) put_constant_depth(made.ztex * hw.target.zmax);
        passes = true;
    }
    if (hw.pos_changed | hw.nrm_changed) {
        /* a slot's source is the row its matrix starts at */
        for (uint8_t& src : hw.slot_src)
            if (src < 0xFE && ((uint32_t)(hw.pos_changed >> src) | hw.nrm_changed >> (src & 31)) & 7) src = 0xFF;
        hw.pos_changed = 0, hw.nrm_changed = 0;
    }
    if (s.attrs & GXB_GX_PNMTXIDX) {
        for (unsigned i = 0; i < SLOTS; i++)
            if (s.slots >> i & 1) put_slot(i, i < 10 ? i * 3 : 0xFE);
    } else {
        put_slot(0, hw.mtx_index[0] & 63);
    }
    if (passes) resolve_vp(), made.units_dirty = true;
    if (hw.dirty & D_RASTER) send_raster();
    hw.dirty = hw.tex_dirty ? D_TEX : 0;
    return !made.scissor_empty;
}

} /* namespace */

/* Each side of the picture as a plane, brought into the space of the vertices: then it doesn't matter what the matrix does to the
 * sphere. Only the four sides and what is behind the camera. Depth beyond near and far still draws here, it is only clamped. */
bool draw_outside(const float c[3], float radius, unsigned row) {
    if (hw.xf[5] & 1) return false;       /* GX_CLIP_DISABLE */
    const float* const m = xfm(XF_MTX + row * 4);
    const uint32_t* const x = hw.xf + 0x20;
    const float w = x[6] ? 0.0f : -1.0f;      /* w is -z, or 1 */
    const float px = as_float(x[0]), ox = as_float(x[1]), py = as_float(x[2]), oy = as_float(x[3]);
    /* the center where the camera sees it */
    const float X = m[0] * c[0] + m[1] * c[1] + m[2] * c[2] + m[3];
    const float Y = m[4] * c[0] + m[5] * c[1] + m[6] * c[2] + m[7];
    const float Z = m[8] * c[0] + m[9] * c[1] + m[10] * c[2] + m[11];
    const float rr = radius * radius * 1.001f;                      /* what rounding could take away */
    /* a * axis + b * Z + d is negative outside; axis is X or Y, r its row of the matrix */
    const auto out = [&](const float* r, float at, float a, float b, float d) {
        const float s = a * at + b * Z + d;
        if (!(s < 0)) return false;
        const float i = a * r[0] + b * m[8], j = a * r[1] + b * m[9], k = a * r[2] + b * m[10];
        return s * s > rr * (i * i + j * j + k * k);
    };
    if (w != 0) return out(m, X, px, ox + w, 0) || out(m, X, -px, w - ox, 0) || out(m + 4, Y, py, oy + w, 0) ||
                       out(m + 4, Y, -py, w - oy, 0) || out(m, X, 0, w, 0);
    return out(m, X, px, 0, 1 + ox) || out(m, X, -px, 0, 1 - ox) || out(m + 4, Y, py, 0, 1 + oy) || out(m + 4, Y, -py, 0, 1 - oy);
}

bool draw_ready() {
    if (!hw.drv || !tev_cache.ready()) {
        note(hw.drv ? N_no_caches : N_no_driver);
        return false;
    }
    return true;
}

namespace {

void draw_part(const Source& s, Part part, bool last) {
    if (plane.part != part || plane.last != last) plane.part = part, plane.last = last, hw.dirty |= D_TEV;
    if (!made.setup_done) setup(), made.setup_done = true;
    if (!resolve(s)) {
        gx_stats.dropped++;
        return done();
    }
    gx_stats.draws++;
    gx_stats.vertices += s.count;
    reading(s.gpu);
    if (s.shell) reading(s.shell);
    for (unsigned m = 0; m < 8; m++)
        if (made.maps >> m & 1 && made.tex[m].ok) reading(made.tex[m].offset);
    uint32_t first;
    send_vertices(s, &first);
    const Prim& p = prim_of(s.prim);
    const unsigned passes = program->npasses;
    if (s.words) {
        for (unsigned i = 0; i < passes; i++) {
            send_pass(i);
            if (pending.count) push_pending();
            push_words(s.words, s.nwords);
        }
        if (program->overlap) note(N_tev_overlap, s.nwords, made.state_hash);
    } else {
        const uint32_t n = p.each ? s.count / p.each : s.count - p.first + 1;     /* primitives */
        if (passes > 1 && program->overlap && n > 1 && n <= 16) {
            if (pending.count) push_pending();     /* send_pass() does it only if the first pass changes something */
            /* the passes of one primitive before the next one, as GX blends */
            for (uint32_t k = 0; k < n; k++)
                for (unsigned i = 0; i < passes; i++) send_pass(i), push_one(p, first, k);
        } else {
            if (passes > 1 && program->overlap && n > 1) note(N_tev_overlap, s.count, made.state_hash);
            for (unsigned i = 0; i < passes; i++) {
                send_pass(i);
                const uint32_t count = p.each ? n * p.each : s.count;
                if (passes == 1 && pending.count && p.each && pending.prim == p.nv && pending.first + pending.count == first) {
                    pending.count += count;
                    gx_stats.joined++;
                } else {
                    if (pending.count) push_pending();
                    pending = Pending{p.nv, first, count};
                }
                if (passes > 1) push_pending();
            }
        }
    }
    made.units_dirty = made.words_dirty = false;
    done();
}

struct Parts {
    unsigned n;
    Part part[3];
    void add(Part p) { part[n++] = p; }
};
Parts parts_of_draw() {
    Parts p = {};
    if (hw.away || !stores_alpha()) return p.add(PART_ALL), p;
    if (plane.use != GXB_STENCIL_OFF) {
        plane.marks |= plane.use == GXB_STENCIL_MARK && (!constant_alpha() || alpha_value());
        return p.add(PART_COLOR), p;
    }
    if (!constant_alpha()) return plane.zero = false, p.add(PART_ALL), p;
    const uint32_t depth = hw.bp[0x40];
    const uint8_t value = alpha_value();
    const bool deep = depth & 1 && bits(depth, 4, 1), color = bits(hw.bp[0x41], 3, 1) || deep || (plane.marks && !value);
    const bool color_first = color && reads_alpha();
    if (color_first || (color && !value && plane.zero)) p.add(PART_COLOR);
    if (value) {
        plane.zero = false;
        if (!alpha_tested()) p.add(PART_VALUE);
        else if (p.add(PART_ONES), value != 255) p.add(PART_SCALE);
    } else if (!plane.zero) {
        p.add(PART_ZERO);
    }
    if (color && p.part[0] != PART_COLOR) p.add(PART_COLOR);
    return p;
}

} /* namespace */

void draw(const Source& s) {
    if (!draw_ready()) return;
    if (!s.words) {
        if (s.count < prim_of(s.prim).first) return;       /* GX draws nothing either */
        if (s.prim >= GX_LINES) look_at_offsets(s.prim);
    }
    const Parts parts = parts_of_draw();
    gx_stats.alpha_draws += parts.n > 1 ? parts.n - 1 : 0;
    /* Where its own primitives lie over each other, one that reads alpha has to find what the one before left. If that is 0, and
     * then nothing is added any more, it is enough to let only the first one through. */
    const unsigned each = s.words ? 0 : prim_of(s.prim).each;
    const uint32_t mode = hw.bp[0x41], to = bits(mode, 5, 3);
    if (parts.n == 2 && parts.part[0] == PART_COLOR && parts.part[1] == PART_ZERO && !plane.marks && bits(mode, 8, 3) == GX_BL_DSTALPHA &&
        (to == GX_BL_ONE || to == GX_BL_INVDSTALPHA) && (s.words || s.count > (each ? each : 1))) {
        plane.once = true, hw.dirty |= D_TEV;
        draw_part(s, PART_COLOR, false), draw_part(s, PART_ZERO, true);
        plane.once = false, hw.dirty |= D_TEV;
        return;
    }
    if (parts.n > 1 && (reads_alpha() || parts.part[1] == PART_SCALE)) {
        if (each && s.count / each > 1 && s.count / each <= 128) {
            Source one = s;
            one.count = each;
            for (uint32_t i = 0; i < s.count / each; i++, one.gpu += each * s.stride)
                for (unsigned k = 0; k < parts.n; k++) draw_part(one, parts.part[k], k + 1 == parts.n);
            return;
        }
        if (s.words || s.count / (each ? each : 1) > 1) note(N_dst_alpha, s.words ? s.nwords : s.count, hw.bp[0x41]);
    }
    for (unsigned k = 0; k < parts.n; k++) draw_part(s, parts.part[k], k + 1 == parts.n);
}

void draw_flush() {
    if (!pending.count || !hw.drv) return;
    push_pending();
    done();
}

/* The GPU fetches vertices by lines of memory and keeps them. When it runs into the last words in the middle of a picture, it has
 * fetched the end of the last vertices, and with it memory where the next ones aren't written yet. It would draw those from what it
 * kept: on the console single corners were somewhere else, wherever a count had made Direct3D start the GPU, and with either of these
 * two they weren't (G17). The break is enough, for any memory: what the GPU fetched before a start is forgotten before the first shape
 * that is set up after it, and what it fetches later was written before the next start. The end of a picture is a start too. The gap
 * is for the ring only, in case the chip should fetch farther ahead than the break reaches. */
uint8_t gx_ring_guard = RING_BREAK | RING_GAP;
void gx_kicked() {
    if (gx_ring_guard & RING_BREAK) ring.moved = true;
    if (gx_ring_guard & RING_GAP) ring.apart = true;
}

uint32_t draw_fence() {
    const uint32_t f = hw.drv->fence();
    reads.fence[reads.now++ % KEPT] = f;
    return f;
}

bool gx_passed(uint32_t fence) { return !hw.drv || hw.drv->passed(fence); }

void gx_data_written() {
    if (hw.drv && hw.drv->data_written) hw.drv->data_written();
}

LetGo gx_let_go(const void* start, uint32_t bytes, uint32_t gpu, uint32_t* fence) {
    if (hw.inside) return LET_GO_BUSY;
    uint32_t last = 0;
    for (unsigned i = changed.n; i--;)
        if (changed.list[i].gpu - gpu < bytes) {
            const Changed c = changed.list[i];
            changed.list[i] = changed.list[--changed.n];
            /* the place of its second form is free now, too */
            for (uint32_t r = c.at >> REGION; c.second && r <= (c.at + c.bytes - 1) >> REGION && r < REGIONS; r++)
                if (reads.used[r] > last) last = reads.used[r];
        }
    if (!hw.drv || !reads.now || !bytes) return LET_GO_FREE;
    for (uint32_t r = gpu >> REGION; r <= (gpu + bytes - 1) >> REGION && r < REGIONS; r++)
        if (reads.used[r] > last) last = reads.used[r];
    hw_let_go((uintptr_t)start, bytes);
    if (hw.drv->let_go) hw.drv->let_go(start, bytes);
    if (tev_cache.ready()) {
        const auto names = [&](Entry* e) { if ((uintptr_t)e->name - (uintptr_t)start < bytes) e->name = nullptr; };
        tev_cache.each(names);
        vp_cache.each(names);
    }
    if (!last) return LET_GO_FREE;
    if (last == reads.now) {              /* read by what no fence covers yet, or by the draw that still waits to be joined */
        draw_flush();
        draw_fence();
    }
    /* The GPU's own caches go by address, and something else will lie there */
    gx_state_lost();
    ring.moved = true;
    const uint32_t oldest = reads.now > KEPT ? reads.now - KEPT : 1;
    *fence = reads.fence[(last > oldest ? last : oldest) % KEPT];
    return hw.drv->passed(*fence) ? LET_GO_FREE : LET_GO_WAIT;
}

void clear(uint32_t what, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t argb, uint32_t depth) {
    draw_flush();
    method(0x1D98, x | (x + w - 1) << 16);
    method(0x1D9C, y | (y + h - 1) << 16);
    if (what & 3) method(0x1D8C, depth);
    if (what & 0xF0) method(0x1D90, argb);
    method(0x1D94, what);
    method(0x0110, 0);                          /* WAIT_FOR_IDLE: drawing over a clear still running loses pixels */
    done();
}

extern "C" void gxb_fill(const GxbFill* list, unsigned count) {
    if (!count || !hw.drv || hw.away || hw.inside) return;
    draw_flush();
    for (; count; --count, ++list) {
        method(0x1D98, (uint32_t)list->x | (uint32_t)(list->x + list->w - 1) << 16);
        method(0x1D9C, (uint32_t)list->y | (uint32_t)(list->y + list->h - 1) << 16);
        method(0x1D90, list->rgb);
        method(0x1D94, 0x70);
    }
    method(0x0110, 0);                          /* as in clear() */
    done();
}

void draw_clear_alpha(uint8_t value) {
    if (!value && plane.zero) return;
    plane.zero = !value;
    clear(0x80, 0, 0, hw.target.width, hw.target.height, (uint32_t)value << 24, 0);
}

bool draw_stencil(uint8_t use) {
    plane.use = use;
    hw.dirty |= D_TEV;
    return plane.marks;
}
void draw_stencil_clean() { plane.marks = false, hw.dirty |= D_TEV; }
void draw_shown() { plane.zero = false; }

void draw_clear(const Copy& c, uint32_t rgba, uint32_t depth) {
    /* GX clears what the update switches let it write */
    const uint32_t mode = hw.bp[0x41];
    uint32_t what = 0;
    if (bits(mode, 3, 1)) what |= 0x70;
    if (bits(mode, 4, 1)) what |= 0x80;
    if (bits(hw.bp[0x40], 4, 1)) what |= 3;     /* depth, and stencil with it: GX has none */
    if (!what || !hw.drv || !c.w || !c.h) return;
    const bool whole = c.w + 0.5f >= 640 * hw.target.sx && c.h + 0.5f >= 456 * hw.target.sy;      /* the game's picture */
    if (what & 0x80) plane.zero = whole && !(rgba & 0xFF);
    if (what & 3 && whole) draw_stencil_clean();
    clear(what, c.x, c.y, c.w, c.h, rgba >> 8 | rgba << 24, hw.target.zmax > 65535.0f ? depth << 8 : depth >> 8);
}

void gx_state_lost() {
    memset(known, 0, sizeof known);
    memset(stale, 0xFF, sizeof stale);
    memset(made.loaded, 0, sizeof made.loaded);
    made.start = ~0u;
    made.setup_done = made.vb_valid = false;
    made.words_dirty = true;
    hw.dirty |= D_RASTER;
}

void gx_constants_lost(unsigned row, unsigned n) {
    for (; n-- && row < 192; row++) now_stale(row);
}

void draw_palettes() {
    if (!hw.drv || !hw.drv->ring || hw.drv->ring_size < 2 * kPaletteBytes) return;
    uint32_t* const to = (uint32_t*)(hw.drv->ring + hw.drv->ring_size - kPaletteBytes);
    for (uint32_t i = 0; i < 256; i++) to[i] = (i & 15) * 0x111111 | (i >> 4) * 0x11000000;     /* GXB_TEX_PALETTE_IA4 */
    for (uint32_t i = 0; i < 256; i++) to[256 + i] = (i & 15) * 0x11111111;
    for (uint32_t i = 0; i < 256; i++) to[512 + i] = (i >> 4) * 0x11111111;
}

void draw_reset() {
    pending.count = 0;
    out = Push{};
    out.next = 1;
    memset(&ring, 0, sizeof ring);
    memset(&reads, 0, sizeof reads);
    reads.now = 1;
    memset(rows, 0, sizeof rows);
    memset(&made, 0, sizeof made);
    memset(&plane, 0, sizeof plane);
    program = nullptr;
    gx_state_lost();
}

bool draw_setup(uint8_t* mem, uint32_t size) {
    changed.n = 0;
    const uint32_t skip = (uint32_t)(-(uintptr_t)mem & 15);
    if (!mem || size < (uint32_t)kFifoUsed + skip) return false;
    mem += skip;
    work = (VpWork*)mem;
    mem += sizeof(VpWork);
    static_assert(sizeof(VpWork) <= kWork, "kWork");
    list.init(mem, kListSize);
    mem += kListSize;
    tev_cache.init(mem, kTevCache - 16, tev_evicted);
    vp_cache.init(mem + kTevCache - 16, kVpCache, vp_evicted);
    early.on = false;
    list_stage = 1, list_news = false;
    tev_cache.stage(1), vp_cache.stage(1);
    return true;
}

/* ---- programs made while a stage loads ---- */

void* gx_list(uint32_t* bytes) {
    *bytes = list.block() ? list.size() : 0;
    return list.block();
}
uint32_t gx_list_taken() { return list.taken(); }
void gx_list_seal() { list.seal(), list_news = false; }

bool gx_list_note() {
    if (!list.block()) return false;
    tev_cache.each([](Entry* e) { list_note(e); });
    vp_cache.each([](Entry* e) { list_note(e); });
    return list_news;
}

bool gx_list_stage(uint32_t name) {
    if (!list.block()) return false;
    const bool news = gx_list_note();
    if (!++list_stage) list_stage = 1;
    tev_cache.stage(list_stage), vp_cache.stage(list_stage);
    list.stage(name);
    early = {tev_cache.clock(), vp_cache.clock(), true};
    return news;
}

bool gx_list_make(unsigned most) {
    if (!early.on || !hw.drv || !list.block()) return false;
    draw_flush();
    /* find_program() works on the state of the last draw */
    const tev::State raw = made.raw;
    const uint32_t hash = made.state_hash;
    const Stats stats = gx_stats;                        /* what drawing itself found and missed */
    bool tev = false;
    tev_cache.stage(0), vp_cache.stage(0);
    while (most) {
        const ShaderList::Record* const r = list.next();
        if (!r) {
            early.on = false;
            break;
        }
        if (r->kind == K_VP) {
            VpKey key;
            if (r->key_size != sizeof key) continue;
            memcpy(&key, r->key(), sizeof key);
            if (!vp_key_ok(key) || !vp_cache.room_since(early.vp_clock)) continue;
            const uint32_t at = vp_hash(key);
            if (vp_cache.find(at, &key, sizeof key, K_VP)) continue;
            /* long ones, with many lights, can cost a hundred times a usual one: then no more in this picture */
            const uint32_t n = ((const VpProgram*)make_vp(key, at)->data())->n, more = n * n / 1024;
            most = more < most ? most - more : 1;
        } else if (r->kind == K_ALIAS) {
            if (r->key_size > sizeof made.raw || !tev_cache.room_since(early.tev_clock)) continue;
            memset(&made.raw, 0, sizeof made.raw);
            memcpy(&made.raw, r->key(), r->key_size);
            if (made.raw.nstages > tev::kMaxStages || tev::state_size(made.raw) != r->key_size) continue;
            const uint32_t misses = gx_stats.tev_misses;
            tev = true;
            find_program();
            if (gx_stats.tev_misses == misses) continue;
        } else {
            continue;
        }
        gx_stats.made_early++;
        most--;
    }
    made.raw = raw, made.state_hash = hash;
    if (tev && program) program = find_program();        /* the cache may have moved it */
    gx_stats.tev_hits = stats.tev_hits, gx_stats.tev_misses = stats.tev_misses;
    tev_cache.stage(list_stage), vp_cache.stage(list_stage);
    return early.on;
}

void gx_set_census(void (*line)(const char*)) { census = line; }
void gx_census_flush() {
    tev_cache.each([](Entry* e) {
        if (e->kind != K_PROGRAM) return;
        tev::State s;
        memset(&s, 0, sizeof s);
        memcpy(&s, e->key(), e->key_size);
        log_state(s, e->count, e->name);
        e->count = 0;
    });
}

/* ---- the ring ---- */

bool ring_get(uint32_t bytes, uint32_t stride, RingSpan* span) {
    const Driver& d = *hw.drv;
    const uint32_t segment = d.ring_size / SEGMENTS;
    if (bytes > d.ring_size / 2) {
        note(N_ring_too_small, bytes, d.ring_size);
        return false;
    }
    (void)stride;
    uint32_t at = ring.at;
    if (ring.apart) at = (at + RING_LINE - 1 & ~(uint32_t)(RING_LINE - 1)) + RING_LINE, ring.apart = false;
    const bool wrapped = at + bytes > d.ring_size - kPaletteBytes;
    if (wrapped) at = 0;
    const unsigned from = at / segment, to = (at + bytes - 1) / segment;
    unsigned mine = 0;            /* the segments of this draw, which isn't pushed yet */
    for (unsigned i = from; i <= to; i++) mine |= 1u << i;
    if (const unsigned left = wrapped ? ring.open : ring.open & ~mine) {
        /* everything that reads the segments left behind has been drawn */
        draw_flush();
        const uint32_t f = draw_fence();
        for (unsigned i = 0; i < SEGMENTS; i++)
            if (left >> i & 1) ring.fence[i] = f;
        ring.waiting |= (uint8_t)left;
        ring.open &= (uint8_t)~left;
    }
    for (unsigned i = from; i <= to; i++) {
        if (ring.open >> i & 1) continue;
        if (ring.waiting >> i & 1 && !d.passed(ring.fence[i])) {
            gx_stats.ring_waits++;
            hw.inside = true;
            d.wait(ring.fence[i]);
            hw.inside = false;
        }
        ring.waiting &= (uint8_t)~(1u << i);
        ring.open |= (uint8_t)(1u << i);
        ring.moved = true;
    }
    ring.at = at + bytes;
    gx_stats.ring_bytes += bytes;
    span->cpu = d.ring + at;
    span->gpu = d.ring_gpu + at;
    return true;
}

} /* namespace gx */
} /* namespace gxb */

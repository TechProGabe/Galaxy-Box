/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Commands and vertices: display lists, raw FIFO writes and GXPosition.. calls all end here.
 *
 * Streams are big-endian: that is how the GX chip reads them, and how the game's own GD code writes them. Arrays
 * (GXSetArray) are memory the game filled with floats and shorts, so they are little-endian here.
 *
 * Vertices go straight to the ring as floats, in the order GX sends them: the ring is write-combined memory, which
 * is fast only when written forwards. The common calls (GXPosition3f32, GXColor4u8, GXTexCoord2f32, ...) check one
 * byte that says what the vertex expects next and store; everything else is collected byte by byte. */
#include "hw.h"

namespace gxb {
namespace gx {

Recorder rec;

namespace {

/* ---- the vertex format, worked out ---- */

enum Kind : uint8_t { K_SLOT, K_TEXMTX, K_POS, K_NRM, K_COLOR, K_TEX };
enum Sig : uint8_t { S_NONE, S_POS3F, S_POS2F, S_POS3S, S_NRM3F, S_COLOR, S_TEX2F, S_TEX2S, S_OPEN };

struct Step {                     /* one attribute of a vertex */
    Kind kind;
    uint8_t type;                 /* GXCompType */
    uint8_t comps;                /* read */
    uint8_t mode;                 /* GXAttrType */
    uint8_t bytes;                /* in the stream */
    uint8_t out;                  /* offset in the ring's vertex */
    uint8_t array;                /* for indexed ones */
    uint8_t skip;                 /* offset inside the array's element: NBT with three indices */
    Sig sig;                      /* which call can store it directly */
    uint8_t n;                    /* K_TEXMTX: the coordinate */
    float scale;
};

struct Plan {
    uint32_t key[5];
    bool valid, usable;
    uint8_t nsteps;
    uint32_t bytes;               /* of a vertex in the stream */
    Step step[22];
    Layout layout;
} plan;

float fraction(unsigned bits_) { return as_float((127u - bits_) << 23); }   /* 2^-n */

const uint8_t kSize[8] = {1, 1, 2, 2, 4, 0, 0, 0};                /* GXCompType */
const uint8_t kColorSize[8] = {2, 3, 4, 2, 3, 4, 0, 0};

void add_step(Kind kind, unsigned mode, unsigned type, unsigned comps, unsigned frac, unsigned array, unsigned slot,
              unsigned nv, unsigned nv_bytes, unsigned skip = 0) {
    Step& s = plan.step[plan.nsteps++];
    s = Step{};
    s.kind = kind;
    s.type = (uint8_t)type;
    s.comps = (uint8_t)comps;
    s.mode = (uint8_t)mode;
    s.array = (uint8_t)array;
    s.skip = (uint8_t)skip;
    s.scale = fraction(frac);
    s.bytes = (uint8_t)(mode == GX_INDEX8 ? 1 : mode == GX_INDEX16 ? 2 : kind == K_COLOR ? kColorSize[type] : kSize[type] * comps);
    if (!s.bytes) plan.usable = false;
    s.out = plan.layout.stride;
    for (unsigned at = 0; nv_bytes > at; at += nv == GXB_NV_F32X3 && kind == K_NRM ? 12 : nv_bytes) {
        plan.layout.format[slot] = (uint8_t)nv;
        plan.layout.offset[slot] = (uint8_t)(plan.layout.stride + at);
        slot = slot == GXB_SLOT_NRM ? GXB_SLOT_BINRM : slot + 1;  /* the other two of an NBT set */
    }
    plan.layout.stride = (uint8_t)(plan.layout.stride + nv_bytes);
    plan.bytes += s.bytes;
    if (mode != GX_DIRECT) return;
    if (kind == K_POS) s.sig = type == GX_F32 ? (comps == 3 ? S_POS3F : S_POS2F) : type == GX_S16 && comps == 3 ? S_POS3S : S_NONE;
    if (kind == K_NRM && type == GX_F32 && comps == 3) s.sig = S_NRM3F;
    if (kind == K_COLOR && type == GX_RGBA8) s.sig = S_COLOR;
    if (kind == K_TEX && comps == 2) s.sig = type == GX_F32 ? S_TEX2F : type == GX_S16 ? S_TEX2S : S_NONE;
}

void make_plan(unsigned f) {
    const uint32_t lo = hw.vcd[0], hi = hw.vcd[1], a = hw.vat[f][0], b = hw.vat[f][1], c = hw.vat[f][2];
    const uint32_t key[5] = {lo, hi, a, b, c};
    if (plan.valid && !memcmp(key, plan.key, sizeof key)) return;
    memcpy(plan.key, key, sizeof key);
    plan.valid = plan.usable = true;
    plan.nsteps = 0;
    plan.bytes = 0;
    Layout& l = plan.layout;
    memset(l.format, GXB_NV_OFF, sizeof l.format);
    memset(l.offset, 0, sizeof l.offset);
    l.stride = 0;
    l.attrs = 0;

    const bool slots = lo & 1, dequant = a >> 30 & 1;
    if (slots) add_step(K_SLOT, GX_DIRECT, GX_U8, 1, 0, 0, 0, 0, 0), l.attrs |= GXB_GX_PNMTXIDX;
    for (unsigned i = 0; i < 8; i++)
        if (lo >> (1 + i) & 1) {
            add_step(K_TEXMTX, GX_DIRECT, GX_U8, 1, 0, 0, 0, 0, 0);
            plan.step[plan.nsteps - 1].n = (uint8_t)i;
            l.attrs |= 1u << (GX_VA_TEX0MTXIDX + i);
        }
    /* bytes and shorts have a fraction; the switch is for bytes, and the SDK leaves it on */
    const auto frac = [&](unsigned type, unsigned n) { return type == GX_F32 || (type < GX_U16 && !dequant) ? 0u : n; };

    if (const unsigned mode = bits(lo, 9, 2)) {
        const unsigned type = bits(a, 1, 3);
        add_step(K_POS, mode, type, 2 + (a & 1), frac(type, bits(a, 4, 5)), 0, GXB_SLOT_POS, slots ? GXB_NV_F32X4 : GXB_NV_F32X3,
                 slots ? 16 : 12);
        l.attrs |= GXB_GX_POS;
    } else {
        plan.usable = false;
    }
    if (const unsigned mode = bits(lo, 11, 2)) {
        const unsigned type = bits(a, 10, 3), nbt = bits(a, 9, 1);
        const unsigned scale = type == GX_S8 ? 6 : type == GX_S16 ? 14 : 0;
        if (type != GX_S8 && type != GX_S16 && type != GX_F32) plan.usable = false;
        if (nbt && bits(a, 31, 1) && mode != GX_DIRECT) {
            const uint8_t slot[3] = {GXB_SLOT_NRM, GXB_SLOT_BINRM, GXB_SLOT_TAN};
            for (unsigned i = 0; i < 3; i++) add_step(K_NRM, mode, type, 3, scale, 1, slot[i], GXB_NV_F32X3, 12, i * 3 * kSize[type]);
        } else {
            add_step(K_NRM, mode, type, nbt ? 9 : 3, scale, 1, GXB_SLOT_NRM, GXB_NV_F32X3, nbt ? 36 : 12);
        }
        l.attrs |= nbt ? GXB_GX_NBT : GXB_GX_NRM;
    }
    for (unsigned i = 0; i < 2; i++)
        if (const unsigned mode = bits(lo, 13 + i * 2, 2)) {
            add_step(K_COLOR, mode, bits(a, 14 + i * 4, 3), 1, 0, 2 + i, GXB_SLOT_COL0 + i, GXB_NV_RGBA8, 4);
            l.attrs |= GXB_GX_CLR(i);
        }
    for (unsigned i = 0; i < 8; i++)
        if (const unsigned mode = bits(hi, i * 2, 2)) {
            /* count 1, type 3, fraction 5: coordinate 0 in A, 1 to 3 in B, 4 across B and C, 5 to 7 in C */
            uint32_t v = i == 0 ? a >> 21 : i < 4 ? b >> (i - 1) * 9 : i == 4 ? (b >> 27 & 15) | c << 4 : c >> ((i - 5) * 9 + 5);
            const unsigned type = bits(v, 1, 3);
            add_step(K_TEX, mode, type, 1 + (v & 1), frac(type, bits(v, 4, 5)), 4 + i, GXB_SLOT_TEX(i), GXB_NV_F32X2, 8);
            l.attrs |= GXB_GX_TEX(i);
        }
    if (!plan.usable) note(N_bad_vertex, lo, a, hi, b);
}

/* ---- the vertex being written ---- */

struct Writer {
    Sig sig;                      /* what the next typed call may store; S_NONE: go the slow way */
    bool open, drop;
    uint8_t have;                 /* bytes in stage */
    uint8_t slot;                 /* this vertex's matrix index */
    uint8_t prim;
    const Step *step, *end;
    uint8_t* out;
    uint32_t stride, left, count, gpu;
    uint16_t slots;
    uint8_t stage[36];
} w;

uint8_t sink[128];                /* vertices of draws that are dropped */

uint32_t be16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return swap32(v); }

template <bool BE> inline uint32_t number(const uint8_t* p, unsigned type, float scale) {   /* as a float's bits */
    switch (type) {
    case GX_U8: return as_word((float)p[0] * scale);
    case GX_S8: return as_word((float)(int8_t)p[0] * scale);
    case GX_U16:
    case GX_S16: {
        uint16_t v;
        if (BE) v = (uint16_t)be16(p);
        else memcpy(&v, p, 2);
        return as_word((type == GX_U16 ? (float)v : (float)(int16_t)v) * scale);
    }
    }
    uint32_t v;
    memcpy(&v, p, 4);
    return BE ? swap32(v) : v;
}

uint8_t wide(uint32_t v, unsigned n) {   /* n bits to 8, repeating them */
    v <<= 8 - n;
    return (uint8_t)(v | v >> n | (n < 4 ? v >> 2 * n : 0));
}

/* Colors: shorts are the only ones with a byte order; 24-bit ones are bytes. */
template <bool BE> uint32_t color(const uint8_t* p, unsigned type) {
    uint8_t c[4] = {0, 0, 0, 255};
    uint32_t v = 0;
    if (type == GX_RGB565 || type == GX_RGBA4) {
        if (BE) v = be16(p);
        else { uint16_t s; memcpy(&s, p, 2); v = s; }
    }
    switch (type) {
    case GX_RGB565: c[0] = wide(v >> 11, 5), c[1] = wide(v >> 5 & 63, 6), c[2] = wide(v & 31, 5); break;
    case GX_RGB8:
    case GX_RGBX8: c[0] = p[0], c[1] = p[1], c[2] = p[2]; break;
    case GX_RGBA4: c[0] = wide(v >> 12, 4), c[1] = wide(v >> 8 & 15, 4), c[2] = wide(v >> 4 & 15, 4), c[3] = wide(v & 15, 4); break;
    case GX_RGBA6:
        v = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
        c[0] = wide(v >> 18, 6), c[1] = wide(v >> 12 & 63, 6), c[2] = wide(v >> 6 & 63, 6), c[3] = wide(v & 63, 6);
        break;
    default: c[0] = p[0], c[1] = p[1], c[2] = p[2], c[3] = p[3];
    }
    memcpy(&v, c, 4);
    return v;
}

inline void put(uint8_t* out, unsigned i, uint32_t v) { memcpy(out + i * 4, &v, 4); }

inline void put_slot(uint8_t* out) {
    if (plan.layout.attrs & GXB_GX_PNMTXIDX) put(out, 3, as_word((float)w.slot));
}

template <bool BE> void store(const Step& s, const uint8_t* p, uint8_t* out) {
    const unsigned size = kSize[s.type];
    switch (s.kind) {
    case K_POS:
        put(out, 0, number<BE>(p, s.type, s.scale));
        put(out, 1, number<BE>(p + size, s.type, s.scale));
        put(out, 2, s.comps == 3 ? number<BE>(p + 2 * size, s.type, s.scale) : 0);
        put_slot(out);
        break;
    case K_NRM:
        for (unsigned i = 0; i < s.comps; i++) put(out, i, number<BE>(p + i * size, s.type, s.scale));
        break;
    case K_COLOR: put(out, 0, color<BE>(p, s.type)); break;
    case K_TEX:
        put(out, 0, number<BE>(p, s.type, s.scale));
        put(out, 1, s.comps == 2 ? number<BE>(p + size, s.type, s.scale) : 0);
        break;
    default: break;
    }
}

void set_slot(unsigned v) {
    v &= 63;
    if (v % 3 || v > 27) {
        note(N_mtx_index, v);
        v = v > 27 ? 0 : v - v % 3;
    }
    w.slot = (uint8_t)v;
    w.slots |= (uint16_t)(1u << v / 3);
}

/* One attribute from the stream */
void take(const Step& s, const uint8_t* p, uint8_t* vertex) {
    uint8_t* const out = vertex + s.out;
    if (s.mode != GX_DIRECT) {
        const uint32_t i = s.mode == GX_INDEX8 ? p[0] : be16(p);
        const uint8_t* const base = hw.array[s.array];
        if (base) return store<false>(s, base + i * hw.stride[s.array] + s.skip, out);
        note(N_no_array, s.array + GX_VA_POS);
        static const uint8_t none[36] = {};
        return store<false>(s, none, out);
    }
    if (s.kind == K_SLOT) return set_slot(p[0]);
    if (s.kind == K_TEXMTX) {
        /* the programs know only the vertex's own matrix. J3D files use nothing else (docs/mesh-format.md) */
        const unsigned v = p[0] & 63, own = w.slot;
        if (v != own && v != own + 30u) note(N_tex_mtx_index, v, own);
        return;
    }
    store<true>(s, p, out);
}

void finish() {
    w.open = false;
    w.sig = S_NONE;
    if (w.drop) return;
    Source s = {};
    s.format = plan.layout.format;
    s.offset = plan.layout.offset;
    s.stride = plan.layout.stride;
    s.attrs = plan.layout.attrs;
    s.gpu = w.gpu;
    s.slots = w.slots;
    s.prim = w.prim;
    s.count = w.count;
    draw(s);
}

inline void next() {              /* an attribute is done */
    if (++w.step == w.end) {
        w.step = plan.step;
        w.out += w.stride;
        if (!--w.left) return finish();
    }
    w.sig = w.step->sig;
}

/* ---- commands ---- */

struct Gather {                   /* a command arriving in pieces through the FIFO */
    uint8_t have, need;
    uint8_t b[5 + 16 * 4];
} gather;

/* Bytes of the command at p, 0 if n are too few to tell, ~0 for an unknown one. Draws count without vertices. */
uint32_t command_size(const uint8_t* p, uint32_t n) {
    const unsigned op = p[0];
    if (op >= 0x80) return op < 0xC0 ? 3 : ~0u;
    switch (op & 0xF8) {
    case 0x00: return op ? ~0u : 1;
    case 0x08: return 6;
    case 0x10: return n < 3 ? 0 : 5 + (be16(p + 1) + 1) * 4;
    case 0x20: case 0x28: case 0x30: case 0x38: return 5;
    case 0x40: return op == 0x40 ? 9 : ~0u;
    case 0x48: return 1;
    case 0x60: return op == 0x61 ? 5 : ~0u;
    }
    return ~0u;
}

void xf_from(const uint8_t* p, unsigned addr, unsigned n) {
    uint32_t v[16];
    while (n) {
        const unsigned part = n < 16 ? n : 16;
        for (unsigned i = 0; i < part; i++) v[i] = be32(p + i * 4);
        hw_xf(addr, v, part);
        addr += part, p += part * 4, n -= part;
    }
}

int depth;

/* One command that isn't a draw */
void command(const uint8_t* p) {
    const unsigned op = p[0];
    if (op == 0x61) return hw_bp(be32(p + 1));
    if ((op & 0xF8) == 0x08) return hw_cp(p[1], be32(p + 2));
    if ((op & 0xF8) == 0x10) return xf_from(p + 5, be16(p + 3), be16(p + 1) + 1);
    if (op >= 0x20 && op < 0x40) {   /* a matrix from an array, by index: J3D's skinning */
        const unsigned a = 12 + (op >> 3 & 3), addr = be16(p + 3) & 0xFFF, n = (be16(p + 3) >> 12) + 1;
        const uint8_t* const base = hw.array[a];
        if (!base) return note(N_no_array, a + GX_VA_POS);
        uint32_t v[16];
        memcpy(v, base + be16(p + 1) * hw.stride[a], n * 4);
        return hw_xf(addr, v, n);
    }
    if (op == 0x40) {
        if (depth) return note(N_list_nested);
        run_list(from_physical(be32(p + 1)), be32(p + 5));
    }
}

} /* namespace */

void vtx_forget() {
    plan.valid = w.open = false;
    w.sig = S_NONE;
    gather.have = gather.need = 0;
}
bool vtx_open() { return w.open; }

void vtx_abandon() {
    note(N_vertex_missing, w.left);
    gx_stats.dropped++;
    w.open = false;
    w.sig = S_NONE;
}

void vtx_begin(unsigned prim, unsigned format, unsigned count) {
    if (w.open) vtx_abandon();
    make_plan(format & 7);
    if (!count || !plan.nsteps) return;
    w.prim = (uint8_t)(prim & 0xF8);
    w.count = w.left = count;
    w.step = plan.step;
    w.end = plan.step + plan.nsteps;
    w.have = 0;
    w.slot = 0;
    w.slots = plan.layout.attrs & GXB_GX_PNMTXIDX ? 0 : 1;
    w.stride = plan.layout.stride;
    w.open = true;
    w.sig = w.step->sig;
    RingSpan span = {};
    w.drop = !plan.usable || !draw_ready() || !ring_get(count * w.stride, w.stride, &span);
    if (w.drop) {
        gx_stats.dropped++;
        w.stride = 0;
        span.cpu = sink;
    }
    w.out = span.cpu;
    w.gpu = span.gpu;
}

void run_list(const void* list, uint32_t bytes) {
    const uint8_t* p = (const uint8_t*)list;
    uint32_t left = bytes;
    if (!p) return;
    depth++;
    while (left) {
        while (left >= 5 && *p == 0x61) {      /* nearly all of a material's list */
            const uint32_t v = be32(p + 1);
            if (!hw_bp_same(v)) hw_bp(v);
            p += 5, left -= 5;
        }
        if (!left) break;
        if (!*p) {                /* padding, sometimes a whole list */
            uint32_t four;
            while (left >= 4 && (memcpy(&four, p, 4), !four)) p += 4, left -= 4;
            if (left && !*p) p++, left--;
            continue;
        }
        const uint32_t n = command_size(p, left);
        if (n == ~0u) {
            note(N_bad_opcode, *p, bytes - left);
            break;
        }
        if (!n || n > left) {
            note(N_list_short, *p, left);
            break;
        }
        if (*p < 0x80) {
            command(p);
            p += n, left -= n;
            continue;
        }
        const unsigned count = be16(p + 1);
        vtx_begin(*p & 0xF8, *p & 7, count);
        p += 3, left -= 3;
        if (!w.open) {
            if (count) break;     /* no vertex format: no way to find the next command */
            continue;
        }
        if ((uint64_t)count * plan.bytes > left) {
            note(N_list_short, 0x80, left);
            vtx_abandon();
            break;
        }
        const uint32_t used = count * plan.bytes;
        if (w.drop) p += used;    /* its format may not even be one */
        for (unsigned v = 0; v < count && !w.drop; v++) {
            for (const Step* s = plan.step; s != w.end; s++) {
                take(*s, p, w.out);
                p += s->bytes;
            }
            w.out += w.stride;
        }
        left -= used;
        finish();
    }
    depth--;
}

void rec_put(uint32_t v, unsigned bytes) {
    if (rec.p + bytes <= rec.end)
        for (unsigned i = 0; i < bytes; i++) rec.p[i] = (uint8_t)(v >> 8 * (bytes - 1 - i));
    rec.p += bytes;
}

void fifo(uint32_t v, unsigned bytes) {
    if (rec.on) return rec_put(v, bytes);
    while (bytes--) {
        const uint8_t b = (uint8_t)(v >> 8 * bytes);
        if (w.open) {
            w.stage[w.have++] = b;
            w.sig = S_NONE;       /* in the middle of an attribute */
            if (w.have < w.step->bytes) continue;
            w.have = 0;
            if (!w.drop) take(*w.step, w.stage, w.out);
            next();
            continue;
        }
        Gather& g = gather;
        if (!g.have && !b) continue;
        g.b[g.have++] = b;
        if (g.need) {             /* its size is known */
            while (bytes && g.have < g.need) g.b[g.have++] = (uint8_t)(v >> 8 * --bytes);
            if (g.have < g.need) continue;
        }
        const uint32_t n = g.need ? g.need : command_size(g.b, g.have);
        if (n == ~0u || n > sizeof g.b) {
            note(n == ~0u ? N_vertex_outside : N_bad_opcode, g.b[0], n);
            g.have = 0;
            continue;
        }
        g.need = (uint8_t)n;
        if (g.have != n) continue;
        g.have = g.need = 0;
        if (g.b[0] >= 0x80) vtx_begin(g.b[0] & 0xF8, g.b[0] & 7, be16(g.b + 1));
        else command(g.b);
    }
}

/* ---- state commands, now or into a list ---- */

void bp(uint32_t v) {
    if (!rec.on) return hw_bp(v);
    rec_put(0x61, 1);
    rec_put(v, 4);
}
void cp(unsigned reg, uint32_t v) {
    if (!rec.on) return hw_cp(reg, v);
    rec_put(0x08, 1);
    rec_put(reg, 1);
    rec_put(v, 4);
}
void xf(unsigned addr, const uint32_t* v, unsigned n) {
    if (!rec.on) return hw_xf(addr, v, n);
    rec_put(0x10, 1);
    rec_put(n - 1, 2);
    rec_put(addr, 2);
    while (n--) rec_put(*v++, 4);
}

} /* namespace gx */
} /* namespace gxb */

/* ---- the calls that stand for FIFO writes ---- */

using namespace gxb;
using namespace gxb::gx;

namespace {
inline void word(float f) { fifo(as_word(f), 4); }
inline uint32_t half(int v) { return (uint16_t)v; }
inline uint32_t byte(int v) { return (uint8_t)v; }
}

extern "C" {

void GXCmd1u8(const u8 x) { fifo(x, 1); }
void GXCmd1u16(const u16 x) { fifo(x, 2); }
void GXCmd1u32(const u32 x) { fifo((uint32_t)x, 4); }
void GXCmd1f32(const f32 x) { word(x); }

void GXPosition3f32(const f32 x, const f32 y, const f32 z) {
    if (w.sig != S_POS3F) return word(x), word(y), word(z);
    uint8_t* const o = w.out + w.step->out;
    put(o, 0, as_word(x)), put(o, 1, as_word(y)), put(o, 2, as_word(z));
    put_slot(o);
    next();
}
void GXPosition3s16(const s16 x, const s16 y, const s16 z) {
    if (w.sig != S_POS3S) return fifo(half(x), 2), fifo(half(y), 2), fifo(half(z), 2);
    uint8_t* const o = w.out + w.step->out;
    const float s = w.step->scale;
    put(o, 0, as_word((float)x * s)), put(o, 1, as_word((float)y * s)), put(o, 2, as_word((float)z * s));
    put_slot(o);
    next();
}
void GXPosition3u16(const u16 x, const u16 y, const u16 z) { fifo(x, 2), fifo(y, 2), fifo(z, 2); }
void GXPosition3u8(const u8 x, const u8 y, const u8 z) { fifo(x, 1), fifo(y, 1), fifo(z, 1); }
void GXPosition3s8(const s8 x, const s8 y, const s8 z) { fifo(byte(x), 1), fifo(byte(y), 1), fifo(byte(z), 1); }
void GXPosition2f32(const f32 x, const f32 y) {
    if (w.sig != S_POS2F) return word(x), word(y);
    uint8_t* const o = w.out + w.step->out;
    put(o, 0, as_word(x)), put(o, 1, as_word(y)), put(o, 2, 0);
    put_slot(o);
    next();
}
void GXPosition2u16(const u16 x, const u16 y) { fifo(x, 2), fifo(y, 2); }
void GXPosition2s16(const s16 x, const s16 y) { fifo(half(x), 2), fifo(half(y), 2); }
void GXPosition2u8(const u8 x, const u8 y) { fifo(x, 1), fifo(y, 1); }
void GXPosition2s8(const s8 x, const s8 y) { fifo(byte(x), 1), fifo(byte(y), 1); }
void GXPosition1x8(const u8 x) { fifo(x, 1); }

void GXNormal3f32(const f32 x, const f32 y, const f32 z) {
    if (w.sig != S_NRM3F) return word(x), word(y), word(z);
    uint8_t* const o = w.out + w.step->out;
    put(o, 0, as_word(x)), put(o, 1, as_word(y)), put(o, 2, as_word(z));
    next();
}
void GXNormal1x8(const u8 x) { fifo(x, 1); }

void GXColor4u8(const u8 r, const u8 g, const u8 b, const u8 a) {
    if (w.sig != S_COLOR) return fifo((uint32_t)r << 24 | (uint32_t)g << 16 | (uint32_t)b << 8 | a, 4);
    put(w.out + w.step->out, 0, r | (uint32_t)g << 8 | (uint32_t)b << 16 | (uint32_t)a << 24);
    next();
}
void GXColor1u32(const u32 x) {
    if (w.sig != S_COLOR) return fifo((uint32_t)x, 4);
    put(w.out + w.step->out, 0, swap32((uint32_t)x));
    next();
}

void GXTexCoord2f32(const f32 s, const f32 t) {
    if (w.sig != S_TEX2F) return word(s), word(t);
    uint8_t* const o = w.out + w.step->out;
    put(o, 0, as_word(s)), put(o, 1, as_word(t));
    next();
}
void GXTexCoord2s16(const s16 s, const s16 t) {
    if (w.sig != S_TEX2S) return fifo(half(s), 2), fifo(half(t), 2);
    uint8_t* const o = w.out + w.step->out;
    put(o, 0, as_word((float)s * w.step->scale)), put(o, 1, as_word((float)t * w.step->scale));
    next();
}
void GXTexCoord2u16(const u16 s, const u16 t) { fifo(s, 2), fifo(t, 2); }
void GXTexCoord2u8(const u8 s, const u8 t) { fifo(s, 1), fifo(t, 1); }
void GXTexCoord1x8(const u8 x) { fifo(x, 1); }

} /* extern "C" */

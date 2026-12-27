/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GX's registers, what changed in them, and the notes. */
#include "hw.h"

#include "gxb/gpu.h"

namespace gxb {
namespace gx {

Hw hw;
Stats gx_stats;
bool gx_stencil_on_fail;

} /* namespace gx */
} /* namespace gxb */

/* The log's way in for src/sdk/: src/hw/main.cpp, or src/sdk/stubs.cpp in the host build. It puts "stub: " in front. */
extern "C" void gxb_log_stub(const char* text);

namespace gxb {
namespace gx {

/* ---- notes ---- */

namespace {

struct NoteText { const char *name, *text; };
const NoteText kNotes[N_COUNT] = {
#define NOTE(name, text) {#name, text},
#include "notes.def"
#undef NOTE
};
uint32_t note_counts[N_COUNT];

/* Stubs are found by address: every call site passes its own literal. */
struct StubCount { const char* name; uint32_t count; };
StubCount stubs[48];

char* add_text(char* p, char* end, const char* s) {
    while (*s && p < end) *p++ = *s++;
    return p;
}
char* add_hex(char* p, char* end, uint32_t v) {
    p = add_text(p, end, " 0x");
    int n = 28;
    while (n > 0 && !(v >> n)) n -= 4;
    for (; n >= 0; n -= 4)
        if (p < end) *p++ = "0123456789ABCDEF"[v >> n & 15];
    return p;
}
const char* drawing = nullptr;
const char *owner = nullptr, *part = nullptr;  // gxb_draws()
GxbFindNames find_names = nullptr;             // gxb_draws_with(), with the two below. Where it is set, it replaces the names above
const void *found_of = nullptr, *found_part = nullptr;

char* add_owner(char* p, char* end) {
    const char* names[2] = {owner, part};
    if (find_names) find_names(found_of, found_part, names);
    if (names[0]) p = add_text(add_text(p, end, " in "), end, names[0]);
    if (names[1]) p = add_text(add_text(p, end, ", material "), end, names[1]);
    return p;
}

void say(const char* name, const char* text, const uint32_t* v, int n) {
    if (hw.drv && !hw.drv->log) return;
    char line[256], *p = line, *const end = line + sizeof line - 1;
    p = add_text(p, end, "gx: ");
    p = add_text(p, end, name);
    p = add_text(p, end, ": ");
    p = add_text(p, end, text);
    for (int i = 0; i < n; i++) p = add_hex(p, end, v[i]);
    if (drawing) p = add_text(add_text(p, end, " in "), end, drawing);
    p = add_owner(p, end);
    *p = 0;
    if (hw.drv) hw.drv->log(line);
    else gxb_log_stub(line);
}

bool same(const char* a, const char* b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

} /* namespace */

void note(NoteId id, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    if (note_counts[id]++) return;
    const uint32_t v[4] = {a, b, c, d};
    say(kNotes[id].name, kNotes[id].text, v, 4);
}

#ifdef GXB_DEVELOPER
void who_draws(char* to, uint32_t bytes) {
    char* const end = to + bytes - 1;
    *add_owner(drawing ? add_text(to, end, drawing) : to, end) = 0;
}

void note_bytes(const char* name, uint32_t number, const void* bytes, uint32_t n) {
    if (!hw.drv || !hw.drv->log) return;
    const uint8_t* b = (const uint8_t*)bytes;
    for (uint32_t at = 0; at < n; at += 64) {
        char line[256], *p = line, *const end = line + sizeof line - 1;
        p = add_hex(add_text(add_text(p, end, "gx: "), end, name), end, number);
        p = add_text(add_hex(p, end, at), end, ": ");
        for (uint32_t i = at; i < n && i < at + 64; i++)
            if (p + 2 <= end) *p++ = "0123456789abcdef"[b[i] >> 4], *p++ = "0123456789abcdef"[b[i] & 15];
        p = add_owner(p, end);
        *p = 0;
        hw.drv->log(line);
    }
}
#endif

void stub(const char* call, uint32_t a, uint32_t b, uint32_t c) {
    for (StubCount& s : stubs) {
        if (!s.name) {
            s.name = call;
            const uint32_t v[3] = {a, b, c};
            say(call, "not done here, see calls.def", v, 3);
        }
        if (s.name == call || same(s.name, call)) {
            s.count++;
            return;
        }
    }
}

uint32_t gx_note_count(const char* name) {
    for (int i = 0; i < N_COUNT; i++)
        if (same(kNotes[i].name, name)) return note_counts[i];
    for (const StubCount& s : stubs)
        if (s.name && same(s.name, name)) return s.count;
    return 0;
}

void gx_name(const char* name) { drawing = name; }
extern "C" void gxb_draws(const char* of, const char* what) { owner = of, part = what, find_names = nullptr; }
extern "C" void gxb_draws_with(GxbFindNames find, const void* of, const void* what) { find_names = find, found_of = of, found_part = what; }
extern "C" void gxb_draws_part(const char* what) {
    if (owner) part = what;  // without one, nobody says when the name is over
}
const char* current_name() { return drawing; }

void hw_let_go(uintptr_t start, uint32_t bytes) {
    const auto in = [&](const void* p) { return (uintptr_t)p - start < bytes; };
    if (in(drawing)) drawing = nullptr;
    if (in(owner)) owner = nullptr;
    if (in(part)) part = nullptr;
    if (in(found_of) || in(found_part)) find_names = nullptr;
    for (unsigned m = 0; m < 8; m++)
        if (in(hw.image[m])) hw.image[m] = nullptr, hw.tex_dirty |= (uint8_t)(1u << m), hw.dirty |= D_TEX;
    for (Palette& p : hw.palettes)
        if (in(p.p)) p.p = nullptr;
}

/* ---- registers ---- */

namespace {

/* What a BP register's change means for the next draw. 0: nothing here reads it. */
uint32_t bp_dirt(unsigned r) {
    if (r >= 0xC0) {
        if (r < 0xE0) return D_TEV;                       /* stages */
        if (r < 0xE8) return D_REG;
        if (r == 0xE8) return D_FOG;                      /* range adjustment: on or off */
        if (r >= 0xEE && r <= 0xF2) return D_FOG;
        if (r == 0xF3 || r >= 0xF6) return D_TEV;         /* alpha compare, constant selectors, swap tables */
        if (r == 0xF4 || r == 0xF5) return D_ZTEX;
        return 0;
    }
    if (r >= 0x80) {
        const unsigned kind = r >> 2 & 7;                 /* mode 0, mode 1, image 0..3, palette */
        return kind == 0 || kind == 1 || kind == 2 || kind == 5 || kind == 6 ? D_TEX : 0;
    }
    if (r >= 0x28 && r < 0x30) return D_TEV;              /* stage order */
    if (r >= 0x30 && r < 0x40) return D_TEXGEN;           /* coordinate scales */
    if (r >= 0x10 && r < 0x20) return D_TEV;              /* indirect stages */
    if (r >= 0x06 && r < 0x0F) return bits(hw.bp[0], 16, 3) ? D_TEV : 0;       /* indirect matrices */
    switch (r) {
    case 0x00: return D_TEV | D_RASTER;
    case 0x25: case 0x26: return D_TEXGEN;                /* scales of indirect coordinates */
    case 0x27: return D_TEV;                              /* their maps and coordinates */
    case 0x20: case 0x21: case 0x22: return D_RASTER;
    case 0x40: case 0x41: case 0x43: return D_TEV;
    case 0x42: return D_TEV;                              /* destination alpha */
    case 0x59: return D_RASTER | D_VIEW;
    }
    return 0;
}

bool quiet_bp(unsigned r) {   /* registers without an effect that needs a word */
    return r < 0x10 || (r >= 0x20 && r < 0x28) || (r >= 0x44 && r < 0x5A) || (r >= 0x60 && r < 0x70) || r >= 0x80;
}

unsigned tex_map(unsigned r) { return (r & 3) | (r >> 3 & 4); }

void set_reg(unsigned r, uint32_t v) {
    const unsigned n = r >> 1 & 3, hi = r & 1;            /* even: r and a; odd: b and g */
    if (v >> 23 & 1) {
        uint8_t* k = hw.konst[n];
        const uint8_t lo8 = (uint8_t)v, hi8 = (uint8_t)(v >> 12);
        uint8_t &x = k[hi ? 2 : 0], &y = k[hi ? 1 : 3];
        if (x != lo8 || y != hi8) x = lo8, y = hi8, hw.dirty |= D_REG;
    } else {
        int16_t* k = hw.reg[n];
        const int16_t lo11 = (int16_t)((int32_t)(v << 21) >> 21), hi11 = (int16_t)((int32_t)(v << 9) >> 21);
        int16_t &x = k[hi ? 2 : 0], &y = k[hi ? 1 : 3];
        if (x != lo11 || y != hi11) x = lo11, y = hi11, hw.dirty |= D_REG;
    }
}

/* XF address -> Hw.xfm, and how many words of its kind there are from it. False: nothing lives there. */
bool xf_place(unsigned addr, unsigned* at, unsigned* room) {
    if (addr < 0x100) *at = XF_MTX + addr, *room = 0x100 - addr;
    else if (addr - 0x400 < 0x60) *at = XF_NRM + addr - 0x400, *room = 0x460 - addr;
    else if (addr - 0x500 < 0x100) *at = XF_POST + addr - 0x500, *room = 0x600 - addr;
    else if (addr - 0x600 < 0x80) *at = XF_LIGHT + addr - 0x600, *room = 0x680 - addr;
    else return false;
    return true;
}

/* Words from..to of xfm, both of one kind of matrix */
void xfm_changed(unsigned from, unsigned to) {
    if (from < XF_POST) {
        const bool pos = from < XF_NRM;
        const unsigned first = pos ? from >> 2 : (from - XF_NRM) / 3, last = pos ? to >> 2 : (to - XF_NRM) / 3;
        const uint64_t rows = ~0ull >> (63 - (last - first)) << first;
        if (!pos) hw.nrm_changed |= (uint32_t)rows;
        else if (hw.pos_changed |= rows, hw.tex_rows & rows) hw.dirty |= D_TEXMTX;
    } else if (from < XF_LIGHT) {
        hw.dirty |= D_TEXMTX;
    } else {
        for (unsigned at = from; at <= to; at++)
            if (((at - XF_LIGHT) & 15) >= 3) hw.dirty |= D_LIGHT << ((at - XF_LIGHT) >> 4);
    }
}

uint32_t xf_dirt(unsigned r) {
    if (r >= 0x40) return D_TEXGEN;                       /* texgens and their post matrices */
    if (r >= 0x20) return r < 0x27 ? D_VIEW | D_FOG : r == 0x3F ? D_TEXGEN : 0;
    if (r >= 0x1A) return D_VIEW | D_FOG;
    if (r >= 0x0E && r < 0x12) return D_CHAN;
    if (r >= 0x0A && r < 0x0E) return D_COLOR;
    return r == 0x09 ? D_CHAN : 0;
}

/* The registers hold A, B and C; vp_put_fog wants GXSetFog's arguments. */
void fog_from_registers() {
    Fog& f = hw.fog;
    const uint32_t c = hw.bp[0xF1];
    const float A = as_float((hw.bp[0xEE] & 0xFFFFF) << 12), C = as_float((c & 0xFFFFF) << 12);
    f.exact = false;
    f.type = (uint8_t)(bits(c, 21, 3) | bits(c, 20, 1) << 3);
    const float a = as_float(hw.xf[0x24]), b = as_float(hw.xf[0x25]);
    const bool persp = !hw.xf[0x26];
    /* near and far of the projection, which the fog was set up for */
    f.near = f.start = f.end = 0;
    f.far = 1;
    if (A == 0 || a == 0 || (persp && a == 1)) return;
    if (f.type & 8) {
        const float zf = b / a, zn = persp ? b / (a - 1) : zf + 1 / a;
        f.near = zn, f.far = zf;
        const float d = (zf - zn) / A;
        f.start = C * d + zn;
        f.end = f.start + d;
        return;
    }
    const float zn = persp ? b / (a - 1) : 1;
    /* B = far / (far - near), stored as a 24-bit part of 2^(shift - 1); A was divided by 2^shift */
    float two = 1;
    for (uint32_t s = hw.bp[0xF0] & 31; s; s--) two *= 2;
    const float B = (float)(hw.bp[0xEF] & 0xFFFFFF) * (1.0f / 8388638.0f) * two * 0.5f;
    if (B == 0) return;
    const float d = zn * B / (A * two);
    f.near = zn;
    f.far = B > 1 ? zn * B / (B - 1) : zn * 1e7f;
    f.start = C * d;
    f.end = f.start + d;
}

} /* namespace */

void hw_bp(uint32_t v) {
    if (hw_bp_same(v)) return;
    const unsigned r = v >> 24;
    if (r == 0xFE) {
        hw.bp_mask = v & 0xFFFFFF;
        return;
    }
    const uint32_t mask = hw.bp_mask;
    hw.bp_mask = 0xFFFFFF;
    if (r >= 0xE0 && r < 0xE8) return set_reg(r, v);
    const uint32_t old = hw.bp[r], now = (old & ~mask) | (v & mask);
    if (r == 0x52) return note(N_list_copy, now & 0xFFFFFF);
    if (r == 0x65) return hw_palette(from_physical(hw.bp[0x64] << 5), now & 0x3FF, bits(now, 10, 11) * 16);
    if (now == old) return;
    hw.bp[r] = now;
    const uint32_t dirt = bp_dirt(r);
    if (dirt == D_TEX) {
        hw.tex_dirty |= (uint8_t)(1u << tex_map(r));
        if ((r >> 2 & 7) == 5) hw.image[tex_map(r)] = from_physical(now << 5);
        if ((r >> 2 & 7) == 2) hw.dirty |= D_TEXGEN;      /* the size is part of the scale */
    }
    hw.dirty |= dirt;
    if (r >= 0xEE && r <= 0xF1) hw.fog.exact = false;
    if (!dirt && !quiet_bp(r)) note(N_bp_ignored, r, now);
}

/* The same for a matrix of a model's palette, which is most of what comes through here */
void hw_matrices(unsigned slot, const float pos[3][4], const float nrm[3][3]) {
    uint32_t p[12], n[9], other = 0;
    memcpy(p, pos, 48), memcpy(n, nrm, 36);
    uint32_t* const to = hw.xfm + XF_MTX + slot * 12;
    for (unsigned i = 0; i < 12; i++) other |= to[i] ^ p[i];
    if (other) {
        memcpy(to, p, 48);
        const uint64_t rows = 7ull << slot * 3;
        hw.pos_changed |= rows;
        if (hw.tex_rows & rows) hw.dirty |= D_TEXMTX;
    }
    uint32_t* const by = hw.xfm + XF_NRM + slot * 9;
    other = 0;
    for (unsigned i = 0; i < 9; i++) other |= by[i] ^ n[i];
    if (other) memcpy(by, n, 36), hw.nrm_changed |= 7u << slot * 3;
}

void hw_cp(unsigned r, uint32_t v) {
    uint32_t* at;
    uint32_t dirt = D_VCD;
    switch (r >> 4) {
    case 3: at = &hw.mtx_index[0], dirt = D_MTX | D_TEXGEN; break;
    case 4: at = &hw.mtx_index[1], dirt = D_TEXGEN; break;
    case 5: at = &hw.vcd[0]; break;
    case 6: at = &hw.vcd[1]; break;
    case 7: case 8: case 9: at = &hw.vat[r & 7][(r >> 4) - 7]; break;
    case 10: hw.array[r & 15] = (const uint8_t*)from_physical(v); return;
    case 11: at = &hw.stride[r & 15], dirt = 0, v &= 0xFF; break;
    default: return;
    }
    if (*at == v) return;
    *at = v;
    hw.dirty |= dirt;
}

void hw_xf(unsigned addr, const uint32_t* v, unsigned n) {
    for (; n; n--, addr++, v++) {
        if (addr >= 0x1000) {
            const unsigned r = addr - 0x1000;
            if (r >= 0x58) {
                note(N_xf_address, addr);
                return;
            }
            /* the chip has this pair twice, for the vertex loader and for XF; the last write counts */
            if (r == 0x18 || r == 0x19) hw_cp(r == 0x18 ? 0x30 : 0x40, *v);
            if (hw.xf[r] == *v) continue;
            hw.xf[r] = *v;
            hw.dirty |= xf_dirt(r);
        } else {
            unsigned at, room;
            if (!xf_place(addr, &at, &room)) {
                note(N_xf_address, addr);
                return;
            }
            if (room > n) room = n;
            uint32_t* const to = hw.xfm + at;
            unsigned i = 0, last = room;
            while (i < room && to[i] == v[i]) i++;
            if (i < room) {
                while (to[last - 1] == v[last - 1]) last--;
                memcpy(to + i, v + i, (last - i) * 4);
                xfm_changed(at + i, at + last - 1);
            }
            n -= room - 1, addr += room - 1, v += room - 1;
        }
    }
}

void hw_array(unsigned i, const void* p) { hw.array[i] = (const uint8_t*)p; }

void hw_image(unsigned map, const void* p) {
    if (hw.image[map] == p) return;
    hw.image[map] = p;
    hw.tex_dirty |= (uint8_t)(1u << map);
    hw.dirty |= D_TEX;
}

void hw_palette(const void* p, unsigned at, unsigned entries) {
    static uint8_t next;
    Palette* use = nullptr;
    for (Palette& t : hw.palettes)
        if (t.p && t.at == at) use = &t;
    if (!use) use = &hw.palettes[next++ % 20];
    *use = Palette{p, (uint16_t)at, (uint16_t)entries};
    /* the same place may hold other colors now */
    for (unsigned m = 0; m < 8; m++)
        if (bits(hw.bp[0x98 + (m & 3) + (m >> 2) * 0x20], 0, 10) == at) hw.tex_dirty |= (uint8_t)(1u << m), hw.dirty |= D_TEX;
}

const Palette* hw_palette_of(unsigned map) {
    const unsigned at = bits(hw.bp[0x98 + (map & 3) + (map >> 2) * 0x20], 0, 10);
    for (const Palette& t : hw.palettes)
        if (t.p && t.at == at) return &t;
    return nullptr;
}

void hw_fog(uint8_t type, float start, float end, float near, float far) {
    const Fog f = {type, true, start, end, near, far};
    if (hw.fog.exact && hw.fog.type == type && hw.fog.start == start && hw.fog.end == end && hw.fog.near == near &&
        hw.fog.far == far) return;
    hw.fog = f;
    hw.dirty |= D_FOG;
}

/* What GXSetFog and GDSetFog compute. vp_rows.cpp has what the chip does with it. */
void fog_registers(unsigned type, float start, float end, float near, float far, uint32_t w[4]) {
    float a = 0, c = 0;
    uint32_t mant = 0, shift = 0;
    const bool odd = far == near || end == start;
    if (type & 8) {
        if (!odd) a = (far - near) * (1.0f / (end - start)), c = (start - near) * (1.0f / (end - start));
    } else {
        float A = 0, B = 0.5f;
        if (!odd) A = far * near / ((far - near) * (end - start)), B = far / (far - near), c = start / (end - start);
        for (shift = 1; B > 1; shift++) B /= 2;
        for (; B > 0 && B < 0.5f; shift--) B *= 2;
        a = A / (float)(1u << (shift & 31));
        mant = (uint32_t)(B * 8388638.0f);
    }
    w[0] = as_word(a) >> 12;
    w[1] = mant;
    w[2] = shift & 31;
    w[3] = as_word(c) >> 12 | (type >> 3 & 1) << 20 | (type & 7) << 21;
}

const Fog& hw_fog_now() {
    if (!hw.fog.exact) fog_from_registers();
    return hw.fog;
}

const void* from_physical(uint32_t v) { return (const void*)(hw.memory | (v & 0x1FFFFFFF)); }

void gx_set_memory(uintptr_t base) {
    hw.memory = base & ~(uintptr_t)0x1FFFFFFF;
    hw.memory_set = true;
}

void gx_set_driver(const Driver* d) {
    draw_flush();
    vtx_forget();
    draw_reset();
    hw.drv = d;
    draw_palettes();
    memset(hw.slot_src, 0xFF, sizeof hw.slot_src);
    hw.dirty = D_ALL;
    hw.tex_dirty = 0xFF;
}

void gx_set_target(const Target& t) {
    hw.target = t;
    hw.dirty |= D_VIEW | D_RASTER | D_FOG;
}

void hw_reset() {
    const Driver* const drv = hw.drv;
    const Target target = hw.target;
    const uintptr_t memory = hw.memory;
    const bool memory_set = hw.memory_set;
    memset(&hw, 0, sizeof hw);
    hw.drv = drv;
    hw.target = target;
    hw.memory = memory;
    hw.memory_set = memory_set;
    if (hw.target.width == 0) hw.target = Target{0, 0, 1, 1, 640, 480, 16777215.0f, 0};
    hw.bp_mask = 0xFFFFFF;
    hw.bp[0x59] = 171 | 171 << 10;
    for (unsigned r = 0xE0; r < 0xE8; r++) hw.bp[r] = ~0u;       /* see hw_bp_same() */
    hw.bp[0x52] = hw.bp[0x65] = hw.bp[0xFE] = ~0u;
    hw.tex_rows = ~0ull;
    memset(hw.slot_src, 0xFF, sizeof hw.slot_src);
    hw.dirty = D_ALL;
    hw.tex_dirty = 0xFF;
}

} /* namespace gx */
} /* namespace gxb */

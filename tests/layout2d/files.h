/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Made-up layouts, moves, textures and fonts, written as the PC tool leaves them (docs/prep-tool.md, docs/texture-format.md):
 * little-endian, texture records instead of texels. The description they are written from is also what reference.h draws.
 *
 * Layouts and moves hold offsets only, so these are byte for byte what the console gets. Fonts and .tpl files hold places
 * that the game turns into pointers, which here have 8 bytes: their structs are written with uintptr_t. That the 4-byte
 * ones match the files is proven by src/port/layout_asserts.cpp in the Xbox build. */
#ifndef GXB_TESTS_LAYOUT2D_FILES_H
#define GXB_TESTS_LAYOUT2D_FILES_H
#include <math.h>
#include <stdint.h>
#include <string.h>

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "gxb/texture.h"

namespace files {

constexpr uint32_t kind(const char (&t)[5]) {
    return (uint32_t)(uint8_t)t[0] << 24 | (uint32_t)(uint8_t)t[1] << 16 | (uint32_t)(uint8_t)t[2] << 8 | (uint8_t)t[3];
}

struct Bytes {
    std::vector<uint8_t> b;
    size_t size() const { return b.size(); }
    void raw(const void* p, size_t n) { b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
    template <typename T> void put(T v) { raw(&v, sizeof v); }
    void u8(int v) { put((uint8_t)v); }
    void u16(int v) { put((uint16_t)v); }
    void u32(uint32_t v) { put(v); }
    void f32(float v) { put(v); }
    void name(const std::string& s, size_t n) { for (size_t i = 0; i < n; i++) u8(i < s.size() ? s[i] : 0); }
    void align(size_t n) { while (b.size() % n) u8(0); }
    template <typename T> void set(size_t at, T v) { memcpy(&b[at], &v, sizeof v); }
    template <typename T> T get(size_t at) const { T v; memcpy(&v, &b[at], sizeof v); return v; }
};
/* Four-letter names that the game compares as numbers are stored as numbers */
inline size_t block(Bytes& f, uint32_t kind) { const size_t at = f.size(); f.u32(kind), f.u32(0); return at; }
inline void close(Bytes& f, size_t at) { f.align(4), f.set(at + 4, (uint32_t)(f.size() - at)); }
inline void header(Bytes& f, uint32_t magic, int version) { f.u32(magic), f.u16(0xFEFF), f.u16(version), f.u32(0), f.u16(16), f.u16(0); }
inline void finish(Bytes& f, int blocks) { f.set(8, (uint32_t)f.size()), f.set(14, (uint16_t)blocks); }

/* ---- textures ---- */
enum { AY8 = 0x01, A8R8G8B8 = 0x06, DXT1 = 0x0C, A8Y8 = 0x1A, G8B8 = 0x28, LIN_A8R8G8B8 = 0x12, R5G6B5 = 0x05, A4R4G4B4 = 0x04, LIN_A8Y8 = 0x20, P8_LOW = 0x20B, P8_HIGH = 0x30B };   /* palette << 8 | format */
struct Color { float r, g, b, a; };                 /* 0 to 1 */

struct Pixels {                                     /* what the GPU sees */
    uint32_t gpu;
    std::vector<uint8_t> memory;
    uint32_t used = 0;
    Pixels(uint32_t address, uint32_t bytes) : gpu(address), memory(bytes) {}
    uint8_t* take(uint32_t bytes, uint32_t* at) {
        used = (used + 127) & ~127u;
        *at = gpu + used, used += bytes;
        return used <= memory.size() ? &memory[used - bytes] : nullptr;
    }
};

struct Texture {
    std::string name;
    int w, h;
    std::vector<uint32_t> argb;                     /* what GX would sample: A R G B from the top */
    GxbTexture record;
    GxbTexture behind = {};                         /* with GXB_TEX_BOTH: its offsets */
    std::vector<uint8_t> tpl, timg;
    Color at(int x, int y) const {
        const uint32_t v = argb[(size_t)(y * w + x)];
        return {(v >> 16 & 255) / 255.0f, (v >> 8 & 255) / 255.0f, (v & 255) / 255.0f, (v >> 24) / 255.0f};
    }
};

inline uint32_t up(uint32_t v) { uint32_t n = 1; while (n < v) n *= 2; return n; }
inline uint32_t bits(uint32_t v) { uint32_t n = 0; while (1u << n < v) n++; return n; }
inline uint32_t swizzled(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t at = 0, to = 0;
    for (uint32_t b = 0; 1u << b < w || 1u << b < h; b++) {
        if (1u << b < w) at |= (x >> b & 1) << to++;
        if (1u << b < h) at |= (y >> b & 1) << to++;
    }
    return at;
}
/* Sizes that aren't powers of two are padded, or linear if the format says so (docs/texture-format.md, "Odd sizes") */
inline void convert(Pixels& to, Texture& t, int format, int gx) {
    const bool linear = format == LIN_A8R8G8B8 || format == LIN_A8Y8;
    const uint32_t w = linear ? (uint32_t)t.w : up((uint32_t)t.w), h = linear ? (uint32_t)t.h : up((uint32_t)t.h);
    const uint32_t bytes = format == AY8 || format == P8_LOW || format == P8_HIGH ? 1 : format == A8Y8 || format == LIN_A8Y8 || format == R5G6B5 || format == A4R4G4B4 || format == G8B8 ? 2 : 4, pitch = (w * bytes + 63) & ~63u;
    const uint32_t size = format == DXT1 ? w * h / 2 : linear ? pitch * h : w * h * bytes;
    GxbTexture& r = t.record;
    r = GxbTexture{};
    uint8_t* const p = to.take(size, &r.rt_gpu_address);
    if (!p) abort();
    const auto texel = [&](uint32_t x, uint32_t y) { return t.argb[(size_t)(std::min((int)y, t.h - 1) * t.w + std::min((int)x, t.w - 1))]; };
    if (format == DXT1) {                           /* gray in two values: exact */
        for (uint32_t y = 0; y < h; y += 4)
            for (uint32_t x = 0; x < w; x += 4) {
                uint32_t code = 0;
                for (uint32_t i = 0; i < 16; i++) code |= ((texel(x + i % 4, y + i / 4) & 255) > 127 ? 0u : 1u) << i * 2;
                const uint32_t out[2] = {0x0000FFFF, code};
                memcpy(p + (y / 4 * (w / 4) + x / 4) * 8, out, 8);
            }
    } else {
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) {
                const uint32_t v = texel(x, y), i = v & 15, other = x * 5 + y * 3 & 15;   /* a font's second sheet, here anything */
                const uint32_t r = v >> 16 & 255, g = v >> 8 & 255, b = v & 255;
                const uint32_t out = format == R5G6B5 ? r >> 3 << 11 | g >> 2 << 5 | b >> 3 : format == A4R4G4B4 ? v >> 28 << 12 | r >> 4 << 8 | g >> 4 << 4 | b >> 4 : format == P8_LOW ? i | other << 4 : format == P8_HIGH ? i << 4 | other : format == AY8 ? v & 255 : format == A8Y8 || format == LIN_A8Y8 ? (v & 255) | v >> 24 << 8 : v;
                memcpy(p + (linear ? y * pitch + x * bytes : swizzled(x, y, w, h) * bytes), &out, bytes);
            }
    }
    r.magic = GXB_TEX_MAGIC, r.version = GXB_TEX_VERSION, r.levels = 1;
    r.flags = linear ? GXB_TEX_LINEAR : w != (uint32_t)t.w || h != (uint32_t)t.h ? GXB_TEX_PADDED : 0;
    if (format == DXT1) r.flags |= GXB_TEX_ALPHA_FROM_BLUE;
    r.palette = (uint8_t)(format >> 8);
    r.nv_format = 0x29u | ((uint32_t)format & 255) << 8 | 1u << 16 | (linear ? 0 : bits(w) << 20 | bits(h) << 24);
    if (linear) r.nv_control1 = pitch << 16, r.nv_image_rect = w << 16 | h;
    r.src_width = (uint16_t)t.w, r.src_height = (uint16_t)t.h, r.width = (uint16_t)w, r.height = (uint16_t)h;
    r.gx_format = (uint8_t)gx, r.gx_palette = 0xFF, r.pixel_size = size;
}

struct TplHead { uint32_t version, count; uintptr_t list; };
struct TplHeader { uint16_t h, w; uint32_t format; uintptr_t data; uint32_t wrap_s, wrap_t, min, mag; float bias; uint8_t edge, min_lod, max_lod, unpacked; };
inline void write_tpl(Texture& t) {
    Bytes f;
    const uintptr_t list = sizeof(TplHead), head = list + 16, record = (head + sizeof(TplHeader) + 31) & ~(uintptr_t)31;
    f.put(TplHead{2142000, 1, list}), f.put(head), f.put((uintptr_t)0);
    f.put(TplHeader{(uint16_t)t.h, (uint16_t)t.w, t.record.gx_format, record, 0, 0, 1, 1, 0, 0, 0, 0, 0});
    f.align(32), f.put(t.record);
    t.tpl = f.b;
    Bytes g;                                        /* ResTIMG, for J2D */
    g.u8(t.record.gx_format), g.u8(1), g.u16(t.w), g.u16(t.h), g.u8(0), g.u8(0);
    g.u8(0), g.u8(0), g.u16(0), g.u32(0), g.u8(0), g.u8(0), g.u8(0), g.u8(0);
    g.u8(1), g.u8(1), g.u8(0), g.u8(0), g.u8(1), g.u8(0), g.u16(0), g.u32(32), g.put(t.record);
    t.timg = g.b;
}

/* ---- fonts ---- */
struct Glyph { int left, width, advance; };
struct Font {
    std::string name;
    int cell_w, cell_h, row, line, sheet_w, sheet_h;
    int height, width, ascent, line_feed, format = 0;    /* GXTexFmt: the game draws gray ones in a text's color */
    std::vector<Texture> sheets;
    std::vector<Glyph> glyphs;
    struct Range { int method, first, last; std::vector<int> glyph; };    /* method 0: glyph[0] on; 1: each; 2: pairs */
    std::vector<Range> ranges;
    int unknown = 0;                                /* the glyph for characters it doesn't have */
    std::vector<uint8_t> file;
    int find(int code) const {
        for (const Range& r : ranges) {
            if (code < r.first || code > r.last) continue;
            if (r.method == 0) return r.glyph[0] + code - r.first;
            if (r.method == 1) return r.glyph[(size_t)(code - r.first)] == 0xFFFF ? unknown : r.glyph[(size_t)(code - r.first)];
            for (size_t i = 0; i < r.glyph.size(); i += 2) if (r.glyph[i] == code) return r.glyph[i + 1];
            return unknown;
        }
        return unknown;
    }
};
struct FontInfo { uint8_t type; int8_t line_feed; uint16_t unknown; int8_t left; uint8_t width; int8_t advance; uint8_t encoding;
                  uintptr_t glyph, widths, map; uint8_t h, w, ascent, pad; };
struct FontGlyph { uint8_t cell_w, cell_h; int8_t baseline; uint8_t widest; uint32_t sheet_size; uint16_t sheets, format, row, line, sheet_w, sheet_h;
                   uintptr_t image; };
inline void write_font(Font& t) {
    Bytes f;
    header(f, kind("RFNT"), 0x104);
    int blocks = 0;
    const size_t info = block(f, kind("FINF"));
    f.put(FontInfo{1, (int8_t)t.line_feed, (uint16_t)t.unknown, 0, (uint8_t)t.cell_w, (int8_t)t.cell_w, 1, 0, 0, 0, (uint8_t)t.height,
                   (uint8_t)t.width, (uint8_t)t.ascent, 0});
    close(f, info), blocks++;
    const size_t glyph = block(f, kind("TGLP"));
    f.put(FontGlyph{(uint8_t)t.cell_w, (uint8_t)t.cell_h, (int8_t)t.ascent, (uint8_t)t.cell_w, 64, (uint16_t)t.sheets.size(), (uint16_t)t.format, (uint16_t)t.row,
                    (uint16_t)t.line, (uint16_t)t.sheet_w, (uint16_t)t.sheet_h, 0});
    f.align(32);
    f.set(glyph + 8 + offsetof(FontGlyph, image), (uintptr_t)f.size());
    for (const Texture& s : t.sheets) f.put(s.record);
    close(f, glyph), blocks++;
    f.set(info + 8 + offsetof(FontInfo, glyph), (uintptr_t)(glyph + 8));
    /* two runs of widths, so that the list is walked */
    size_t link = info + 8 + offsetof(FontInfo, widths);
    const size_t half = t.glyphs.size() / 2;
    for (int part = 0; part < 2; part++) {
        const size_t from = part ? half : 0, to = part ? t.glyphs.size() : half;
        if (from == to) continue;
        const size_t at = block(f, kind("CWDH"));
        f.set(link, (uintptr_t)(at + 8));
        f.u16((int)from), f.u16((int)to - 1), f.align(sizeof(uintptr_t));
        link = f.size(), f.put((uintptr_t)0);
        for (size_t i = from; i < to; i++) f.u8(t.glyphs[i].left), f.u8(t.glyphs[i].width), f.u8(t.glyphs[i].advance);
        f.align(8), close(f, at), blocks++;
    }
    link = info + 8 + offsetof(FontInfo, map);
    for (const Font::Range& r : t.ranges) {
        const size_t at = block(f, kind("CMAP"));
        f.set(link, (uintptr_t)(at + 8));
        f.u16(r.first), f.u16(r.last), f.u16(r.method), f.u16(0);
        link = f.size(), f.put((uintptr_t)0);
        if (r.method == 2) f.u16((int)r.glyph.size() / 2);
        for (int g : r.glyph) f.u16(g);
        f.align(8), close(f, at), blocks++;
    }
    finish(f, blocks);
    t.file = f.b;
}

/* ---- materials ---- */
struct Layer { int texture; int wrap_s = 0, wrap_t = 0; bool near = false; float tx = 0, ty = 0, rotate = 0, sx = 1, sy = 1; };
struct Material {
    std::string name;
    std::vector<Layer> layers;
    std::array<int, 4> black = {0, 0, 0, 0}, white = {255, 255, 255, 255}, third = {255, 255, 255, 255};
    std::array<std::array<int, 4>, 4> konst = {{{255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}}};
    std::vector<std::array<uint8_t, 16>> stages;    /* lyt::TevStage */
    std::vector<int> compare;                       /* lyt::AlphaCompare: functions, operator, two numbers */
    std::vector<int> blend;                         /* lyt::BlendMode */
    int indirect = 0;                               /* stages, all with map 0 */
};
/* a, b, c, d of color and alpha; add, no bias, scale 1, clamped, into PREV */
inline std::array<uint8_t, 16> stage(int coordinate, int map, int channel, std::array<int, 4> c, std::array<int, 4> a, int kc = 12, int ka = 28,
                                     int op = 0, int scale = 0) {
    std::array<uint8_t, 16> s = {};
    s[0] = (uint8_t)coordinate, s[1] = (uint8_t)channel, s[2] = (uint8_t)map, s[3] = (uint8_t)(map >> 8);
    s[4] = (uint8_t)(c[0] | c[1] << 4), s[5] = (uint8_t)(c[2] | c[3] << 4), s[6] = (uint8_t)(op | scale << 6), s[7] = (uint8_t)(1 | kc << 3);
    s[8] = (uint8_t)(a[0] | a[1] << 4), s[9] = (uint8_t)(a[2] | a[3] << 4), s[10] = (uint8_t)(op | scale << 6), s[11] = (uint8_t)(1 | ka << 3);
    return s;
}

/* ---- panes ---- */
enum Kind { PANE, PICTURE, TEXT, WINDOW, BOUNDS };
struct Frame { int material, flip; };
struct Pane {
    Kind kind = PANE;
    std::string name;
    float x = 0, y = 0, rotate = 0, sx = 1, sy = 1, w = 0, h = 0;
    int base = 4;                                   /* which point of it x, y is: column + row * 3 */
    int alpha = 255;
    bool visible = true, passes_alpha = false, adjusts = false;
    std::array<std::array<int, 4>, 4> colors = {{{255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}}};
    int material = 0;
    std::vector<std::array<float, 8>> uv = {{0, 0, 1, 0, 0, 1, 1, 1}};    /* left top, right top, left bottom, right bottom */
    std::array<float, 4> inflation = {0, 0, 0, 0};
    std::vector<Frame> frames;
    std::u16string text;
    int room = 0;                                   /* characters the buffer holds; 0: as many as the text has */
    int font = 0, place = 4, align = 0;
    float font_w = 0, font_h = 0, space = 0, lines = 0;
    std::vector<Pane> inside;
};
struct Layout {
    float w = 608, h = 456;
    std::vector<const Texture*> textures;
    std::vector<const Font*> fonts;
    std::vector<Material> materials;
    Pane root;
    std::vector<std::pair<std::string, std::vector<std::string>>> groups;
};

template <typename List> void names(Bytes& f, uint32_t which, const List& list) {
    const size_t at = block(f, which);
    f.u16((int)list.size()), f.u16(0);
    const size_t entries = f.size();
    for (size_t i = 0; i < list.size(); i++) f.u32(0), f.u32(0);
    for (size_t i = 0; i < list.size(); i++) f.set(entries + i * 8, (uint32_t)(f.size() - entries)), f.name(list[i]->name, list[i]->name.size() + 1);
    close(f, at);
}
inline void write_material(Bytes& f, const Material& m) {
    f.name(m.name, 20);
    for (const auto* c : {&m.black, &m.white, &m.third}) for (int v : *c) f.u16(v);
    for (const auto& c : m.konst) for (int v : c) f.u8(v);
    const uint32_t n = (uint32_t)m.layers.size();
    f.u32(n | n << 4 | n << 8 | (uint32_t)m.indirect << 15 | (uint32_t)m.stages.size() << 18 | (uint32_t)!m.compare.empty() << 23 | (uint32_t)!m.blend.empty() << 24);
    /* GX_LINEAR is 1 and stored as 0 */
    for (const Layer& l : m.layers) f.u16(l.texture), f.u8(l.wrap_s | (l.near ? 7 : 0) << 2), f.u8(l.wrap_t | (l.near ? 1 : 0) << 2);
    for (const Layer& l : m.layers) f.f32(l.tx), f.f32(l.ty), f.f32(l.rotate), f.f32(l.sx), f.f32(l.sy);
    for (uint32_t i = 0; i < n; i++) f.u8(1), f.u8(4 + (int)i), f.u8(30 + (int)i * 3), f.u8(0);
    for (int i = 0; i < m.indirect; i++) f.u8(0), f.u8(0), f.u8(0), f.u8(0);
    for (const auto& s : m.stages) f.raw(s.data(), 16);
    if (!m.compare.empty()) f.u8(m.compare[0] | m.compare[1] << 4), f.u8(m.compare[2]), f.u8(m.compare[3]), f.u8(m.compare[4]);
    for (int v : m.blend) f.u8(v);
}
inline void write_pane(Bytes& f, const Pane& p, int& blocks) {
    static const uint32_t kinds[] = {kind("pan1"), kind("pic1"), kind("txt1"), kind("wnd1"), kind("bnd1")};
    const size_t at = block(f, kinds[p.kind]);
    f.u8(p.visible | p.passes_alpha << 1 | p.adjusts << 2), f.u8(p.base), f.u8(p.alpha), f.u8(0);
    f.name(p.name, 16), f.name("", 8);
    for (float v : {p.x, p.y, 0.0f, 0.0f, 0.0f, p.rotate, p.sx, p.sy, p.w, p.h}) f.f32(v);
    const auto surface = [&] {
        for (const auto& c : p.colors) for (int v : c) f.u8(v);
        f.u16(p.material), f.u8((int)p.uv.size()), f.u8(0);
        for (const auto& u : p.uv) for (float v : u) f.f32(v);
    };
    if (p.kind == PICTURE) surface();
    if (p.kind == TEXT) {
        const int room = p.room ? p.room : (int)p.text.size();
        f.u16((room + 1) * 2), f.u16(((int)p.text.size() + 1) * 2), f.u16(p.material), f.u16(p.font), f.u8(p.place), f.u8(p.align), f.u16(0);
        const size_t text = f.size();
        f.u32(0);
        for (int i = 0; i < 2; i++) for (int v : p.colors[(size_t)i]) f.u8(v);
        f.f32(p.font_w), f.f32(p.font_h), f.f32(p.space), f.f32(p.lines);
        f.set(text, (uint32_t)(f.size() - at));
        f.raw(p.text.c_str(), (p.text.size() + 1) * 2);
    }
    if (p.kind == WINDOW) {
        for (float v : p.inflation) f.f32(v);
        f.u8((int)p.frames.size()), f.u8(0), f.u8(0), f.u8(0);
        const size_t places = f.size();
        f.u32((uint32_t)(places + 8 - at)), f.u32(0);
        surface();
        f.set(places + 4, (uint32_t)(f.size() - at));
        const size_t table = f.size();
        for (size_t i = 0; i < p.frames.size(); i++) f.u32((uint32_t)(table - at + p.frames.size() * 4 + i * 4));
        for (const Frame& r : p.frames) f.u16(r.material), f.u8(r.flip), f.u8(0);
    }
    close(f, at), blocks++;
    if (p.inside.empty()) return;
    close(f, block(f, kind("pas1")));
    for (const Pane& q : p.inside) write_pane(f, q, blocks);
    close(f, block(f, kind("pae1"))), blocks += 2;
}
inline std::vector<uint8_t> write_layout(const Layout& l) {
    Bytes f;
    int blocks = 0;
    header(f, kind("RLYT"), 10);
    const size_t head = block(f, kind("lyt1"));
    f.u8(1), f.u8(0), f.u16(0), f.f32(l.w), f.f32(l.h), close(f, head), blocks++;
    if (!l.textures.empty()) names(f, kind("txl1"), l.textures), blocks++;
    if (!l.fonts.empty()) names(f, kind("fnl1"), l.fonts), blocks++;
    if (!l.materials.empty()) {
        const size_t at = block(f, kind("mat1"));
        f.u16((int)l.materials.size()), f.u16(0);
        const size_t table = f.size();
        for (size_t i = 0; i < l.materials.size(); i++) f.u32(0);
        for (size_t i = 0; i < l.materials.size(); i++) f.set(table + i * 4, (uint32_t)(f.size() - at)), write_material(f, l.materials[i]);
        close(f, at), blocks++;
    }
    write_pane(f, l.root, blocks);
    const auto group = [&](const std::string& name, const std::vector<std::string>& panes) {
        const size_t at = block(f, kind("grp1"));
        f.name(name, 16), f.u16((int)panes.size()), f.u16(0);
        for (const std::string& p : panes) f.name(p, 16);
        close(f, at), blocks++;
    };
    group("RootGroup", {});
    if (!l.groups.empty()) {
        close(f, block(f, kind("grs1")));
        for (const auto& g : l.groups) group(g.first, g.second);
        close(f, block(f, kind("gre1"))), blocks += 2;
    }
    finish(f, blocks);
    return f.b;
}

/* ---- moves ---- */
struct Key { float frame, value, slope; };
struct Curve { int id, target; std::vector<Key> keys; };
struct Track { uint32_t kind; std::vector<Curve> curves; };
struct Move { std::string name; bool material; std::vector<Track> tracks; };
struct Moves { int frames; bool loop; std::vector<std::string> textures; std::vector<Move> moves; };
inline std::vector<uint8_t> write_moves(const Moves& m) {
    Bytes f;
    header(f, kind("RLAN"), 8);
    const size_t at = block(f, kind("pai1"));
    f.u16(m.frames), f.u8(m.loop), f.u8(0), f.u16((int)m.textures.size()), f.u16((int)m.moves.size()), f.u32(0);
    const size_t names = f.size();
    for (size_t i = 0; i < m.textures.size(); i++) f.u32(0);
    for (size_t i = 0; i < m.textures.size(); i++) f.set(names + i * 4, (uint32_t)(f.size() - names)), f.name(m.textures[i], m.textures[i].size() + 1);
    f.align(4);
    f.set(at + 16, (uint32_t)(f.size() - at));
    const size_t table = f.size();
    for (size_t i = 0; i < m.moves.size(); i++) f.u32(0);
    for (size_t i = 0; i < m.moves.size(); i++) {
        const Move& v = m.moves[i];
        const size_t content = f.size();
        f.set(table + i * 4, (uint32_t)(content - at));
        f.name(v.name, 20), f.u8((int)v.tracks.size()), f.u8(v.material), f.u16(0);
        for (size_t t = 0; t < v.tracks.size(); t++) f.u32(0);
        for (size_t t = 0; t < v.tracks.size(); t++) {
            const Track& k = v.tracks[t];
            const size_t info = f.size();
            f.set(content + 24 + t * 4, (uint32_t)(info - content));
            f.u32(k.kind), f.u8((int)k.curves.size()), f.u8(0), f.u16(0);
            for (size_t c = 0; c < k.curves.size(); c++) f.u32(0);
            const bool step = k.kind == kind("RLVI") || k.kind == kind("RLTP");
            for (size_t c = 0; c < k.curves.size(); c++) {
                const Curve& u = k.curves[c];
                f.set(info + 8 + c * 4, (uint32_t)(f.size() - info));
                f.u8(u.id), f.u8(u.target), f.u8(step ? 1 : 2), f.u8(0), f.u16((int)u.keys.size()), f.u16(0), f.u32(12);
                for (const Key& key : u.keys) {
                    f.f32(key.frame);
                    if (step) f.u16((int)key.value), f.u16(0);
                    else f.f32(key.value), f.f32(key.slope);
                }
            }
        }
    }
    close(f, at), finish(f, 1);
    return f.b;
}

} /* namespace files */
#endif

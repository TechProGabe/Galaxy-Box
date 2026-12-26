// SPDX-License-Identifier: GPL-3.0-only
//
// A plain walk over a converted model or animation (docs/model-format.md) before J3D uses it: every table in its block, every
// number below what it counts. The same facts as prep/core/src/conv/j3d checks in the source file, here for files that were damaged since.
#include <stdint.h>

#include "gxb/crash.h"
#include "gxb/model.h"
#include "gxb/texture.h"

namespace gxb::model {
namespace {

constexpr uint32_t tag(const char (&t)[5]) {
    return uint32_t(uint8_t(t[0])) << 24 | uint32_t(uint8_t(t[1])) << 16 | uint32_t(uint8_t(t[2])) << 8 | uint8_t(t[3]);
}
constexpr uint32_t kNone = 0xFFFF;

struct Block {
    const uint8_t* at = nullptr;
    uint32_t size = 0, kind = 0;

    [[noreturn]] void bad(const char* what, uint32_t which = 0) const {
        gxb_fatal("a model or animation is damaged: %c%c%c%c, %s (%u)", int(kind >> 24 & 127), int(kind >> 16 & 127), int(kind >> 8 & 127), int(kind & 127), what,
                  unsigned(which));
    }
    void need(uint32_t from, uint32_t count, uint32_t each, const char* what) const {
        if (from > size || uint64_t(count) * each > size - from) bad(what, from);
    }
    uint32_t u8(uint32_t p) const { return need(p, 1, 1, "a number outside"), at[p]; }
    uint32_t u16(uint32_t p) const {
        uint16_t v;
        need(p, 1, 2, "a number outside"), __builtin_memcpy(&v, at + p, 2);
        return v;
    }
    uint32_t u32(uint32_t p) const {
        uint32_t v;
        need(p, 1, 4, "a number outside"), __builtin_memcpy(&v, at + p, 4);
        return v;
    }
    // The table whose offset is at `field`. Nothing is asked of a table without entries. An odd place is fine: the disc has some (the joints
    // of envelopes lie right behind as many bytes as there are envelopes), and neither this CPU nor the Wii's minds.
    uint32_t table(uint32_t field, uint32_t count, uint32_t each, const char* what) const {
        const uint32_t p = u32(field);
        if (!count) return p;
        if (!p) bad(what, p);
        need(p, count, each, what);
        return p;
    }
    void names(uint32_t field, uint32_t count) const {
        const uint32_t p = table(field, 1, 4, "names");
        const uint32_t have = u16(p);
        if (have < count) bad("too few names", have);
        need(p + 4, have, 4, "names");
        for (uint32_t i = 0; i < have; ++i) {
            uint32_t text = p + u16(p + 6 + i * 4);
            while (text < size && at[text]) ++text;
            if (text >= size) bad("a name that doesn't end", i);
        }
    }
};

struct File {
    const uint8_t* data;
    uint32_t size, count;

    File(const void* file, uint32_t magic) : data(static_cast<const uint8_t*>(file)) {
        uint32_t head[4];
        __builtin_memcpy(head, file, sizeof head);
        size = head[2], count = head[3];
        const Block whole{data, 32, head[1]};
        if (head[0] != magic) whole.bad("not J3D's");
        if (size < 32 || size > 64u << 20 || size % 4 || !count || count > 32) whole.bad("its header", size);
        for (uint32_t i = 0, p = 32; i < count; ++i) p += block(p).size;
    }
    Block block(uint32_t p) const {
        Block b{data, size, tag("J3D2")};
        const uint32_t kind = b.u32(p), bytes = b.u32(p + 4);
        if (bytes < 8 || bytes % 4 || bytes > size - p) b.bad("a block doesn't fit", p);
        return {data + p, bytes, kind};
    }
    Block find(uint32_t kind) const {
        Block found{data, 0, kind};
        for (uint32_t i = 0, p = 32; i < count; ++i) {
            const Block b = block(p);
            if (b.kind == kind) {
                if (found.size) b.bad("there twice");
                found = b;
            }
            p += b.size;
        }
        return found;
    }
    Block must(uint32_t kind) const {
        const Block b = find(kind);
        if (!b.size) b.bad("missing");
        return b;
    }
};

// --- materials ---

// A table of MAT3 or MAT2 and where a material's record has numbers into it. For what the numbers mean: J3DMaterialFactory.
struct Link {
    uint8_t field[2];    // of the table's offset
    uint16_t index[2];   // of the first number; 0: that version has none
    uint8_t wide, count; // bytes of a number, numbers a material
    uint16_t record;     // bytes
    uint8_t most[4];     // what the first bytes of a record can be, where J3D looks something up by them; 0: anything
};
enum { kTexGens = 5, kTexNumbers = 6, kTevOrders = 7, kCoords = 8, kFog = 16 };
constexpr Link kLinks[] = {
    {{0x1C, 0x18}, {0x01, 0x01}, 1, 1, 4, {3}},           // cull mode
    {{0x20, 0x1C}, {0x08, 0x08}, 2, 2, 4, {}},            // material color
    {{0x24, 0x20}, {0x02, 0x02}, 1, 1, 1, {2}},           // how many color channels
    {{0x28, 0x24}, {0x0C, 0x0C}, 2, 4, 8, {}},            // color channels
    {{0x2C, 0}, {0x14, 0}, 2, 2, 4, {}},                  // ambient color
    {{0x34, 0x28}, {0x03, 0x03}, 1, 1, 1, {8}},           // how many texture coordinates
    {{0x48, 0x3C}, {0x84, 0x70}, 2, 8, 2, {}},            // texture numbers
    {{0x4C, 0x40}, {0xBC, 0xA8}, 2, 16, 4, {}},           // a stage's inputs
    {{0x38, 0x2C}, {0x28, 0x14}, 2, 8, 4, {}},            // texture coordinates
    {{0x40, 0x34}, {0x48, 0x34}, 2, 8, 0x64, {}},         // texture matrices
    {{0x50, 0x44}, {0xDC, 0xC8}, 2, 4, 8, {}},            // registers
    {{0x54, 0x48}, {0x94, 0x80}, 2, 4, 4, {}},            // constants
    {{0x58, 0x4C}, {0x04, 0x04}, 1, 1, 1, {16}},          // how many stages
    {{0x5C, 0x50}, {0xE4, 0xD0}, 2, 16, 20, {}},          // stages
    {{0x60, 0x54}, {0x104, 0xF0}, 2, 16, 4, {}},          // swap mode of a stage
    {{0x64, 0x58}, {0x124, 0x110}, 2, 4, 4, {3, 3, 3, 3}},// swap tables
    {{0x68, 0x5C}, {0x144, 0x130}, 2, 1, 0x2C, {}},       // fog
    {{0x6C, 0x60}, {0x146, 0x132}, 2, 1, 8, {7, 0, 3, 7}},// alpha compare
    {{0x70, 0x64}, {0x148, 0x134}, 2, 1, 4, {3}},         // blending
    {{0x74, 0x68}, {0x06, 0x06}, 1, 1, 4, {1, 7, 1}},     // depth
    {{0x78, 0x6C}, {0x05, 0x05}, 1, 1, 1, {1}},           // depth before texture
    {{0x7C, 0x70}, {0x07, 0x07}, 1, 1, 1, {1}},           // dither
    {{0x80, 0x74}, {0x14A, 0x136}, 2, 1, 16, {1}},        // bump scale
};

// GX keeps far / (far - near) as a fraction and a shift without a sign. From a quarter down the shift would be below zero, and only a
// near plane behind the camera gives that.
bool fog_fits(const Block& b, uint32_t at) {
    float v[4];  // start, end, near, far
    __builtin_memcpy(v, b.at + at + 4, sizeof v);
    for (float x : v)
        if (!(x > -1e18f && x < 1e18f)) return false;
    if (v[3] == v[2] || v[1] == v[0]) return true;
    const float part = v[3] / (v[3] - v[2]);
    return part <= 0 || part >= 0.25f;
}

uint32_t materials(const Block& b, uint32_t textures) {
    const int old = b.kind == tag("MAT2");
    const uint32_t count = b.u16(8), record = old ? 0x138 : 0x14C;
    b.names(0x14, count);
    if (!count) return 0;
    const uint32_t remap = b.table(0x10, count, 2, "which materials");
    uint32_t records = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t r = b.u16(remap + i * 2);
        if (r + 1 >= records) {
            records = r + 1;
            continue;
        }
        // J3D counts the different ones by the highest so far, and the game makes room for that many.
        uint32_t before = 0;
        while (before < i && b.u16(remap + before * 2) != r) ++before;
        if (before == i) b.bad("a material out of order", i);
    }
    const uint32_t first = b.table(0x0C, records, record, "materials");
    // J3D takes "none" for 255 stages, and for a way to cull that isn't one.
    for (uint32_t m = 0; m < records; ++m)
        if (b.u8(first + m * record + 1) == 0xFF || b.u8(first + m * record + 4) == 0xFF) b.bad("a material without stages or culling", m);
    for (uint32_t n = 0; n < sizeof kLinks / sizeof kLinks[0]; ++n) {
        const Link& l = kLinks[n];
        if (!l.index[old]) continue;
        const uint32_t table = b.u32(l.field[old]);
        for (uint32_t m = 0; m < records; ++m) {
            uint32_t numbers = l.count;
            if (n == kCoords) {
                const uint32_t k = b.u8(first + m * record + kLinks[kTexGens].index[old]);
                numbers = k == 0xFF ? 0 : b.u8(b.u32(kLinks[kTexGens].field[old]) + k);
            }
            for (uint32_t i = 0; i < numbers; ++i) {
                const uint32_t p = first + m * record + l.index[old] + i * l.wide, k = l.wide == 1 ? b.u8(p) : b.u16(p);
                if (k == (l.wide == 1 ? 0xFFu : kNone)) continue;
                if (!table) b.bad("a table", l.field[old]);
                const uint32_t at = table + k * l.record;
                b.need(at, 1, l.record, "a material's number");
                for (uint32_t v = 0; v < 4; ++v)
                    if (l.most[v] && b.u8(at + v) > l.most[v]) b.bad("a material's value", at + v);
                if (n == kFog && !fog_fits(b, at)) b.bad("a material's fog", k);
                if (n == kTexNumbers && b.u16(at) != kNone && b.u16(at) >= textures) b.bad("a material's texture", b.u16(at));
                if (n == kTevOrders && ((b.u8(at) > 7 && b.u8(at) != 0xFF) || (b.u8(at + 1) > 7 && b.u8(at + 1) != 0xFF) || (b.u8(at + 2) > 8 && b.u8(at + 2) != 0xFF)))
                    b.bad("a stage's input", at);
            }
        }
    }
    // As in the loader: an offset right at the name table means there is no indirect data.
    const uint32_t indirect = old ? 0 : b.u32(0x18);
    if (indirect && indirect - b.u32(0x14) > 4) {
        b.table(0x18, count, 0x138, "indirect data");
        for (uint32_t i = 0; i < count; ++i)
            if (b.u8(indirect + i * 0x138) > 1 || b.u8(indirect + i * 0x138 + 1) > 4) b.bad("indirect stages", i);
    }
    return count;
}

uint32_t textures(const Block& b) {
    const uint32_t count = b.u16(8), first = b.table(0x0C, count, 32, "textures");
    b.names(0x10, count);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t p = first + i * 32, image = b.u32(p + 0x1C);
        if (image > b.size || (uintptr_t(b.at) + p + image) % 32) b.bad("a texture's place", i);
        b.need(p + image, 1, sizeof(GxbTexture), "a texture's record");
        if (b.u32(p + image) != GXB_TEX_MAGIC) b.bad("a texture's record", i);
        if (b.u8(p + 0x14) > 5 || b.u8(p + 0x15) > 1 || b.u8(p + 0x11) > 1 || b.u8(p + 0x12) > 1) b.bad("a texture's filter", i);
        if (b.u8(p + 8) && b.u32(p + 0x0C) > b.size - p) b.bad("a texture's palette", i);
    }
    return count;
}

// --- models ---

uint32_t joints(const Block& b) {
    const uint32_t count = b.u16(8);
    if (!count) b.bad("no joints");
    const uint32_t remap = b.table(0x10, count, 2, "which joints");
    for (uint32_t i = 0; i < count; ++i) b.table(0x0C, b.u16(remap + i * 2) + 1, 0x40, "joints");
    b.names(0x14, count);
    return count;
}

uint32_t envelopes(const Block& b, uint32_t joints) {
    const uint32_t count = b.u16(8), sizes = b.table(0x0C, count, 1, "envelope sizes");
    uint32_t total = 0, used = 0;
    // J3D reads one joint for an envelope before it looks at how many there are.
    for (uint32_t i = 0; i < count; ++i) total += b.u8(sizes + i) ? b.u8(sizes + i) : 1;
    const uint32_t which = b.table(0x10, total, 2, "envelope joints");
    b.table(0x14, total, 4, "envelope weights");
    for (uint32_t i = 0; i < total; ++i) {
        const uint32_t joint = b.u16(which + i * 2);
        if (joint >= joints) b.bad("an envelope's joint", joint);
        used = joint + 1 > used ? joint + 1 : used;
    }
    b.table(0x18, used, 48, "inverse matrices");
    return count;
}

uint32_t draw_matrices(const Block& b, uint32_t joints, uint32_t envelopes) {
    const uint32_t stored = b.u16(8);
    if (stored < envelopes) b.bad("fewer matrices than envelopes", stored);
    const uint32_t flags = b.table(0x0C, stored, 1, "matrix kinds"), which = b.table(0x10, stored, 2, "matrices");
    // The envelopes are there twice, and J3D drops the second time. From the first envelope on it takes all for envelopes.
    bool blended = false;
    uint32_t whole = 0;
    for (uint32_t i = 0; i < stored - envelopes; ++i) {
        const uint32_t kind = b.u8(flags + i), n = b.u16(which + i * 2);
        blended |= kind == 1;
        whole += !blended;
        if (kind > 1 || (kind && n >= envelopes) || (!kind && n >= joints) || (blended && n >= envelopes)) b.bad("a matrix", i);
    }
    // It writes one number for each envelope after those of the whole matrices, into a list with room for all matrices.
    if (whole + envelopes > stored - envelopes) b.bad("fewer blended matrices than envelopes", whole);
    return stored - envelopes;
}

// J3D walks this list with itself for each level and hangs its joints, materials and shapes together as it goes: anything there twice
// would make a circle, and everything has to have something to hang on.
void hierarchy(const Block& b, const uint32_t counts[3]) {
    // J3D's functions call themselves here, on a thread with 64 KB of stack when a scene is built: makeHierarchy() for each level, with
    // 48 bytes, and recursiveCalc() from a joint to its first child and to its next sibling, with 136. So 12 KB and 34 KB at most, never
    // both at once. The Wii has no limit; the disc's deepest model needs more than 64 levels.
    constexpr uint32_t kDepth = 256, kChain = 256, kMost = 4096;
    uint8_t seen[3][kMost / 8];
    __builtin_memset(seen, 0, sizeof seen);
    uint32_t p = b.table(0x14, 1, 4, "hierarchy"), level = 0, placed[3] = {};
    bool owner[kDepth + 1] = {}, joint[kDepth + 1] = {}, material[kDepth + 1] = {};
    uint16_t chain[kDepth + 1] = {};  // how deep recursiveCalc() is at the last joint of a level
    for (;; p += 4) {
        const uint32_t kind = b.u16(p), n = b.u16(p + 2);
        if (!kind) break;
        if (kind == 1) {
            if (level == kDepth) b.bad("levels", level);
            ++level;
            owner[level] = joint[level - 1] || owner[level - 1], joint[level] = false, material[level] = false, chain[level] = chain[level - 1];
            continue;
        }
        if (kind == 2) {
            if (!level) b.bad("levels", level);
            // A joint's materials hang on it by the level inside; the shape follows its material there.
            --level;
            continue;
        }
        if (kind < 0x10 || kind > 0x12) b.bad("a kind of node", kind);
        const uint32_t which = kind - 0x10;
        if (n >= counts[which] || n >= kMost) b.bad("a node's number", n);
        if (seen[which][n / 8] >> (n % 8) & 1) b.bad("a node twice", n);
        seen[which][n / 8] |= uint8_t(1u << (n % 8)), ++placed[which];
        if (!which) {
            if (++chain[level] > kChain) b.bad("joints that hang on each other", n);
            joint[level] = true;
        }
        else if (!owner[level]) b.bad("a node without a joint", n);
        else if (which == 1) material[level] = true;
        else if (!material[level]) {
            // A shape may be a level below its material.
            uint32_t l = level;
            while (l && !material[l]) --l;
            if (!l) b.bad("a shape without a material", n);
        }
    }
    if (!joint[0]) b.bad("no joint");
    // J3D makes a shape when it comes to its node, and looks for a joint and a shape in every material.
    if (placed[1] != counts[1] || placed[2] != counts[2]) b.bad("materials or shapes that nothing has", placed[1]);
}

// --- animations ---

// Tracks read pools of numbers. A pool's offset is at `field`, a number has `size` bytes.
struct Pool { uint32_t field, size; };

void track(const Block& b, uint32_t p, bool keys, const Pool& pool) {
    const uint32_t count = b.u16(p), first = b.u16(p + 2);
    uint32_t values = count;
    if (!keys) {
        // Without values J3D takes the one before the track's first.
        if (!count && !first) b.bad("a track without values", p);
        values = count ? count : 1;
    }
    if (keys && count > 1) values = count * (b.u16(p + 4) ? 4 : 3);
    if (!values) return;
    const uint32_t at = b.table(pool.field, 1, pool.size, "a pool");
    b.need(at + first * pool.size, values, pool.size, "a track");
}
void targets(const Block& b, uint32_t ids, uint32_t names, uint32_t count) {
    b.table(ids, count, 2, "materials");
    if (count || b.u32(names)) b.names(names, count);
}
void moves(const Block& b, uint32_t table, uint32_t tracks, bool keys, uint32_t pools, bool flat) {
    const uint32_t each = keys ? 6 : 4, at = b.table(table, tracks * 3, each, "tracks");
    const Pool pool[3] = {{pools, 4}, {pools + 4, 2}, {pools + 8, 4}};
    for (uint32_t t = 0; t < tracks; ++t)
        for (uint32_t i = 0; i < 3; ++i)
            if (!flat || (i == 1) == (t % 3 == 2)) track(b, at + (t * 3 + i) * each, keys, pool[i]);
}
void colors(const Block& b, uint32_t table, uint32_t count, bool keys, uint32_t pools, bool number) {
    const uint32_t each = keys ? 6 : 4, record = each * 4 + (number ? 4 : 0), at = b.table(table, count, record, "colors");
    for (uint32_t n = 0; n < count; ++n) {
        for (uint32_t i = 0; i < 4; ++i) track(b, at + n * record + i * each, keys, {pools + i * 4, keys ? 2u : 1u});
        if (number && b.u8(at + n * record + 24) > 3) b.bad("a register", n);
    }
}
// The table whose offset is at `field` doesn't touch these bytes.
void apart(const Block& b, uint32_t field, uint32_t bytes, uint32_t other, uint32_t other_bytes) {
    const uint32_t at = b.u32(field);
    if (bytes && other_bytes && at < other + other_bytes && other < at + bytes) b.bad("a table inside another", at);
}
void single(const Block& b, uint32_t record, bool keys, const Pool& pool) {
    const uint32_t count = b.u16(0x0C), at = b.table(0x10, count, record, "tracks");
    for (uint32_t n = 0; n < count; ++n) track(b, at + n * record, keys, pool);
}

struct Kind { uint32_t file, block; };
constexpr Kind kKinds[] = {{tag("bck1"), tag("ANK1")}, {tag("bca1"), tag("ANF1")}, {tag("btk1"), tag("TTK1")}, {tag("brk1"), tag("TRK1")},
                           {tag("bpk1"), tag("PAK1")}, {tag("bpa1"), tag("PAF1")}, {tag("btp1"), tag("TPT1")}, {tag("bva1"), tag("VAF1")},
                           {tag("blk1"), tag("CLK1")}, {tag("bla1"), tag("CLF1")}, {tag("bxk1"), tag("VCK1")}, {tag("bxa1"), tag("VCF1")}};

void animation(const Block& b) {
    // Turns are stored shifted down by this much.
    if ((b.kind == tag("ANK1") || b.kind == tag("TTK1")) && b.u8(9) > 15) b.bad("how its turns are stored", b.u8(9));
    switch (b.kind) {
    case tag("ANK1"):
    case tag("ANF1"):
        b.need(0, 1, 0x24, "its header");
        return moves(b, 0x14, b.u16(0x0C) * 3, b.kind == tag("ANK1"), 0x18, false);
    case tag("TTK1"):
        b.need(0, 1, 0x60, "its header");
        // The second set is for post matrices.
        for (uint32_t set = 0; set < 2; ++set) {
            const uint32_t tracks = b.u16(set ? 0x34 : 0x0C), count = tracks / 3, f = set ? 0x3C : 0x14;
            if (tracks % 3) b.bad("tracks", tracks);
            moves(b, f, tracks, true, f + 0x14, true);
            targets(b, f + 4, f + 8, count);
            const uint32_t which = b.table(f + 0x0C, count, 1, "matrices");
            for (uint32_t i = 0; i < count; ++i)
                if (b.u8(which + i) > 7 && b.u8(which + i) != 0xFF) b.bad("a matrix", i);
            b.table(f + 0x10, tracks, 4, "centers");
        }
        return;
    case tag("PAK1"):
    case tag("PAF1"):
        b.need(0, 1, 0x34, "its header");
        colors(b, 0x18, b.u16(0x0E), b.kind == tag("PAK1"), 0x24, false);
        return targets(b, 0x1C, 0x20, b.u16(0x0E));
    case tag("TRK1"):
        b.need(0, 1, 0x58, "its header");
        colors(b, 0x20, b.u16(0x0C), true, 0x38, true), targets(b, 0x28, 0x30, b.u16(0x0C));
        colors(b, 0x24, b.u16(0x0E), true, 0x48, true), targets(b, 0x2C, 0x34, b.u16(0x0E));
        return;
    case tag("TPT1"): {
        b.need(0, 1, 0x20, "its header");
        single(b, 8, false, {0x14, 2});
        const uint32_t count = b.u16(0x0C), at = b.u32(0x10);
        for (uint32_t i = 0; i < count; ++i)
            if (b.u8(at + i * 8 + 4) > 7) b.bad("a texture's place", i);
        return targets(b, 0x18, 0x1C, count);
    }
    case tag("VAF1"):
        b.need(0, 1, 0x18, "its header");
        return single(b, 4, false, {0x14, 1});
    case tag("CLK1"):
    case tag("CLF1"):
        b.need(0, 1, 0x18, "its header");
        return single(b, b.kind == tag("CLK1") ? 6 : 4, b.kind == tag("CLK1"), {0x14, 4});
    case tag("VCK1"):
    case tag("VCF1"):
        b.need(0, 1, 0x40, "its header");
        for (uint32_t set = 0; set < 2; ++set) {
            const uint32_t count = b.u16(0x0C + set * 2), field = set * 4, each = b.kind == tag("VCK1") ? 24 : 16;
            colors(b, 0x18 + field, count, b.kind == tag("VCK1"), 0x30, false);
            // Which vertices a track colors: how many, and the first in a list of numbers. J3D writes an address over the second one, so
            // a file that is opened twice ends here, and nothing that was checked may be in the same place.
            const uint32_t at = b.table(0x20 + field, count, 8, "colored vertices");
            for (uint32_t i = 0; i < count; ++i) {
                const uint32_t many = b.u16(at + i * 8), first = b.u32(at + i * 8 + 4), list = b.table(0x28 + field, many, 2, "a list of vertices");
                if (!many) continue;
                if (first > b.size / 2) b.bad("a list of vertices", first);
                b.need(list + first * 2, many, 2, "a list of vertices");
                for (uint32_t other = 0; other < 2; ++other) apart(b, 0x20 + other * 4, b.u16(0x0C + other * 2) * 8, list + first * 2, many * 2);
            }
            apart(b, 0x20 + field, count * 8, 0, 0x40);
            apart(b, 0x20, b.u16(0x0C) * 8, b.u32(0x18 + field), count * each);
            apart(b, 0x24, b.u16(0x0E) * 8, b.u32(0x18 + field), count * each);
            if (set) apart(b, 0x20, b.u16(0x0C) * 8, at, count * 8);
        }
        return;
    default:
        return;
    }
}

}  // namespace

void check_model(const void* data) {
    const File file(data, tag("J3D2"));
    uint32_t kind;
    __builtin_memcpy(&kind, file.data + 4, 4);
    const Block pictures = file.find(tag("TEX1")), stuff = file.find(kind == tag("bmd2") ? tag("MAT2") : tag("MAT3"));
    const uint32_t texture_count = pictures.size ? textures(pictures) : 0;
    if (kind == tag("bmt3")) {
        if (stuff.size) materials(stuff, texture_count);
        return;
    }
    uint32_t counts[3];
    counts[0] = joints(file.must(tag("JNT1")));
    counts[1] = stuff.size ? materials(stuff, texture_count) : 0;
    const Block envelope = file.find(tag("EVP1")), drawn = file.find(tag("DRW1")), shape = file.must(tag("MSH1"));
    const uint32_t matrices = drawn.size ? draw_matrices(drawn, counts[0], envelope.size ? envelopes(envelope, counts[0]) : 0) : 0;
    shape.need(32, 1, sizeof(GxbMesh), "its header");
    // Its own numbers were checked when the file was loaded, before the addresses came in (src/sdk/dvd/archive.h).
    const GxbMesh* mesh = reinterpret_cast<const GxbMesh*>(shape.at + 32);
    if (mesh->magic != GXB_MESH_MAGIC || !mesh->rt_gpu_base || !mesh->rt_cmd_base) shape.bad("its vertices aren't loaded");
    if (mesh->draw_mtx_count > matrices) shape.bad("more matrices than the model has", mesh->draw_mtx_count);
    counts[2] = mesh->shape_count;
    const Block info = file.must(tag("INF1"));
    info.need(0, 1, 0x18, "its header");
    // Which rules its joints scale by, then J3D's switches: models without matrices of their own (0x10, 0x100) need a loader that asks
    // for them, and the game's doesn't.
    if ((info.u16(8) & 15) > 2 || info.u16(8) & 0x110) info.bad("its flags", info.u16(8));
    hierarchy(info, counts);
}

void check_animation(const void* data) {
    const File file(data, tag("J3D1"));
    uint32_t kind;
    __builtin_memcpy(&kind, file.data + 4, 4);
    for (const Kind& k : kKinds)
        if (k.file == kind) return animation(file.must(k.block));
}

void check_one_batch(const char* model, unsigned batches) {
    if (batches != 1) gxb_fatal("%s is drawn by hand and has %u batches (docs/mesh-format.md)", model, batches);
}

void check_texture(unsigned texture, unsigned count) {
    if (texture >= count) gxb_fatal("an animation gives a material texture %u and the model has %u", texture, count);
}

}  // namespace gxb::model

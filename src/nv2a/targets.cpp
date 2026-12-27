// SPDX-License-Identifier: GPL-3.0-or-later
//
// GXCopyTex: the picture so far becomes a texture. The copies live in one block of memory, the pool, and are found again by
// the game's pointer. docs/renderer.md, "Screen copies", has the table of what the game copies and what each becomes.
//
// The color buffer is read as a linear texture and drawn into linear memory, because the chip's 2D engine would need
// Direct3D's object bindings. From Prime-X's efb_copy_gpu (GPL-3.0-or-later): waiting for idle before and after, window clips
// whose far edge is inside, brightness in one combiner stage. The surface is sent as Direct3D's own SetRenderTarget does it: pitch and
// places twice, with a wait between, against a fault of the hardware, and the format last. The depth half of a linear surface stays
// the screen's: it is always large enough, and with depth off nothing touches it. A swizzled one has to have as many bits for depth as
// for color, though there is none: the console stopped at 565 with Z24S8 (G17), and Direct3D (RXDK-Libs, GetSurfaceFormat) says so.
#include "gx/vp/vp_ops.h"
#include "nv2a/nv2a.h"

#include <string.h>

namespace gxb {
namespace nv2a {

namespace {

// --- what is kept of the picture ---------------------------------------------------------------------
// A copy never has more bits than GX's own. The one that has fewer is a whole screen of RGBA8, which the game takes to put the
// picture back later and never reads the alpha of: two of those would not fit beside the screen's own copy.
struct Look {
    uint8_t bytes;            // per pixel
    uint8_t surface;          // NV097_SET_SURFACE_FORMAT's color half; the one line to change if a console can't draw into one
    uint8_t texture;          // the linear texture that reads it back
};
constexpr Look k565 = {2, 0x3, 0x11}, k8888 = {4, 0x8, 0x12}, k8 = {1, 0x9, 0x1B}, k88 = {2, 0xA, 0x20};

struct Plan {
    Look look;
    uint32_t weights;         // of red, green, blue in the value kept, 0xRRGGBB
    uint32_t alpha;           // the channels that get alpha instead of the value
    uint32_t offset;          // added to the value
    bool color;               // the three colors as they are; the fields above but look mean nothing
    bool opaque, dither;
    bool nothing;             // zero everywhere: depth
};
constexpr uint32_t kBright = 0x428119, kSixteen = 0x101010;       // GX's (66 r + 129 g + 25 b) / 256 + 16
// The 8-bit formats write one value to all channels, so it doesn't matter which of them the surface takes. Of the 16-bit one
// blue is the low byte, intensity, and green the high one, alpha.
Plan plan_for(uint8_t format, uint32_t width, uint32_t height) {
    if (format & 0x10) return {k8, 0, 0, 0, false, true, false, true};
    switch (format) {
    case 0x00: case 0x01: return {k8, kBright, 0, kSixteen, false, true, false, false};              // I4, I8
    case 0x02: case 0x03: return {k88, kBright, 0x00FF00, 0x100010, false, true, false, false};      // IA4, IA8
    case 0x20: case 0x28: return {k8, 0xFF0000, 0, 0, false, true, false, false};                    // R4, R8
    case 0x22: case 0x23: return {k88, 0xFF0000, 0x00FF00, 0, false, true, false, false};            // RA4, RA8
    case 0x27: return {k8, 0, 0xFFFFFF, 0, false, true, false, false};                               // A8
    case 0x29: return {k8, 0x00FF00, 0, 0, false, true, false, false};                               // G8
    case 0x2A: return {k8, 0x0000FF, 0, 0, false, true, false, false};                               // B8
    case 0x04: return {k565, 0, 0, 0, true, true, false, false};
    }
    if (width * height * 4 > config.copies_bytes / 2) return {k565, 0, 0, 0, true, true, true, false};
    return {k8888, 0, 0, 0, true, false, false, false};
}

// --- the pool ----------------------------------------------------------------------------------------
enum { kCopies = 32 };
struct Entry {
    float s, t;               // the coordinates where the picture ends, as the texture unit counts them
    const void* dest;         // the game's pointer, NULL when free
    uint32_t at, bytes;       // in config.copies
    uint32_t frame;           // written or read last
    uint32_t turn;            // the same, finer: counts every use
    uint32_t made;            // frame it was written in
    bool read;                // since it was written
    GxbTexture record;
};
Entry entries[kCopies];
// Copies that draws bend, by the game's pointer. The chip's bump matrix ends at 8, in the texture's own coordinates, which are
// pixels in a linear one. So these are made swizzled, where 1 is the whole picture, unless bend_copy says no.
struct Bends {
    const void* dest;
    bool said;                // by the game's code: this copy is for bending
    bool on;                  // said so, or a draw has bent it by more than 8 pixels since
} bends[4];
uint32_t next_bends;
Bends& bends_of(const void* dest) {
    for (Bends& b : bends)
        if (b.dest == dest) return b;
    Bends& b = bends[next_bends++ % 4];
    return b = {dest, false, false}, b;
}
bool is_bent(const void* dest) {
    for (const Bends& b : bends)
        if (b.dest == dest) return b.on;
    return false;
}
uint32_t turns;
bool told_depth, told_full, told_none, told_outside, told_early, told_unread;

uint32_t frame() { return last.number + 1; }
void use(Entry& e) { e.frame = frame(), e.turn = ++turns; }

bool free_at(uint32_t at, uint32_t bytes) {
    for (const Entry& e : entries)
        if (e.dest && at < e.at + e.bytes && e.at < at + bytes) return false;
    return true;
}
// Large copies from the bottom up, small ones from the top down, so that small ones don't cut the room for large ones
bool place(uint32_t bytes, uint32_t* at) {
    const uint32_t size = config.copies_bytes;
    if (bytes > size) return false;
    const bool low = bytes > size / 8;
    uint32_t best = low ? 0 : size - bytes;
    bool found = free_at(best, bytes);
    if (!found)
        for (const Entry& e : entries) {
            if (!e.dest || (low ? e.at + e.bytes + bytes > size : e.at < bytes)) continue;
            const uint32_t next = low ? e.at + e.bytes : e.at - bytes;
            if ((!found || (low ? next < best : next > best)) && free_at(next, bytes)) best = next, found = true;
        }
    *at = best;
    return found;
}

void once(bool& told, const char* what, const gx::Copy& c) {
    if (!told) log_line("copy: %s (%u x %u, format %u); logged once", what, c.w, c.h, c.format);
    told = true;
}

// Who makes room: what this picture hasn't used, oldest first; then what it has both made and read, for a picture may take more
// copies than fit at once and be done with each after a draw; last what it read from an earlier picture, because that one can't
// be taken again: the pause's, or a blur's. What it has yet to read never goes.
Entry* victim() {
    Entry* best[3] = {};
    for (Entry& e : entries) {
        if (!e.dest || (e.frame == frame() && !e.read)) continue;
        Entry*& to = best[e.frame != frame() ? 0 : e.made == frame() ? 1 : 2];
        if (!to || turns - e.turn > turns - to->turn) to = &e;
    }
    return best[0] ? best[0] : best[1] ? best[1] : best[2];
}

// The entry for this copy, with enough memory. What an entry held may be given away while the GPU still draws with it: the
// copy that overwrites it comes later in the push buffer.
Entry* entry_for(const gx::Copy& c, uint32_t bytes) {
    Entry* mine = nullptr;
    for (Entry& e : entries)
        if (e.dest == c.dest) mine = &e;
    if (mine && mine->bytes >= bytes) return mine;
    if (mine) mine->dest = nullptr;
    for (;;) {
        Entry* free = nullptr;
        for (Entry& e : entries)
            if (!e.dest) free = &e;
        uint32_t at;
        if (free && place(bytes, &at)) {
            free->dest = c.dest, free->at = at, free->bytes = bytes;
            uint32_t held = 0;
            for (const Entry& e : entries) held += e.dest ? e.bytes : 0;
            if (held > most.copies_bytes) most.copies_bytes = held;
            return free;
        }
        Entry* const v = victim();
        if (!v) return nullptr;
        if (v->frame == frame()) once(told_early, "one that this picture has read makes room", c), most.copies_early++;
        v->dest = nullptr;
    }
}

// --- the commands --------------------------------------------------------------------------------------
struct Words {
    uint32_t* p;
    void put(uint32_t method, uint32_t v) { *p++ = 1u << 18 | method, *p++ = v; }
    void run(uint32_t method, uint32_t n) { *p++ = n << 18 | method; }
    void f(float v) { memcpy(p++, &v, 4); }
};

void surface(Words& w, const Surfaces& s) {
    for (int twice = 0; twice < 2; twice++) {
        w.put(0x020C, s.color_pitch | s.depth_pitch << 16);
        w.put(0x0210, s.color);
        w.put(0x0214, s.depth);
        w.put(0x0100, 0);                 // NO_OPERATION
        w.put(0x0110, 0);                 // WAIT_FOR_IDLE
    }
    w.put(0x0200, static_cast<uint32_t>(s.width) << 16);
    w.put(0x0204, static_cast<uint32_t>(s.height) << 16);
    w.put(0x0208, s.format);
}

struct Source {
    uint32_t gpu, format, pitch, rect;
    float x, y, w, h;         // as the texture unit counts them
};

// across, down: how much of `to` the picture fills. The rest repeats its edge, as a clamped texture would
void draw(const Source& from, const Surfaces& to, const Plan& plan, const Surfaces& screen, uint32_t across, uint32_t down) {
    const uint32_t width = to.width, height = to.height;
    Words w = {config.gpu.begin(gx::kMaxRoom)};
    w.put(0x0110, 0);                     // WAIT_FOR_IDLE: the picture is in memory
    static const uint16_t off[] = {0x02A4, 0x02B4, 0x0300, 0x0304, 0x0308, 0x030C, 0x0314, 0x032C, 0x035C,
                                   0x17BC, 0x1B4C, 0x1B8C, 0x1BCC, 0x1E78};
    for (uint16_t m : off) w.put(m, 0);   // fog, clip type, tests, blending, culling, lighting, depth writes, units 1 to 3
    surface(w, to);                       // no depth any more
    for (uint32_t i = 0; i < 8; i++) w.put(0x02C0 + i * 4, (width - 1) << 16), w.put(0x02E0 + i * 4, (height - 1) << 16);
    w.put(0x0310, plan.dither);
    w.put(0x0358, 0x01010101);

    w.put(0x1B00, from.gpu);
    w.put(0x1B04, from.format);
    w.put(0x1B08, 0x00030303);
    w.put(0x1B0C, 0x4003FFC0);
    w.put(0x1B14, 0x02022000);            // linear; between four pixels at half size, in the middle of one at full
    if (from.rect) w.put(0x1B10, from.pitch << 16), w.put(0x1B1C, from.rect);      // only of a linear one: the chip refuses 0
    w.put(0x1E70, 1);                     // unit 0: a 2D texture

    w.put(0x0A60, plan.weights);
    w.put(0x0260, 0), w.put(0x0AA0, 0);
    w.put(0x0AC0, 0x08010000);            // R0 = T0 . C0
    w.put(0x1E40, 0x000820C0);
    w.put(0x1E60, 1);
    w.put(0x1E20, plan.alpha), w.put(0x1E24, plan.offset);
    // color: T0. A value: alpha where FC0 is one, R0 elsewhere, plus FC1. Depth: nothing.
    w.put(0x0288, plan.nothing ? 0 : plan.color ? 0x00000008 : 0x01180C02);
    w.put(0x028C, plan.opaque ? 0x3000 : 0x1800);

    // oPos = v0, oT0 = v9: pixels and texels, no constants
    w.put(0x1E94, 6);
    w.put(0x1E98, 0);
    w.put(0x1E9C, 0);
    for (int i = 0; i < 2; i++) {
        vp::Insn in = {};
        in.mac = vp::MAC_MOV, in.s[0] = vp::V(i ? 9 : 0);
        in.out = static_cast<uint8_t>(i ? vp::O_T0 : vp::O_POS), in.omask = vp::MXYZW;
        w.run(0x0B00, 4);
        vp::encode(in, w.p);
        if (i) w.p[3] |= 1;               // FINAL
        w.p += 4;
    }
    w.put(0x1EA0, 0);
    for (uint32_t i = 0; i < 16; i++) w.put(0x1760 + i * 4, GXB_NV_OFF);
    // The picture, then the strips beside and below it: all of a strip reads the middle of the last texel
    const float last_x = from.x + from.w * (1 - 0.5f / static_cast<float>(across)), last_y = from.y + from.h * (1 - 0.5f / static_cast<float>(down));
    for (uint32_t part = 0; part < 4; part++) {
        const bool right = part & 1, below = part & 2;
        if ((right && across == width) || (below && down == height)) continue;
        const float x[2] = {static_cast<float>(right ? across : 0), static_cast<float>(right ? width : across)},
                    y[2] = {static_cast<float>(below ? down : 0), static_cast<float>(below ? height : down)},
                    s[2] = {right ? last_x : from.x, right ? last_x : from.x + from.w}, t[2] = {below ? last_y : from.y, below ? last_y : from.y + from.h};
        w.put(0x17FC, 6);                 // a triangle strip
        for (uint32_t i = 0; i < 4; i++) {
            w.run(0x1A00 + 9 * 16, 4);    // SET_VERTEX_DATA4F of v9; v0's sends the vertex
            w.f(s[i & 1]), w.f(t[i >> 1]), w.f(0), w.f(1);
            w.run(0x1A00, 4);
            w.f(x[i & 1]), w.f(y[i >> 1]), w.f(0), w.f(1);
        }
        w.put(0x17FC, 0);
    }
    w.put(0x0110, 0);                     // in memory before anything reads it
    surface(w, screen);
    config.gpu.end(w.p);
    gx::gx_state_lost();
    count_copy(width * height);
}

Entry* find(const void* image) {
    for (Entry& e : entries)
        if (e.dest && e.dest == image) return &e;
    return nullptr;
}

// Memory and a texture record for a picture that is about to be drawn
Entry* hold(const gx::Copy& c, Look& look, uint32_t width, uint32_t height, bool may_swizzle) {
    uint32_t pitch = (width * look.bytes + 63) & ~63u, bytes = pitch * height, x = 0, y = 0;
    if (bend_copy != BEND_LINEAR && may_swizzle && look.texture == k565.texture && width <= 1024 && height <= 512 && is_bent(c.dest)) {
        while (1u << x < width) x++;
        while (1u << y < height) y++;
        // The screen would be 1024 x 512, and the pool has no room for that beside a picture's other copies. So 640 columns are
        // made to fit in 512, a little softer, which a bent picture hardly shows, and all of it is smaller than a linear one
        if (2u << (x + y) > bytes) x--;
        if (bend_copy == BEND_8888) look = k8888;
        bytes = static_cast<uint32_t>(look.bytes) << (x + y);
    }
    const bool whole = 1u << x < width;     // made to fit
    Entry* const e = entry_for(c, (bytes + 127) & ~127u);        // the next one is a texture too, on a multiple of 128
    if (!e) return once(told_full, "out of memory", c), nullptr;
    use(*e), e->read = false, e->made = frame();

    GxbTexture& t = e->record;
    t = GxbTexture{};
    t.magic = GXB_TEX_MAGIC, t.version = GXB_TEX_VERSION, t.levels = 1;
    t.flags = GXB_TEX_LINEAR | (look.texture == 0x11 ? 0u : static_cast<uint32_t>(GXB_TEX_HAS_ALPHA));
    t.nv_format = 0x00010029u | static_cast<uint32_t>(look.texture) << 8;
    t.nv_control1 = pitch << 16;
    t.nv_image_rect = width << 16 | height;
    t.rt_gpu_address = config.copies_gpu + e->at;
    t.pixel_size = bytes;
    e->s = static_cast<float>(width), e->t = static_cast<float>(height);
    t.width = static_cast<uint16_t>(width), t.height = static_cast<uint16_t>(height);
    // Coordinates of 0..1 are over what the game believes it has. The screen may end before that: the rest repeats the edge
    t.src_width = c.full_w && !c.from ? c.full_w : t.width, t.src_height = c.full_h && !c.from ? c.full_h : t.height;
    t.gx_format = c.format, t.gx_palette = 0xFF;
    if (x) {
        t.flags = GXB_TEX_PADDED | (t.flags & ~static_cast<uint32_t>(GXB_TEX_LINEAR));
        t.nv_format = 0x00010029u | (look.bytes == 4 ? 0x06u : 0x05u) << 8 | x << 20 | y << 24;       // A8R8G8B8, R5G6B5
        t.nv_control1 = t.nv_image_rect = 0;
        // src_width / width is what coordinates of 0..1 are multiplied by
        if (!whole) t.width = static_cast<uint16_t>(1u << x);
        t.height = static_cast<uint16_t>(1u << y);
        e->s = whole ? 1.0f : static_cast<float>(width) / static_cast<float>(1u << x), e->t = static_cast<float>(height) / static_cast<float>(1u << y);
    }
    return e;
}
Surfaces surface_of(const Entry& e, const Look& look, const Surfaces& screen) {
    Surfaces to = screen;
    to.color = e.record.rt_gpu_address, to.color_pitch = e.record.nv_control1 >> 16;
    to.format = (screen.format & ~15u) | look.surface;
    to.width = e.record.width, to.height = e.record.height;
    if (!(e.record.flags & GXB_TEX_LINEAR)) {
        // By its sides' logarithms. Pitch, depth's place and format are Direct3D's when a target has no depth buffer
        const uint32_t x = e.record.nv_format >> 20 & 15, y = e.record.nv_format >> 24 & 15;
        to.format = look.surface | (look.bytes == 4 ? 0x20u : 0x10u) | 2u << 8 | x << 16 | y << 24;       // Z24S8, Z16
        to.width = static_cast<uint16_t>(1u << x), to.height = static_cast<uint16_t>(1u << y);
        to.color_pitch = to.depth_pitch = to.width * look.bytes, to.depth = 0;
    }
    return to;
}

}  // namespace

bool read_depth;
BendCopy bend_copy = BEND_565;

void copy_reset() {
    memset(entries, 0, sizeof entries);
    turns = 0;
    memset(bends, 0, sizeof bends);
    told_depth = told_full = told_none = told_outside = told_early = told_unread = false;
}

const GxbTexture* copy_find(const gx::TexQuery& q) {
    Entry* const e = find(q.image);
    if (!e) return nullptr;
    use(*e), e->read = true;
    return &e->record;
}

void copy_done(const void* image) {
    if (Entry* const e = find(image)) e->dest = nullptr;
}

void copy_bends(const void* image, bool yes) {
    Bends& b = bends_of(image);
    if (b.said != yes) b.said = b.on = yes;       // the same said again doesn't change what a draw has found out since
}

bool copy_bent_far(uint32_t gpu) {
    if (bend_copy == BEND_LINEAR) return false;
    for (const Entry& e : entries) {
        if (!e.dest || e.record.rt_gpu_address != gpu || !(e.record.flags & GXB_TEX_LINEAR) || e.record.nv_format >> 8 != (0x00010029u >> 8 | k565.texture)) continue;
        Bends& b = bends_of(e.dest);
        if (b.on) return true;
        b.on = true;
        log_line("copy: %u x %u, format %u, is bent by more than 8 pixels: from the next one on with coordinates of 0 to 1", e.record.width, e.record.height,
                 e.record.gx_format);
        return true;
    }
    return false;
}

void copy_forget(uintptr_t start, uint32_t bytes) {
    for (Entry& e : entries)
        if (e.dest && reinterpret_cast<uintptr_t>(e.dest) - start < bytes) e.dest = nullptr;
}

void copy_texture(const gx::Copy& c) {
    if (!config.copies) return once(told_none, "no memory was set aside", c);
    Surfaces screen;
    config.gpu.surfaces(&screen);
    Source from = {screen.color, 0x00011229, screen.color_pitch, static_cast<uint32_t>(screen.width) << 16 | screen.height,
                   static_cast<float>(c.x), static_cast<float>(c.y), 0, 0};
    uint32_t width, height;
    Entry* source = nullptr;
    if (c.from) {                         // another copy, made to fit
        source = find(c.from);
        if (!source) return once(told_unread, "the copy to copy from is gone", c);
        const GxbTexture& s = source->record;
        from = {s.rt_gpu_address, s.nv_format, s.nv_control1 >> 16, s.nv_image_rect, 0, 0, source->s, source->t};
        width = c.tex_w, height = c.tex_h;
        use(*source), source->read = false;   // so that it doesn't make room for its own copy
    } else {
        const uint32_t step = c.half ? 2 : 1;
        width = c.w / step, height = c.h / step;
        from.w = static_cast<float>(width * step), from.h = static_cast<float>(height * step);
    }
    if (!width || !height) return once(told_outside, "all of it is outside the screen", c);
    Plan plan = plan_for(c.format, width, height);
    if (plan.nothing && read_depth && !c.from) {
        // As a picture of 32-bit colors, the highest 8 of the 24 bits of depth are alpha
        const Look look = plan.look;
        plan = plan_for(0x27, width, height);
        plan.look = look;
        from.gpu = screen.depth, from.pitch = screen.depth_pitch;
    } else if (plan.nothing) {
        // The game's effects don't ask: src/fx/post sorts by depth while it draws. For anyone else zero is "as near as can be". One
        // line of texels, clamped, is as good as a whole screen of them.
        once(told_depth, "depth reads as near everywhere", c);
        width = 16, height = 1;
    }
    Entry* const e = hold(c, plan.look, width, height, true);
    if (source) source->read = true;
    if (!e) return;
    const Surfaces to = surface_of(*e, plan.look, screen);
    const bool linear = e->record.flags & GXB_TEX_LINEAR;
    draw(from, to, plan, screen, linear ? to.width : static_cast<uint32_t>(e->s * to.width), linear ? to.height : static_cast<uint32_t>(e->t * to.height));
}

// Drawing into the pool. The depth half stays the screen's, as for a copy: the caller draws without depth.
bool copy_into(const gx::Copy* c) {
    Surfaces to;
    config.gpu.surfaces(&to);
    if (c) {
        if (!config.copies) return once(told_none, "no memory was set aside", *c), false;
        Look look = plan_for(c->format, c->tex_w, c->tex_h).look;
        Entry* const e = hold(*c, look, c->tex_w, c->tex_h, false);
        if (!e) return false;
        to = surface_of(*e, look, to);
        count_copy(0);
    }
    Words w = {config.gpu.begin(64)};
    w.put(0x0110, 0);                     // WAIT_FOR_IDLE: what this will read, or what read what was here, is done
    surface(w, to);
    config.gpu.end(w.p);
    return true;
}

}  // namespace nv2a
}  // namespace gxb

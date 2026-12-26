// SPDX-License-Identifier: GPL-3.0-or-later
//
// GXCopyTex: the picture so far becomes a texture. Color only, at full or half size. G08 builds the rest on this:
// depth, shared targets, effects that need fewer copies.
//
// The color buffer is read as a linear texture and drawn into linear memory, because the chip's 2D engine would need
// Direct3D's object bindings. From Prime-X's efb_copy_gpu (GPL-3.0-or-later): waiting for idle before and after,
// giving the unused depth half the target's own memory, window clips whose far edge is inside. Direct3D's own
// SetRenderTarget sends the surface twice, with a wait between, against a fault of the hardware; so does this.
#include "gx/vp/vp_ops.h"
#include "nv2a/nv2a.h"

#include <string.h>

namespace gxb {
namespace nv2a {

namespace {

enum { kCopies = 16 };
struct Entry {
    const void* dest;         // the game's pointer, NULL when free
    uint32_t at, bytes;       // in config.copies
    uint32_t used;            // frame
    GxbTexture record;
};
Entry entries[kCopies];
uint32_t frame() { return last.number + 1; }
bool told_depth, told_full, told_none;

// The first gap of this size between the entries in use
bool place(uint32_t bytes, uint32_t* at) {
    uint32_t from = 0;
    for (bool moved = true; moved;) {
        moved = false;
        for (const Entry& e : entries)
            if (e.dest && from < e.at + e.bytes && e.at < from + bytes) from = e.at + e.bytes, moved = true;
    }
    *at = from;
    return from + bytes <= config.copies_bytes;
}

// The entry for this destination, with enough memory. What an entry held may be given away while the GPU still draws
// with it: the copy that overwrites it comes later in the push buffer.
Entry* entry_for(const void* dest, uint32_t bytes) {
    Entry* mine = nullptr;
    for (Entry& e : entries)
        if (e.dest == dest) mine = &e;
    if (mine && mine->bytes >= bytes) return mine;
    if (mine) mine->dest = nullptr;
    for (;;) {
        Entry *free = nullptr, *oldest = nullptr;
        for (Entry& e : entries) {
            if (!e.dest) free = &e;
            else if (e.used != frame() && (!oldest || e.used < oldest->used)) oldest = &e;
        }
        uint32_t at;
        if (free && place(bytes, &at)) {
            free->dest = dest, free->at = at, free->bytes = bytes;
            if (at + bytes > most.copies_bytes) most.copies_bytes = at + bytes;
            return free;
        }
        if (!oldest) return nullptr;      // everything was used in this very frame
        oldest->dest = nullptr;
    }
}

struct Words {
    uint32_t* p;
    void put(uint32_t method, uint32_t v) { *p++ = 1u << 18 | method, *p++ = v; }
    void run(uint32_t method, uint32_t n) { *p++ = n << 18 | method; }
    void f(float v) { memcpy(p++, &v, 4); }
};

void surface(Words& w, uint32_t color, uint32_t depth, uint32_t pitches, uint32_t format, uint32_t width, uint32_t height) {
    for (int twice = 0; twice < 2; twice++) {
        w.put(0x0208, format);
        w.put(0x020C, pitches);
        w.put(0x0210, color);
        w.put(0x0214, depth);
        w.put(0x0100, 0);                 // NO_OPERATION
        w.put(0x0110, 0);                 // WAIT_FOR_IDLE
    }
    w.put(0x0200, width << 16);
    w.put(0x0204, height << 16);
}

// What GX keeps of the picture for a format: 0 all, 1 alpha is one, 2 brightness in color, 3 brightness everywhere
unsigned kept(uint8_t format) {
    switch (format) {
    case 0: case 1: return 3;             // I4, I8
    case 2: case 3: return 2;             // IA4, IA8
    case 4: return 1;                     // RGB565
    }
    return 0;
}

}  // namespace

void copy_reset() {
    memset(entries, 0, sizeof entries);
    told_depth = told_full = told_none = false;
}

const GxbTexture* copy_find(const gx::TexQuery& q) {
    for (Entry& e : entries)
        if (e.dest && e.dest == q.image) {
            e.used = frame();
            return &e.record;
        }
    return nullptr;
}

void copy_texture(const gx::Copy& c) {
    const auto once = [](bool& told, const char* what, const gx::Copy& at) {
        if (!told) log_line("copy: %s (%u x %u, format %u); logged once", what, at.w, at.h, at.format);
        told = true;
    };
    if (c.format & 16) return once(told_depth, "depth isn't copied yet", c);
    if (!config.copies) return once(told_none, "no memory was set aside", c);
    const uint32_t step = c.half ? 2 : 1, width = c.w / step, height = c.h / step;
    if (!width || !height) return;
    const uint32_t pitch = (width * 4 + 63) & ~63u;
    Entry* const e = entry_for(c.dest, pitch * height);
    if (!e) return once(told_full, "out of memory", c);
    e->used = frame();
    const uint32_t target = config.copies_gpu + e->at;

    GxbTexture& t = e->record;
    t = GxbTexture{};
    t.magic = GXB_TEX_MAGIC, t.version = GXB_TEX_VERSION, t.levels = 1;
    t.flags = GXB_TEX_LINEAR | GXB_TEX_HAS_ALPHA;
    t.nv_format = 0x00011229;             // LU_IMAGE_A8R8G8B8
    t.nv_control1 = pitch << 16;
    t.nv_image_rect = width << 16 | height;
    t.rt_gpu_address = target;
    t.pixel_size = pitch * height;
    t.src_width = t.width = static_cast<uint16_t>(width), t.src_height = t.height = static_cast<uint16_t>(height);
    t.gx_format = c.format, t.gx_palette = 0xFF;

    Surfaces on;
    config.gpu.surfaces(&on);
    const unsigned keep = kept(c.format);

    Words w = {config.gpu.begin(gx::kMaxRoom)};
    w.put(0x0110, 0);                     // WAIT_FOR_IDLE: the picture is in memory
    surface(w, target, target, pitch | pitch << 16, on.format, width, height);
    for (uint32_t i = 0; i < 8; i++) w.put(0x02C0 + i * 4, (width - 1) << 16), w.put(0x02E0 + i * 4, (height - 1) << 16);
    static const uint16_t off[] = {0x02A4, 0x02B4, 0x0300, 0x0304, 0x0308, 0x030C, 0x0310, 0x0314, 0x032C, 0x035C,
                                   0x17BC, 0x1B4C, 0x1B8C, 0x1BCC, 0x1E78};
    for (uint16_t m : off) w.put(m, 0);   // fog, clip type, tests, blending, culling, dither, lighting, depth writes, units 1 to 3
    w.put(0x0358, 0x01010101);

    w.put(0x1B00, on.color);
    w.put(0x1B04, 0x00011229);
    w.put(0x1B08, 0x00030303);
    w.put(0x1B0C, 0x4003FFC0);
    w.put(0x1B10, on.color_pitch << 16);
    w.put(0x1B14, 0x02022000);            // linear; between four pixels at half size, in the middle of one at full
    w.put(0x1B1C, static_cast<uint32_t>(on.width) << 16 | on.height);
    w.put(0x1E70, 1);                     // unit 0: a 2D texture

    w.put(0x0A60, 0x004D961D);            // 0.299, 0.587, 0.114
    w.put(0x0260, 0), w.put(0x0AA0, 0);
    w.put(0x0AC0, 0x08010000);            // R0 = T0 . C0, into alpha too
    w.put(0x1E40, 0x000820C0);
    w.put(0x1E60, 1);
    static const uint8_t color[4] = {0x08, 0x08, 0x0C, 0x0C}, alpha[4] = {0x18, 0x30, 0x18, 0x1C};
    w.put(0x0288, color[keep]);
    w.put(0x028C, static_cast<uint32_t>(alpha[keep]) << 8);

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
    w.put(0x17FC, 6);                     // a triangle strip
    for (uint32_t i = 0; i < 4; i++) {
        const float x = static_cast<float>(i & 1 ? width : 0), y = static_cast<float>(i & 2 ? height : 0);
        const float s = static_cast<float>(step);
        w.run(0x1A00 + 9 * 16, 4);        // SET_VERTEX_DATA4F of v9; v0's sends the vertex
        w.f(c.x + x * s), w.f(c.y + y * s), w.f(0), w.f(1);
        w.run(0x1A00, 4);
        w.f(x), w.f(y), w.f(0), w.f(1);
    }
    w.put(0x17FC, 0);
    w.put(0x0110, 0);                     // in memory before anything reads it
    surface(w, on.color, on.depth, on.color_pitch | on.depth_pitch << 16, on.format, on.width, on.height);
    config.gpu.end(w.p);
    gx::gx_state_lost();
}

}  // namespace nv2a
}  // namespace gxb

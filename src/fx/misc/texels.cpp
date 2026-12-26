// SPDX-License-Identifier: GPL-3.0-or-later
//
// Textures that the game writes with the CPU while it runs: snow that is dug (SnowFloor, SnowFloorTile) and the light ramp of
// normal maps (NormalMapBase), and the dots of the shade on a wall and of the dark at a game over (MarioActor). See gxb/misc.h.
#include <string.h>

#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/misc.h"
#include "gxb/texture.h"

namespace {

enum { kI8 = 1, kIA4 = 2, kIA8 = 3 };      // GXTexFmt

unsigned log2_of(unsigned v) {
    unsigned n = 0;
    while (v > 1u << n) n++;
    return n;
}

// Where a texel of the NV2A's order is in GX's. Both take the bits of x and y and deal them out differently, so the bits of the
// index can be looked up a byte at a time.
struct Order {
    uint16_t low[256], high[256], middle;
    unsigned operator()(unsigned i) const { return static_cast<unsigned>(low[i & 255] ^ high[i >> 8] ^ middle); }
};

unsigned tiled(unsigned x, unsigned y, unsigned width, unsigned tile_w) {
    return (y & ~3u) * width + (x & ~(tile_w - 1)) * 4 + (y & 3) * tile_w + (x & (tile_w - 1));
}

void make_order(Order* o, unsigned width, unsigned height, unsigned tile_w, bool half) {
    const unsigned w = log2_of(width), h = log2_of(height);
    uint16_t bit[16] = {};
    unsigned at = 0;
    for (unsigned i = 0; i < 8; i++) {     // x's bit first, then y's, until one runs out
        if (i < w) bit[at++] = static_cast<uint16_t>(tiled(1u << i, 0, width, tile_w));
        if (i < h) bit[at++] = static_cast<uint16_t>(tiled(0, 1u << i, width, tile_w));
    }
    for (unsigned i = 0; i < 256; i++) {
        unsigned low = 0, high = 0;
        for (unsigned b = 0; b < 8; b++)
            if (i >> b & 1) low ^= bit[b], high ^= bit[b + 8];
        o->low[i] = static_cast<uint16_t>(low), o->high[i] = static_cast<uint16_t>(high);
    }
    o->middle = static_cast<uint16_t>(half ? tiled(width / 2, height / 2, width, tile_w) : 0);
}

// Each texel goes to where it belongs, and what was there to its own place, until the circle closes. Without a second copy, which
// would be 128 KB for the ramp. A circle is done once, from its lowest index.
template <typename T>
void reorder(T* texel, unsigned count, const Order& order) {
    for (unsigned first = 0; first < count; first++) {
        unsigned i = order(first);
        while (i > first) i = order(i);
        if (i < first) continue;
        const T kept = texel[first];
        unsigned to = first;
        for (unsigned from = order(to); from != first; to = from, from = order(from)) texel[to] = texel[from];
        texel[to] = kept;
    }
}

// The NV2A wants its texels on a multiple of 128 bytes, and the record comes first
uint32_t texels_at(const void* record) {
    constexpr uint32_t head = sizeof(GxbTexture);
    return head + (0u - gxb_gpu_address(record) - head) % 128;
}

bool can_be(unsigned width, unsigned height, unsigned format, bool known) {
    if (known && !(width & (width - 1) || height & (height - 1) || width > 256 || height > 256 || width < 8 || height < 4)) return true;
    gxb_log("texels: %u x %u of format %u can't be made a texture", width, height, format);
    return false;
}

// The record for texels of 1 or 2 bytes in the NV2A's order: one number for all four channels, or color and alpha
void describe(void* record, const void* texels, unsigned width, unsigned height, unsigned size, unsigned format) {
    GxbTexture t = {};
    t.magic = GXB_TEX_MAGIC, t.version = GXB_TEX_VERSION, t.levels = 1;
    t.flags = GXB_TEX_HAS_ALPHA;
    t.nv_format = 0x00010029u | (size == 1 ? 0x01u : 0x1Au) << 8 | log2_of(width) << 20 | log2_of(height) << 24;
    t.pixel_size = width * height * size;
    t.rt_gpu_address = gxb_gpu_address(texels);
    t.src_width = t.width = static_cast<uint16_t>(width), t.src_height = t.height = static_cast<uint16_t>(height);
    t.gx_format = static_cast<uint8_t>(format), t.gx_palette = 0xFF;
    memcpy(record, &t, sizeof t);
}

}  // namespace

extern "C" void gxb_texels_tiled(void* image, unsigned width, unsigned height, unsigned format, int half) {
    const unsigned size = format == kIA8 ? 2 : 1, bytes = width * height * size;
    if (!can_be(width, height, format, format == kI8 || format == kIA8)) return;
    Order order;
    make_order(&order, width, height, 8 / size, half != 0);
    if (size == 1) reorder(static_cast<uint8_t*>(image), width * height, order);
    else reorder(static_cast<uint16_t*>(image), width * height, order);
    uint8_t* const start = static_cast<uint8_t*>(image);
    uint8_t* const texels = start + texels_at(start);
    memmove(texels, start, bytes);
    describe(image, texels, width, height, size, format);
    gxb_mem_cpu_wrote(image, bytes + GXB_TEXELS_ROOM);
}

extern "C" void* gxb_texels_beside(void* texels, unsigned width, unsigned height, unsigned format) {
    const uint8_t* const from = static_cast<const uint8_t*>(texels);
    uint8_t* const record = static_cast<uint8_t*>(texels) + width * height;
    if (!can_be(width, height, format, format == kIA4)) return record;
    Order order;
    make_order(&order, width, height, 8, false);
    uint8_t* const to = record + texels_at(record);
    for (unsigned i = 0; i < width * height; i++) {
        const unsigned v = from[order(i)];
        to[i * 2] = static_cast<uint8_t>((v & 15) * 17), to[i * 2 + 1] = static_cast<uint8_t>((v >> 4) * 17);     // color, alpha
    }
    describe(record, to, width, height, 2, format);
    gxb_mem_cpu_wrote(record, width * height * 2 + GXB_TEXELS_ROOM);
    return record;
}

extern "C" void gxb_texels_swap_gb(void* image) {
    const GxbTexture* const t = static_cast<const GxbTexture*>(image);
    if (!image || t->magic != GXB_TEX_MAGIC || (t->nv_format >> 8 & 0xFF) != 0x06) {
        gxb_log("texels: a normal map with green and blue to swap isn't in 32 bits");
        return;
    }
    uint8_t* const p = static_cast<uint8_t*>(gxb_gpu_cached(t->rt_gpu_address));
    const auto again = [](uint8_t v) { return static_cast<uint8_t>(128.0f + 127.0f * (static_cast<float>(v - 128) / 128.0f)); };
    for (uint32_t i = 0; i + 3 < t->pixel_size; i += 4) {      // B G R A
        const uint8_t blue = p[i];
        p[i] = again(p[i + 1]), p[i + 1] = again(blue), p[i + 2] = 0, p[i + 3] = again(p[i + 3]);
    }
    gxb_mem_cpu_wrote(p, t->pixel_size);
}

extern "C" unsigned gxb_texels_copy_bytes(const void* image) {
    const GxbTexture* const t = static_cast<const GxbTexture*>(image);
    if (!image || t->magic != GXB_TEX_MAGIC) return 0;
    const uint32_t format = t->nv_format >> 8 & 0xFF;
    if ((format >= 0x0B && format <= 0x0F) || t->gx_palette != 0xFF) return 0;
    return t->pixel_size + GXB_TEXELS_ROOM;
}

extern "C" void gxb_texels_copy(void* to, const void* image) {
    if (!gxb_texels_copy_bytes(image)) {
        gxb_log("texels: this texture can't be copied");
        return;
    }
    GxbTexture t = *static_cast<const GxbTexture*>(image);
    uint8_t* const texels = static_cast<uint8_t*>(to) + texels_at(to);
    memcpy(texels, gxb_gpu_cached(t.rt_gpu_address), t.pixel_size);
    t.rt_gpu_address = gxb_gpu_address(texels);
    t.flags &= ~static_cast<uint32_t>(GXB_TEX_BOTH);      // the record behind it stays there
    memcpy(to, &t, sizeof t);
    gxb_mem_cpu_wrote(to, t.pixel_size + GXB_TEXELS_ROOM);
}

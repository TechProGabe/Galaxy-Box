/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GxbTexture: what a texture pointer in converted game data leads to.
 * Written by prep (card P04, prep/core/src/conv/tex/record.rs), read by the
 * GX state layer (G05). docs/texture-format.md has the rules; change the
 * three together and raise GXB_TEX_VERSION. */
#ifndef GXB_TEXTURE_H
#define GXB_TEXTURE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define GXB_TEX_ASSERT(c, m) static_assert(c, m)
#else
#define GXB_TEX_ASSERT(c, m) _Static_assert(c, m)
#endif

#define GXB_TEX_MAGIC 0x54425847u /* "GXBT", read as one little-endian word */
#define GXB_TEX_VERSION 1u

/* GxbTexture.flags */
enum {
    GXB_TEX_LINEAR = 1u << 0,          /* coordinates count texels: scale by src_width, src_height */
    GXB_TEX_PADDED = 1u << 1,          /* scale by src_width / width, src_height / height */
    GXB_TEX_RESIZED = 1u << 2,         /* for information */
    GXB_TEX_ALPHA_FROM_BLUE = 1u << 3, /* the unit's alpha is wrong: read it from blue */
    GXB_TEX_BLACK_HOLES = 1u << 4,
    GXB_TEX_MIPS_MADE = 1u << 5,       /* levels the game doesn't know of; nv_* use them */
    GXB_TEX_HAS_ALPHA = 1u << 6,
    GXB_TEX_BINARY_ALPHA = 1u << 7,
    GXB_TEX_OFFSETS = 1u << 8,         /* the console may write to these texels (resolve_offsets(), gxb_texels_swap_gb()) */
    GXB_TEX_BOTH = 1u << 9,            /* a picture that is also read for offsets: those are the record right after this one */
    GXB_TEX_ONE_WAY = 1u << 10,        /* OFFSETS that only resolve_offsets() writes to, once and the same for every material. Archives share
                                          these like any picture, and no other OFFSETS */
    GXB_TEX_RT_DRAWN = 1u << 31        /* never in the file; the GX layer sets it: drawn as a picture, so its texels have to stay */
};

/* GxbTexture.palette, for P8 (NV097_SET_TEXTURE_FORMAT_COLOR 0x0B): which of the renderer's own palettes makes a color of a byte.
 * Only fonts have them. Two I4 pictures share their bytes, one in each half */
enum { GXB_TEX_PALETTE_IA4 = 1, GXB_TEX_PALETTE_I4_LOW = 2, GXB_TEX_PALETTE_I4_HIGH = 3 };
#define GXB_TEX_P8 0x0Bu

typedef struct GxbTexture {
    uint32_t magic;
    uint8_t version;
    uint8_t levels;          /* 1 to 11 */
    uint8_t dropped;         /* top levels left out */
    uint8_t palette;         /* GXB_TEX_PALETTE_*, 0 without one */
    uint32_t flags;          /* GXB_TEX_* */
    uint32_t nv_format;      /* NV097_SET_TEXTURE_FORMAT and so on, ready to send */
    uint32_t nv_address;
    uint32_t nv_filter;
    uint32_t nv_control0;
    uint32_t nv_control1;
    uint32_t nv_image_rect;
    uint32_t pixel_offset;   /* from the start of the pixel section */
    uint32_t pixel_size;
    uint32_t rt_gpu_address; /* 0 in the file; the loader sets it */
    uint16_t src_width;      /* size on the disc */
    uint16_t src_height;
    uint16_t width;          /* size of level 0 as stored */
    uint16_t height;
    uint8_t gx_format;       /* GXTexFmt or GXCITexFmt */
    uint8_t gx_palette;      /* GXTlutFmt, or 0xFF */
    uint8_t wrap_s, wrap_t;  /* GXTexWrapMode */
    uint8_t min_filter;      /* GXTexFilter */
    uint8_t mag_filter;
    uint8_t min_lod;         /* eighths of a level, before dropping */
    uint8_t max_lod;
} GxbTexture;

GXB_TEX_ASSERT(sizeof(GxbTexture) == 64, "GxbTexture is 64 bytes in the file");
GXB_TEX_ASSERT(offsetof(GxbTexture, version) == 0x04, "GxbTexture.version");
GXB_TEX_ASSERT(offsetof(GxbTexture, palette) == 0x07, "GxbTexture.palette");
GXB_TEX_ASSERT(offsetof(GxbTexture, flags) == 0x08, "GxbTexture.flags");
GXB_TEX_ASSERT(offsetof(GxbTexture, nv_format) == 0x0C, "GxbTexture.nv_format");
GXB_TEX_ASSERT(offsetof(GxbTexture, nv_address) == 0x10, "GxbTexture.nv_address");
GXB_TEX_ASSERT(offsetof(GxbTexture, nv_filter) == 0x14, "GxbTexture.nv_filter");
GXB_TEX_ASSERT(offsetof(GxbTexture, nv_control0) == 0x18, "GxbTexture.nv_control0");
GXB_TEX_ASSERT(offsetof(GxbTexture, nv_control1) == 0x1C, "GxbTexture.nv_control1");
GXB_TEX_ASSERT(offsetof(GxbTexture, nv_image_rect) == 0x20, "GxbTexture.nv_image_rect");
GXB_TEX_ASSERT(offsetof(GxbTexture, pixel_offset) == 0x24, "GxbTexture.pixel_offset");
GXB_TEX_ASSERT(offsetof(GxbTexture, pixel_size) == 0x28, "GxbTexture.pixel_size");
GXB_TEX_ASSERT(offsetof(GxbTexture, rt_gpu_address) == 0x2C, "GxbTexture.rt_gpu_address");
GXB_TEX_ASSERT(offsetof(GxbTexture, src_width) == 0x30, "GxbTexture.src_width");
GXB_TEX_ASSERT(offsetof(GxbTexture, src_height) == 0x32, "GxbTexture.src_height");
GXB_TEX_ASSERT(offsetof(GxbTexture, width) == 0x34, "GxbTexture.width");
GXB_TEX_ASSERT(offsetof(GxbTexture, height) == 0x36, "GxbTexture.height");
GXB_TEX_ASSERT(offsetof(GxbTexture, gx_format) == 0x38, "GxbTexture.gx_format");
GXB_TEX_ASSERT(offsetof(GxbTexture, gx_palette) == 0x39, "GxbTexture.gx_palette");
GXB_TEX_ASSERT(offsetof(GxbTexture, wrap_s) == 0x3A, "GxbTexture.wrap_s");
GXB_TEX_ASSERT(offsetof(GxbTexture, wrap_t) == 0x3B, "GxbTexture.wrap_t");
GXB_TEX_ASSERT(offsetof(GxbTexture, min_filter) == 0x3C, "GxbTexture.min_filter");
GXB_TEX_ASSERT(offsetof(GxbTexture, mag_filter) == 0x3D, "GxbTexture.mag_filter");
GXB_TEX_ASSERT(offsetof(GxbTexture, min_lod) == 0x3E, "GxbTexture.min_lod");
GXB_TEX_ASSERT(offsetof(GxbTexture, max_lod) == 0x3F, "GxbTexture.max_lod");

#endif

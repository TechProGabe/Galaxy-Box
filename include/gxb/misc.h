/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Fur, normal maps and textures that the game writes itself (G13), called by the patches in the game's own classes:
 * src/fx/misc/. docs/renderer.md, "Fur, glass, haze, mirrors". */
#ifndef GXB_MISC_H
#define GXB_MISC_H

#include "gxb/mesh.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- textures the CPU writes: src/fx/misc/texels.cpp --- */

/* What a texture handed to gxb_texels_tiled() needs behind its last texel */
enum { GXB_TEXELS_ROOM = 192 };

/* The game wrote a texture into memory and put it into GX's tiles, 8 x 4 or 4 x 4 texels each. Makes it one that the GPU can read,
 * in place: from now on a texture record is at `image`, and the texels are behind it. Writing the texels again and calling again
 * is fine. Sides are powers of two, 256 at most. format: GX_TF_I8, or GX_TF_IA8 as 16-bit numbers of this CPU.
 * half: the picture is moved by half its size both ways, for a texture that is only read by an offset from its middle: the
 * NV2A's dot products count from the corner. */
void gxb_texels_tiled(void* image, unsigned width, unsigned height, unsigned format, int half);

/* The same for a small texture that the game reads again before it changes it, so its own texels have to stay as they are: the GPU's
 * are a second copy right behind them. Call it each time the texels were written. Returns the texture record, which is always at the
 * same place. format: GX_TF_IA4. The memory is 32-byte aligned and has this many bytes. A picture that is still being drawn may get some
 * of the new texels. */
#define GXB_TEXELS_BESIDE(width, height) ((width) * (height) * 3 + GXB_TEXELS_ROOM)
void* gxb_texels_beside(void* texels, unsigned width, unsigned height, unsigned format);

/* NormalMapBase::swapColorGB, for a converted texture: green and blue change places, red goes */
void gxb_texels_swap_gb(void* image);

/* A second copy of a converted texture, for one that is bent by itself: bending rewrites the texels it reads offsets from, so the
 * same ones can't be the picture too. `to` is 32-byte aligned memory that the GPU can read, of the bytes the first call says (0: not
 * a texture that can be copied: compressed, or with a palette). The copy goes where a texture's image goes, for the offsets. */
unsigned gxb_texels_copy_bytes(const void* image);
void gxb_texels_copy(void* to, const void* image);

/* --- fur: src/fx/misc/fur.cpp ---
 *
 * The game draws a furry shape again and again, each time a little larger. It keeps a copy of all positions for each of these
 * shells. Here a shell is a length: a stream made once holds each vertex's way, and the vertex program goes along it. */

/* `*Length.bti`, whose texels stay as GX has them. texels NULL: every hair is as long as the others */
typedef struct {
    const unsigned char* texels;     /* I8 */
    unsigned short width, height;
    unsigned char wrap_s, wrap_t;    /* GXTexWrapMode */
} GxbFurMap;

/* Bytes of the stream of a shape, 32-byte aligned memory that the GPU can read. 0: the shape has nothing to draw, or no source
 * positions, which the converter writes for every model with a material named so */
unsigned gxb_fur_bytes(const GxbMesh* mesh, unsigned shape);
/* Fills it in. bald(names, n): do the vertices of shape n hold the hair down where they touch it? */
void gxb_fur_make(void* stream, const GxbMesh* mesh, unsigned shape, const GxbFurMap* map, int (*bald)(const void* names, unsigned shape), const void* names);

/* A picture's fur begins */
void gxb_fur_begin(void);
/* How many shells to draw of the `wanted` that the game has. radius: of all of it, length: of a hair, distance: along the view, of
 * the middle; all in the world's units. focal: pixels of the picture for a unit at distance 1. */
int gxb_fur_layers(int wanted, float radius, float length, float distance, float focal);
/* Each of these stands for one or more of the game's shells that follow one another. The first and the last of shell n's */
int gxb_fur_first(int n);
int gxb_fur_last(int n);
/* What shell n is drawn with, in the order of FurDrawer's constant color: what is added to its color, how much a hair hides, and how
 * much of the skin's color it has where there is none. Called for each shell of the game's, from the first to the last; `mixed` is
 * right after the last. All 0 to 255. */
void gxb_fur_mix(int first, float bright, float hides, float skin, unsigned char mixed[3]);
/* Everything drawn from here on is a shell of that length. NULL: no more shells */
void gxb_fur_shell(const void* stream, float length);

#ifdef __cplusplus
}
#endif
#endif

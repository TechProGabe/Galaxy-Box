/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What the game tells the renderer that GX had no call for. */
#ifndef GXB_GPU_H
#define GXB_GPU_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- screen copies: src/sdk/gx/frame.cpp, from the thread that draws --- */

/* The copy of the screen that was made with GXCopyTex(image, ...) has been drawn with for the last time; until the game copies
 * there again nobody reads it. Its memory is used for other copies, in the same picture too. Never needed for a right picture,
 * only so that effects that add up to more than the pool (1.7 MB) fit. Any other pointer does nothing. */
void gxb_copy_done(const void* image);

/* Before GXCopyTex(image, ...): will the copy be drawn with indirect textures, that is, bent? Then it is kept in a way that can be
 * bent by any distance, but with 512 columns for the screen's 640. A copy that is shown as it is stays sharp with 0. Without this
 * call the first draw that bends it farther than 8 pixels decides, and only the next copy is right. */
void gxb_copy_bends(const void* image, int yes);

/* Is there a copy of that name now? 0 before the first, and when others needed its room. */
int gxb_copy_held(const void* image);

/* GXCopyTex from an earlier copy instead of the screen: all of `from`, filtered, into width x height texels at dest. For
 * effects that shrink a texture by drawing it to a part of the frame buffer that isn't shown: ours has none.
 * format: GXTexFmt. */
void gxb_copy_again(const void* from, void* dest, unsigned width, unsigned height, unsigned format);

/* Everything drawn from here to gxb_draw_back() goes into a texture of that size instead of the screen, which has nothing in it at
 * first. It is found by its name like a copy, and is held and given back like one. 0: there is no room, and drawing still goes to
 * the screen. Depth and alpha don't exist there, and nothing may be copied meanwhile. format: GXTexFmt; one without alpha.
 * Changing where drawing goes costs the GPU a wait for idle, not much but not nothing. */
int gxb_draw_into(void* name, unsigned width, unsigned height, unsigned format);
void gxb_draw_back(void);
/* All of the picture becomes this color, alpha and depth (24 bits), as far as the update switches allow, as GXCopyDisp clears it */
void gxb_clear_picture(unsigned rgba, unsigned depth);
/* The frame buffer's alpha becomes this, all of it */
void gxb_clear_alpha(unsigned char value);

/* --- shadows: src/sdk/gx/draw.cpp, from the thread that draws --- */

/* On GX the frame buffer's alpha is the shadows' stencil. Here a real one is.
 *   MARK  what a draw would do to alpha it does to the stencil: add and subtract count up and down, GXSetDstAlpha sets
 *   SHOW  only what is marked is drawn, and the mark goes
 *   OFF   alpha is alpha. But while anything may be marked, GXSetDstAlpha(1, 0) takes the mark away too, as the game means it
 * Returns whether anything may be marked. */
enum { GXB_STENCIL_OFF, GXB_STENCIL_MARK, GXB_STENCIL_SHOW };
int gxb_stencil(int use);
void gxb_stencil_clean(void);          /* the caller has shown the whole picture's marks */

/* --- freeing: src/hw/gpu_free.cpp, from any game thread that isn't in a handler --- */

/* The GPU is a picture or two behind the game, so what it drew with can't go at once. Call this before memory is given back that
 * it may read: textures, meshes, whole heaps with them. It returns when nothing reads them any more, and nobody remembers their
 * addresses. It waits (asleep) only for the draws that used that memory, so a second call for the same scene costs nothing.
 * Nothing may draw with it once this is called. Memory the GPU never saw, NULL and sizes of 0 or below return at once. */
void gxb_gpu_let_go(const void* start, long bytes);

/* Plain rectangles over what is drawn so far, in the screen's 640x480. The chip fills them, so nothing waits. Not while something is drawn
 * into a texture. */
typedef struct GxbFill { unsigned short x, y, w, h; unsigned rgb; } GxbFill;
void gxb_fill(const GxbFill* list, unsigned count);

/* Whose material is drawn from here on, for what the log says about it: a model or a layout, and the material. The names have to stay
 * until the next call; (NULL, NULL) after the last. gxb_draws_part() leaves the first name, and does nothing without one. */
void gxb_draws(const char* of, const char* part);
void gxb_draws_part(const char* part);
/* The same for what draws a few hundred times in a picture: `find` looks for the names only when a line is written. What the two
 * point to has to stay until the next call. */
typedef void (*GxbFindNames)(const void* of, const void* part, const char* names[2]);
void gxb_draws_with(GxbFindNames find, const void* of, const void* part);

#ifdef __cplusplus
}

/* Whether archives can share the picture at this address, so that nobody may write to it. src/sdk/dvd/shared.cpp sets it, src/sdk/gx/draw.cpp
 * asks. NULL: none are shared */
extern int (*gxb_picture_shared)(uint32_t gpu);

/* A block of a heap of the game (NULL: whichever holds it), before JKRHeap::free. src/sdk/mem/let_go.cpp */
class JKRHeap;
void gxbBlockLetGo(void* block, JKRHeap* heap);
void gxbHeapLetGo(JKRHeap* heap);      /* all of it, before freeAll() or destroy() */
/* All files in it and in the other heap of its pair, before they are freed one by one: archives share pictures (src/sdk/dvd/shared.h) */
void gxbFilesLetGo(JKRHeap* heap);
#endif
#endif

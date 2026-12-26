/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What the game tells the renderer that GX had no call for. */
#ifndef GXB_GPU_H
#define GXB_GPU_H

#ifdef __cplusplus
extern "C" {
#endif

/* --- screen copies: src/sdk/gx/frame.cpp, from the thread that draws --- */

/* The copy of the screen that was made with GXCopyTex(image, ...) has been drawn with for the last time; until the game copies
 * there again nobody reads it. Its memory is used for other copies, in the same picture too. Never needed for a right picture,
 * only so that effects that add up to more than the pool (1.7 MB) fit. Any other pointer does nothing. */
void gxb_copy_done(const void* image);

/* GXCopyTex from an earlier copy instead of the screen: all of `from`, filtered, into width x height texels at dest. For
 * effects that shrink a texture by drawing it to a part of the frame buffer that isn't shown: ours has none.
 * format: GXTexFmt. */
void gxb_copy_again(const void* from, void* dest, unsigned width, unsigned height, unsigned format);

/* --- freeing: src/hw/gpu_free.cpp, from any game thread that isn't in a handler --- */

/* The GPU is a picture or two behind the game, so what it drew with can't go at once. Call this before memory is given back that
 * it may read: textures, meshes, whole heaps with them. It returns when nothing reads them any more, and nobody remembers their
 * addresses. It waits (asleep) only for the draws that used that memory, so a second call for the same scene costs nothing.
 * Nothing may draw with it once this is called. Memory the GPU never saw, NULL and sizes of 0 or below return at once. */
void gxb_gpu_let_go(const void* start, long bytes);

#ifdef __cplusplus
}

/* A block of a heap of the game (NULL: whichever holds it), before JKRHeap::free. src/sdk/mem/let_go.cpp */
class JKRHeap;
void gxbBlockLetGo(void* block, JKRHeap* heap);
void gxbHeapLetGo(JKRHeap* heap);      /* all of it, before freeAll() or destroy() */
#endif
#endif

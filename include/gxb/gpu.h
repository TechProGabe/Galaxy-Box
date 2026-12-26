/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What the game tells the renderer that GX had no call for. src/sdk/gx/frame.cpp. From the thread that draws. */
#ifndef GXB_GPU_H
#define GXB_GPU_H

#ifdef __cplusplus
extern "C" {
#endif

/* The copy of the screen that was made with GXCopyTex(image, ...) has been drawn with for the last time; until the game copies
 * there again nobody reads it. Its memory is used for other copies, in the same picture too. Never needed for a right picture,
 * only so that effects that add up to more than the pool (1.7 MB) fit. Any other pointer does nothing. */
void gxb_copy_done(const void* image);

/* GXCopyTex from an earlier copy instead of the screen: all of `from`, filtered, into width x height texels at dest. For
 * effects that shrink a texture by drawing it to a part of the frame buffer that isn't shown: ours has none.
 * format: GXTexFmt. */
void gxb_copy_again(const void* from, void* dest, unsigned width, unsigned height, unsigned format);

#ifdef __cplusplus
}
#endif
#endif

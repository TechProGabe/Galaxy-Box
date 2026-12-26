/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Bloom, screen blur and depth of field (G10), called by the patches in the game's own effect classes: src/fx/post/post.cpp.
 * docs/renderer.md, "Effects over the whole picture". From the thread that draws. Each leaves GX's state as it likes, so the
 * caller sets its own afterwards, as it does after its own drawing. */
#ifndef GXB_POST_H
#define GXB_POST_H

#ifdef __cplusplus
extern "C" {
#endif

/* The setting: 0 as the game has it; 1 no second drawing of the bright models, their areas glow like BloomEffectSimple's; 2 none.
 * Read by the patches while they draw. */
extern int gxb_bloom;

/* BloomEffect: the screen holds nothing but the bright models, on black, and `saved` is a copy of the picture before them.
 * Draws the picture again, with their glow. */
typedef struct {
    const void* saved;
    unsigned char threshold;      /* only what is brighter glows */
    unsigned char ring[2];        /* 255: how much each sample of the small and of the large rings adds */
    unsigned char strength;       /* 255: of the whole */
    float aspect;                 /* of the picture, so that the rings are round */
} GxbBloom;
void gxb_fx_bloom(const GxbBloom* b);

/* BloomEffectSimple: whatever is bright glows. filter: 0 brightness, 1 to 3 red, green or blue alone. */
void gxb_fx_bloom_simple(int filter, unsigned char threshold, unsigned char strength, int wide);

/* DepthOfFieldBlur: `sharp` and `soft` are the class's distances, in steps of the top 8 bits of depth. The picture is sharp up
 * to the one and blurred from the other on; soft below sharp blurs what is near. strength: 0..1. */
void gxb_fx_depth_of_field(int sharp, int soft, float strength, int wide);

/* ScreenBlurEffect: a texture of the whole picture at half size, 255 where the top 8 bits of depth are above `above`, 0 where
 * they aren't: what the game's compare makes of a copy of depth. */
void gxb_fx_far_mask(void* image, int above);
/* How much of the last picture shows in this one, when the game means `alpha` of 255 for each of its steps. */
int gxb_fx_trail(int alpha);

#ifdef __cplusplus
}
#endif
#endif

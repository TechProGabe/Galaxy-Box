/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Between the two halves of this test, as in tests/targets: game_side.cpp is compiled like the game, the others are ordinary C++
 * with the chip model. Only plain types cross. */
#ifndef GXB_TESTS_FX_BRIDGE_H
#define GXB_TESTS_FX_BRIDGE_H
#ifdef __cplusplus
extern "C" {
#endif

void g_scene(int wide);                   /* makes the game's objects, all of them switched off */
/* Switched on, and faded in as far as `steps` steps of the game take it (15 are all) */
void g_effect(char name, int steps);      /* 'b' BloomEffect, 's' BloomEffectSimple, 'd' DepthOfFieldBlur, 'm' ScreenBlurEffect */
void g_step(void);                        /* one step for the effects that are on */
extern int g_steps;                              /* what gxb_frame_last_steps() says */

void g_bloom_set(unsigned char threshold, unsigned char intensity, float ring1, float ring2);
void g_bloom_before(void);
void g_bloom_after(void);
void g_simple_set(int filter, unsigned char threshold, float intensity);
void g_simple(void);
void g_dof_set(float intensity, int sharp, int soft);
void g_dof(void);
void g_trail(void);

#ifdef __cplusplus
}
#endif
#endif

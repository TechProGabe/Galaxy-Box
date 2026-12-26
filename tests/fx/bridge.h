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
extern int g_steps;                       /* what gxb_frame_last_steps() says */

void g_bloom_set(unsigned char threshold, unsigned char intensity, float ring1, float ring2);
void g_bloom_before(void);
void g_bloom_after(void);
void g_simple_set(int filter, unsigned char threshold, float intensity);
void g_simple(void);
void g_dof_set(float intensity, int sharp, int soft);
void g_dof(void);
void g_trail(void);

/* The shadows of the scene, as the game's holder has them: drawn one after another, then filled in. Positions in world space, where
 * the camera is at 0 and looks along -z. axes: three columns, the box's own directions */
void g_shadow_none(void);
void g_shadow_box(const float axes[9], const float pos[3], const float dir[3], const float size[3], float length);
void g_shadow_cylinder(const float pos[3], const float dir[3], float radius, float length);
void g_shadow_sphere(const float pos[3], float radius);
void g_shadow_oval_pole(const float axes[9], const float pos[3], const float dir[3], const float size[3], float length);
void g_shadow_line(const float from[3], const float to[3], const float dir[3], float width, float length);
void g_shadows(void);                     /* the volumes */
void g_light(const float pos[3], float radius);      /* VolumeModelDrawer: a ball of light, drawn at once */
void g_fill(void);                        /* MR::fillSilhouetteColor */

/* CollisionShadow, Mario's own on uneven ground: triangles in world space with the shadow picture's coordinates */
void g_mario_shadow(int mode, const float pos[3], const float dir[3], const float up[3], const float half[2], float length);
void g_mario_triangles(int count, const float* xyz, const float* uv);
void g_mario_capture(void);               /* the corner of the screen where the game draws it, taken into the picture */
void g_mario_clear(void);
void g_mario_draw(void);

#ifdef __cplusplus
}
#endif
#endif

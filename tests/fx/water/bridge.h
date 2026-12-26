/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Between the two halves of the water test: game_water.cpp is compiled like the game, test_water.cpp is ordinary C++ with the chip
 * model. Only plain types cross. */
#ifndef GXB_TESTS_FX_WATER_BRIDGE_H
#define GXB_TESTS_FX_WATER_BRIDGE_H
#ifdef __cplusplus
extern "C" {
#endif
enum { W_BOWL, W_SPHERE, W_TEAR, W_RING, W_PIPE, W_ROAD, W_WHIRL, W_FUNNEL, W_PLANT, W_SNOW, W_FILTER, W_KINDS };

/* The scene, before anything is made */
extern struct WaterScene {
    float view[3][4];
    int wide;
    float mario[3];
    int in_water;                       /* the camera, and in the thing that was made last */
    float depth;
    float at[3], scale[3];              /* where the next thing is put */
    float rail_radius, rail_part;       /* a circle around `at`, and how much of it: 1 closes it */
    float rail_wave;                    /* how much it goes up and down */
    int teardrop;                       /* TearDropGalaxy */
} w_scene;
void* w_gpu_memory(unsigned long size);
extern const void* (*w_texture)(const char* name);

void w_make(int kind);
void w_step(int kind);
void w_draw(int kind);
void w_bloom(int kind);                 /* what is drawn between BloomEffect's two halves */
const void* w_captured(void);
void w_capture(void);                   /* CaptureScreenDirector at its usual time */
void w_grow(float part);                /* the road's demo */
void w_far(int far);                    /* the ring's and the road's simple version */
#ifdef __cplusplus
}
#endif
#endif

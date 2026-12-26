/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Surfaces made of many points: the seas, rings, pipes and roads of water (G11). The game sends each of them to GX as strips, a
 * vertex at a time, so every point goes out two to six times. Here a point goes into the vertex ring once a picture, and a list of
 * indices, made when the scene loads, joins them.
 *
 * What it looks like is still up to GX's state: the game's own loadMaterial() runs before. Only texture coordinates come as one
 * pair, whole steps along the surface, and the texture matrices make the several scrolling ones from it.
 * docs/renderer.md, "Water", has the counts. */
#ifndef GXB_WATER_H
#define GXB_WATER_H
#ifdef __cplusplus
extern "C" {
#endif

typedef struct GxbWaterPoint {
    float x, y, z;
    unsigned int more;         /* a color with red in the lowest byte, or gxb_water_normal() */
    float s, t;
} GxbWaterPoint;

enum { GXB_WATER_PLAIN, GXB_WATER_COLOR, GXB_WATER_NORMAL };   /* what `more` is */

/* A normal in 11, 11 and 10 bits. Each part from -1 to 1 */
static inline unsigned int gxb_water_normal(float x, float y, float z) {
    return ((unsigned int)(int)(x * 1023.0f) & 0x7FF) | ((unsigned int)(int)(y * 1023.0f) & 0x7FF) << 11 | ((unsigned int)(int)(z * 511.0f) & 0x3FF) << 22;
}
static inline unsigned int gxb_water_white(unsigned char alpha) { return 0xFFFFFFu | (unsigned int)alpha << 24; }

/* --- the list of indices --- */
typedef struct GxbWaterStrips {
    unsigned int* words;
    unsigned int room, count;  /* in words; indices so far */
    unsigned int last;
    int start;                 /* the next index begins a strip */
} GxbWaterStrips;
/* Words that `strips` strips of `indices` indices in all need at most */
static inline unsigned int gxb_water_words(unsigned int strips, unsigned int indices) {
    const unsigned int n = indices + strips * 3;
    return n / 2 + n / 2 / 2047 + 7;
}
void gxb_water_strips(GxbWaterStrips* s, unsigned int* words, unsigned int room);
void gxb_water_strip(GxbWaterStrips* s);                       /* another one begins. Which side is its front stays right */
void gxb_water_index(GxbWaterStrips* s, unsigned int point);
unsigned int gxb_water_end(GxbWaterStrips* s);                 /* words written */
/* `columns` lines of `rows` points that lie one after another, with a strip between each line and the next. swap: the strips begin
 * on the farther line */
unsigned int gxb_water_grid(unsigned int* words, unsigned int room, unsigned int columns, unsigned int rows, int swap);

/* --- drawing --- */
/* Room for the points, only to be written, in order. NULL: nothing can be drawn now */
GxbWaterPoint* gxb_water_points(unsigned int count);
/* The points of the last gxb_water_points(), with GX's state. May be called again before anything else is drawn */
void gxb_water_draw(int more, const unsigned int* words, unsigned int count);
/* The same with indices that count from point `first` */
void gxb_water_draw_from(int more, unsigned int first, const unsigned int* words, unsigned int count);
/* The first `count` of them as quads */
void gxb_water_quads(int more, unsigned int count);
/* Texture coordinate `coord` (from 0): the points' s and t times these steps, moved by u, v. Goes into GX_TEXMTX0 + 3 * mtx */
void gxb_water_coord(int coord, int mtx, float s_step, float t_step, float u, float v);
/* The pipes' and roads' normals are 2 long on GX: the game multiplies by 32768 and reads them with 14 bits of fraction. Lighting and
 * GX_TEXMTX0 + 3 * mtx, loaded for those, are made to fit normals of length 1. lit: the matrix for lighting too */
void gxb_water_unit_normals(int mtx, int lit);

/* --- MarineSnow: specks around Mario under water ---
 * The game loads a matrix and a register for each of 512 blocks of water and draws its specks one at a time. Here all blocks that can be
 * seen are one draw, with the blocks' fading in the color. Uses GX's state but for color channel 0, which it sets */
typedef struct GxbMarineSnow {
    const float (*specks)[3];  /* in a block */
    int count;
    float cell;                /* a block's size */
    int origin[3];             /* corner of the block that Mario is in */
    float mario[3], up[3];
    float surface;             /* how far above him the water ends */
    float fade;                /* 0 to 1 */
    float right_up[3], right_down[3];   /* a speck's half diagonals */
    const float (*view)[4];    /* the camera's matrix */
    float half_wide, half_high;         /* tangents of half its angles */
} GxbMarineSnow;
void gxb_marine_snow(const GxbMarineSnow* s);

#ifdef __cplusplus
}
#endif
#endif

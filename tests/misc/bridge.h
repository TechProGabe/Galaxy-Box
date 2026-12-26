/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Between the two halves of this test, next to tests/model/bridge.h: game_misc.cpp is compiled like the game. Only plain types
 * cross. */
#ifndef GXB_TESTS_MISC_BRIDGE_H
#define GXB_TESTS_MISC_BRIDGE_H
#ifdef __cplusplus
extern "C" {
#endif

void g_start(void);                       /* once, before the others */
/* A LiveActor with that model and nothing else, standing there. Its own axes are the world's unless `turn` says otherwise */
void* g_actor(void* model, const float at[3], const float scale[3]);
void g_fovy(float degrees);

/* ---- textures of the CPU ---- */
void g_tiled8(unsigned char* texels, unsigned width, unsigned height);       /* TDDraw::tileConversion8, after the texels are written in rows */

/* A MarioActor that has only its two masks of dots, made as initDrawAndModel makes them */
void g_dots(void);
/* updateRandomTexture, as near to a wall as `distance`, or with `dark` updateDarkMask. Returns the game's own 8 x 8 texels, IA4 in GX's
 * order. The record of what the GPU reads is right behind them */
const unsigned char* g_dots_step(int dark, float distance);
void g_dots_draw(const float at[3], const float normal[3]);                  /* drawWallShade */

/* ---- haze and mirrors ---- */
/* The game's own CaptureScreenDirector takes the picture into a texture like this one, and puts it in place of a model's texture of
 * that name, as DisplayListMaker::checkTexture and MR::initMirrorReflection do */
void g_screen(void* data, const char* name);
void g_capture(void);
const void* g_captured(void);
void g_projection(const float matrix[4][4]);
/* What the model's texture matrices are made of: ViewProjmapEffectMtxSetter, or MirrorReflectionMtxSetter if `mirror` */
void* g_setter(void* model, int mirror);
void g_update(void* setter);              /* before b_change */
/* MirrorCamera with the plane of that model's first vertex. The view that it draws the mirror's picture with */
void g_mirror(void* data, float view[3][4], float normal[3], float position[3]);
void g_mirror_end(void);                  /* GameScene::drawMirror after the copy */

/* ---- normal maps ---- */
/* NormalMapBase with this model, ready to draw. lights: the way to each, in the world */
void* g_normal(void* model, const float at[3], const float turn[3], const float scale[3], const float light_a[3], const float light_b[3],
               int back_light);
void g_normal_draw(void* object);

/* ---- fur ---- */
/* A header as the game's textures have it, with a converted texture's record or with texels of GX behind it */
void* g_texture(const void* record, unsigned width, unsigned height, unsigned format, const void* texels, unsigned bytes);
typedef struct {
    int layers;
    float length, length_curve, bright_tip, bright_root, alpha_tip, alpha_root, skin_tip, skin_root;
} GameFur;
/* As initMultiFur does for one material: a FurMulti, given to the scene's FurDrawManager */
void* g_fur(void* actor, int shape, const GameFur* f, void* body, void* length);
void g_fur_draw(void);                    /* FurDrawManager::draw */
void g_fur_near(void* fur);              /* as if it were so small and near that every shell is worth drawing */
void g_fur_forget(void);                  /* the scene ends */
/* CShader::calc itself: where a shell's positions are. normal, coordinate: indices for each position, 0xFFFF for one that stays.
 * places, units: binary places of positions and coordinates, 0 for floats */
void g_shell(int count, const float* position, int places, const float* normals, const float* coordinates, int units, const unsigned short* normal,
             const unsigned short* coordinate, void* length_map, float length, float* out);

#ifdef __cplusplus
}
#endif
#endif

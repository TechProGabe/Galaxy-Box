/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Between the two halves of this test. game_side.cpp is compiled like the game, with Petari's headers; the others are ordinary
 * C++ with the chip model. Only plain types cross. */
#ifndef GXB_TESTS_MODEL_BRIDGE_H
#define GXB_TESTS_MODEL_BRIDGE_H
#ifdef __cplusplus
extern "C" {
#endif

/* gxb_fatal() ends here and must not return. */
extern void (*b_stop)(const char* message);
/* Memory for everything the game makes. */
extern void* (*b_take)(unsigned long size, unsigned align);
extern void (*b_give)(void* memory);

void b_start(void);                             /* J3DSys as the game sets it up, and the view */
/* As ResourceHolder::createAndRegisterObject does it, for .bdl and .bmd. NULL: not a model that J3D takes. */
void* b_load(const void* file);
void* b_materials(const void* file);
/* As MR::newJ3DModel and ModelManager::init. `changes`: J3DDiffFlag for every material that something will change. */
void* b_model(void* data, unsigned changes);
void b_place(void* model, const float matrix[3][4], const float scale[3]);
void b_view(const float matrix[3][4]);
void b_joints(void* model);                     /* ModelManager::calc */
void b_change(void* model, unsigned changes);   /* ModelManager::updateDL */
void b_look(void* model);                       /* ModelManager::calcView */
/* The game's own DrawBuffer, for models that share their data. */
void* b_buffer(void* model, int most);
void b_add(void* buffer, void* model);
void b_remove(void* buffer, void* model);
void b_draw(void* buffer, int clear_ones);
/* J3D's own J3DDrawBuffer, by J3DModel::entry */
void b_entry(void* const* models, int count, int sort);

void* b_animation(const void* file);
enum { B_TEXTURE_MATRIX, B_REGISTER, B_PATTERN, B_COLOR };
void b_attach(void* data, void* animation, int kind);   /* BtkPlayer and its brothers */
void b_frame(void* animation, float frame);
void b_move(void* data, void* animation);               /* the joints of all models with this data */
void b_moved(void* animation, int joint, float out[9]); /* scale, angles in GX's units, place */
void b_read(void* animation);                           /* every track of it, of any kind, at the frame it is on */
void b_hide(void* model, void* animation);              /* BvaPlayer::calc */

int b_joint_count(void* data);
int b_shape_count(void* data);
int b_material_count(void* data);
int b_unique_count(void* data);
int b_joint_type(void* data, int joint);                /* 1, 2: turned to the camera */
const float* b_first_position(void* data);
unsigned b_first_group(void* data, int shape, unsigned short* matrices); /* how many matrices, or 0 */
unsigned b_list_bytes(void* data);                      /* of the materials' shared lists */

struct BridgeSize { const char* name; unsigned size; };
extern const struct BridgeSize b_sizes[];

#ifdef __cplusplus
}
#endif
#endif

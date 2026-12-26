// SPDX-License-Identifier: GPL-3.0-only
//
// Programs made while a stage loads (G16). The GX layer notes which ones each stage needed (src/sdk/gx/shader_list.h);
// src/port/shaders.cpp keeps that list on the drive and has them made during the next load.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// A scene is about to be built. From the game, on any of its threads.
void gxb_shaders_stage(const char* scene, const char* stage);

// Once for each picture, from main, between two pictures.
void gxb_shaders_picture(void);

// The thread that works with the drive: `wake` asks for it, and it then calls gxb_shaders_work(). Without one, nothing is kept.
void gxb_shaders_writer(void (*wake)(void));
void gxb_shaders_work(void);

#ifdef __cplusplus
}
#endif

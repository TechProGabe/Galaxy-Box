// SPDX-License-Identifier: GPL-3.0-only
//
// What the patched J3D classes ask of the port (card G06). Plain types, so that Petari's headers and the GX layer's stay apart.
#pragma once

#include "gxb/mesh.h"

namespace gxb::model {

// Draws one batch, which takes the place of a J3D matrix group (docs/mesh-format.md). The palette's matrices are already loaded.
// `texture_indices`: bit n is set when the game gave the shape's vertices a matrix number for texture coordinate n.
void draw(const GxbMesh* mesh, unsigned shape, unsigned batch, unsigned texture_indices);

// A palette slot, 0 to 15. GX's own calls reach the first ten.
void load_slot(unsigned slot, const float (*position)[4], const float (*normal)[3]);

// End the program with the file's fault if following a converted file's offsets, counts or numbers would leave it. J3D's loaders call
// these first: they check nothing, and a damaged pack should say so. Reads the file up to the size in its own header.
void check_model(const void* file);
void check_animation(const void* file);
// The game loads this model's matrices itself, once, and draws its first matrix group, so there must be no second batch.
void check_one_batch(const char* model, unsigned batches);
// `texture`: a number that an animation gave a material.
void check_texture(unsigned texture, unsigned count);

}  // namespace gxb::model

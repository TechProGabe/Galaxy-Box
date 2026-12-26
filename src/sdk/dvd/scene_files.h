// SPDX-License-Identifier: GPL-3.0-only
//
// Inside src/sdk/dvd.
#pragma once

#include <revolution.h>

class JKRHeap;

namespace gxb::dvd {

// Memory for a file that the game wants in scene.files: there, or in scene.gddr when it doesn't fit, and `heap` says which. Null: the heap
// is another one, and nothing was done. Ends the game with a message when neither has room.
u8* take_for_scene(const char* name, u32 bytes, int align, JKRHeap*& heap);

}  // namespace gxb::dvd

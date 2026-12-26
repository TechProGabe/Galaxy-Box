// SPDX-License-Identifier: GPL-3.0-only
//
// Inside src/sdk/dvd.
#pragma once

#include <revolution.h>

class JKRHeap;

namespace gxb::dvd {

// Memory for a file that the game wants in scene.files: there, or in scene.gddr when it doesn't fit, and `heap` says which. Null: the heap
// is another one, and nothing was done. Ends the game with a message when neither has room. It needs `bytes` in scene.files and `bytes_in_scene`
// in scene.gddr, which can borrow more pictures (shared.h).
u8* take_for_scene(const char* name, u32 bytes, u32 bytes_in_scene, int align, JKRHeap*& heap);

}  // namespace gxb::dvd

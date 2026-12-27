// SPDX-License-Identifier: GPL-3.0-only
//
// Pictures that several archives have lie in memory once (card M11). The first archive that is loaded brings a picture; the next one that
// has it doesn't read it, and points to the one that is there. docs/prep-tool.md, "Archives", has what the pack says about them.
//
// Nobody counts users, because the heaps settle who goes first: a picture may only be borrowed from the same heap, or from one that stays
// longer. The always loaded heaps outlive the heap of the stage's files, and that one the scene's. A picture that lies in a heap that goes
// first is loaded again, like any other. Every other heap neither lends nor borrows.
//
// If one that is in use goes all the same, the program ends with a message, instead of drawing from memory that is something else by then.
// A developer build also sums up every borrowed picture when it is borrowed and when either side goes: nobody may write to one. But for the
// ones that bend others: the renderer rewrites those where they are, once, and in one way for all who have them (GXB_TEX_ONE_WAY).
//
// Memory: 1 KB. The rest is in the archives' own lists, 24 bytes a picture. All calls are for the game's threads, not from an interrupt.
#pragma once

#include <revolution.h>

#include "sdk/dvd/archive.h"

class JKRHeap;

namespace gxb::dvd {

// What a list asks for: the bytes of its parts for the GPU that are there already, for a file in scene.files and in the scene's own heap.
// For a file in another heap both are the same.
struct There {
    u32 for_files, for_scene;
};

enum Life : u32 { kOther, kScene, kFiles, kAlways };
Life life_of(const JKRHeap* heap);

// Adds up the pictures in `row`, which may be a part of all.
void count_there(const arc::Picture* row, u32 count, const JKRHeap* heap, There& there);
// Gives the pictures of a list that is in memory their addresses where they are there already. How many, and their bytes. From now on they
// may not go before this list does: forget() it if the archive isn't loaded after all.
u32 borrow(arc::Pictures* pictures, const JKRHeap* heap, u32& bytes);
// Once the archive is there completely: from now on others can have its pictures.
void lend(arc::Pictures* pictures, const JKRHeap* heap);
// This memory goes. Before the heap gives it to somebody else.
void forget(const void* start, u32 bytes);
// Every file in this heap, or in the other one of its pair, goes. FileHolder frees them one after another, and one that lends may be the first.
void forget_files(JKRHeap* heap);

}  // namespace gxb::dvd

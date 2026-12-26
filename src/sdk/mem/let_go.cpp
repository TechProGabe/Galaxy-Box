/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * gxb_gpu_let_go() for the game's heaps, and the pictures that archives share. */
#include <JSystem/JKernel/JKRHeap.hpp>

#include "gxb/gpu.h"
#include "sdk/dvd/shared.h"

static void let_go(const void* start, long bytes) {
    gxb::dvd::forget(start, static_cast<u32>(bytes));
    gxb_gpu_let_go(start, bytes);
}

void gxbBlockLetGo(void* block, JKRHeap* heap) {
    if (!block) return;
    if (!heap) heap = JKRHeap::findFromRoot(block);
    /* The other kinds don't free single blocks: their memory goes with the heap */
    if (heap && heap->getHeapType() == 'EXPH') let_go(block, heap->do_getSize(block));
}

void gxbFilesLetGo(JKRHeap* heap) { gxb::dvd::forget_files(heap); }

void gxbHeapLetGo(JKRHeap* heap) {
    if (heap) let_go(heap->mStart, static_cast<long>(heap->mSize));
}

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * gxb_gpu_let_go() for the game's heaps. */
#include <JSystem/JKernel/JKRHeap.hpp>

#include "gxb/gpu.h"

void gxbBlockLetGo(void* block, JKRHeap* heap) {
    if (!block) return;
    if (!heap) heap = JKRHeap::findFromRoot(block);
    /* The other kinds don't free single blocks: their memory goes with the heap */
    if (heap && heap->getHeapType() == 'EXPH') gxb_gpu_let_go(block, heap->do_getSize(block));
}

void gxbHeapLetGo(JKRHeap* heap) {
    if (heap) gxb_gpu_let_go(heap->mStart, static_cast<long>(heap->mSize));
}

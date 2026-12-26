/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * scene.napa and scene.gddr help each other out (card M10). Both begin and end with the scene, and at its end the game lets go of what is
 * in either of them before it frees the first (HeapMemoryWatcher::getHeapNapa and getHeapGDDR3 make a pair of them), so a block may lie in
 * the other one. scene.files doesn't take part: it lives on when the same stage starts again, so nothing in it may point to a block of the
 * scene, and a block of the scene that lay there would stay behind.
 *
 * Both are solid heaps: single blocks are never freed. What has a destructor that the heap calls (JKRDisposer) is called for both heaps
 * before either is gone, by gxbSceneHeapsEnd(). */
#include <JSystem/JKernel/JKRHeap.hpp>

#include "gxb/gpu.h"
#include "gxb/log.h"
#include "gxb/mem.h"

namespace {

JKRHeap* pair[2];  // scene.napa, scene.gddr
bool told[2];
const char* const kNames[2] = {"scene.napa", "scene.gddr"};

/* The scene's largest single block is its pool of particles, up to 0.9 MB. Above that is only the movie player's: 0x140000 bytes and its
 * pictures. That one is a heap of its own, and a heap has to lie in the one that is its parent, or JKRHeap::find() doesn't see it. */
constexpr u32 kMost = 1024 * 1024;

/* A solid heap has one free piece, and gives out its front or, for an alignment below 0, its end. The sums are those of its do_alloc().
 * Never both locks at once: the thread that loads files takes scene.gddr's while it holds another. */
void* alloc_in(JKRHeap* heap, u32 bytes, int align) {
    heap->lock();
    const u32 size = ((bytes < 4 ? 4 : bytes) + 3) & ~3u, step = static_cast<u32>(align < 0 ? -align : align), mask = (step < 4 ? 4 : step) - 1;
    const u32 free = static_cast<u32>(heap->do_getFreeSize()), start = reinterpret_cast<u32>(heap->do_getMaxFreeBlock()), end = start + free;
    const u32 pad = align < 0 ? (end - size) & mask : (0 - start) & mask;
    void* const block = size <= free && pad <= free - size ? heap->do_alloc(bytes, align) : nullptr;
    heap->unlock();
    return block;
}

}  // namespace

void gxbSceneHeaps(JKRHeap* napa, JKRHeap* gddr) {
    pair[0] = napa, pair[1] = gddr;
    told[0] = told[1] = false;
}

void gxbSceneHeapsEnd() {
    if (pair[0]) gxbFilesLetGo(pair[0]);  // of both at once: an archive in one may use a picture in the other
    for (JKRHeap* heap : pair) {
        if (heap) gxbHeapLetGo(heap);
    }
    for (JKRHeap* heap : pair) {
        if (heap) heap->dispose();
    }
    pair[0] = pair[1] = nullptr;
}

/* For JKRHeap::alloc. Null: do as always, which also means that the heap's own message comes when neither has room. */
void* gxbSceneAlloc(JKRHeap* heap, unsigned long bytes, int align) {
    if (!heap || (heap != pair[0] && heap != pair[1]) || bytes > kMost) return nullptr;
    const int own = heap == pair[1];
    if (void* const block = alloc_in(heap, bytes, align)) return gxbHeapAllocated(heap), block;
    JKRHeap* const other = pair[1 - own];
    void* const block = other ? alloc_in(other, bytes, align) : nullptr;
    if (!block) return nullptr;
    gxbHeapAllocated(other);
    if (!told[own]) {
        told[own] = true;
        gxb_log("[mem] %s is full: what doesn't fit goes to %s, which has %lu bytes free", kNames[own], kNames[1 - own],
                static_cast<unsigned long>(other->do_getFreeSize()));
    }
    return block;
}

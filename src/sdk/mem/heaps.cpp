// The game's heaps, as the report sees them. Called by the patches in JKRHeap.cpp and HeapMemoryWatcher.cpp.
//
// Only virtual functions of JKRHeap are used, so the host program links this without the game.
#include <JSystem/JKernel/JKRHeap.hpp>

#include "gxb/mem.h"

namespace {

void read_heap(void* p, uint32_t* size, uint32_t* free) {
    JKRHeap* heap = static_cast<JKRHeap*>(p);
    *size = heap->mSize;
    *free = static_cast<uint32_t>(heap->do_getTotalFreeSize());
}

}  // namespace

void gxbHeapWatch(const char* id, JKRHeap* heap) { gxb_mem_watch(id, heap, heap->mStart, read_heap); }
void gxbHeapForget(JKRHeap* heap) { gxb_mem_unwatch(heap); }
void gxbHeapAllocated(JKRHeap* heap) { gxb_mem_watch_peak(heap); }

void gxbHeapFull(void* p, unsigned long bytes, int align) {
    JKRHeap* heap = static_cast<JKRHeap*>(p);
    gxb_mem_heap_full(heap->mStart, bytes, align, static_cast<uint32_t>(heap->do_getFreeSize()),
                      static_cast<uint32_t>(heap->do_getTotalFreeSize()));
}

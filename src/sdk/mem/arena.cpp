// The Wii SDK's memory calls: arenas, caches, the locked cache, protection, and the MEMAllocator that layouts use.
#include <revolution.h>
#include <revolution/mem.h>

#include <cstring>

#include "gxb/mem.h"

// Petari's names for the two regions and ours have to agree, or OSCachedToPhysical() is wrong.
static_assert(OS_BASE_CACHED == GXB_MEM_CACHED_BASE, "contiguous memory isn't where the Wii has it");

namespace {

struct Arena {
    void* low;
    void* high;
};

// The game reads each end, takes what it wants and sets the end to what is left, as on the Wii.
Arena& arena(int which) {
    static Arena arenas[2];
    if (!arenas[which].high) gxb_mem_arena(which, &arenas[which].low, &arenas[which].high);
    return arenas[which];
}

}  // namespace

extern "C" {

void* OSGetArenaLo() { return arena(GXB_MEM1).low; }
void* OSGetArenaHi() { return arena(GXB_MEM1).high; }
void OSSetArenaLo(void* low) { arena(GXB_MEM1).low = low; }
void OSSetArenaHi(void* high) { arena(GXB_MEM1).high = high; }
void* OSGetMEM2ArenaLo() { return arena(GXB_MEM2).low; }
void* OSGetMEM2ArenaHi() { return arena(GXB_MEM2).high; }
void OSSetMEM2ArenaHi(void* high) { arena(GXB_MEM2).high = high; }

// The SDK's own heaps: the game asks for room for their table and then makes none.
void* OSInitAlloc(void* low, void*, int) { return low; }

// Only JUTException's constructor calls it, to allow every access.
void OSProtectRange(u32, void*, u32, u32) {}

// --- caches ---
// The game calls these for each thing it hands to the GPU, the sound chip or the disc, about 150 places. On x86:
//   GPU reads what the CPU wrote   marked here, written back once per start of the GPU: gxb_mem_gpu_sync()
//   disc and sound                 both are ordinary PCI devices, and the CPU's caches follow what those read and write
//   CPU reads what the GPU wrote   through gxb_gpu_combined(), never through the cached address
//   new code                       the CPU notices by itself
void DCStoreRange(void* start, u32 bytes) { gxb_mem_cpu_wrote(start, bytes); }
void DCStoreRangeNoSync(void* start, u32 bytes) { gxb_mem_cpu_wrote(start, bytes); }
void DCFlushRange(void* start, u32 bytes) { gxb_mem_cpu_wrote(start, bytes); }
void DCFlushRangeNoSync(void* start, u32 bytes) { gxb_mem_cpu_wrote(start, bytes); }
void DCInvalidateRange(void*, u32) {}
void ICInvalidateRange(void*, u32) {}

// Whole 32-byte lines, as on the Wii: the ones that the range touches.
void DCZeroRange(void* start, u32 bytes) {
    if (!bytes) return;
    u32 first = reinterpret_cast<u32>(start) & ~31u;
    u32 last = (reinterpret_cast<u32>(start) + bytes + 31) & ~31u;
    memset(reinterpret_cast<void*>(first), 0, last - first);
}

// 16 KB of cache used as memory. Only the movie player turns it on, for a decoder that src/sdk/thp/ replaces, and nothing asks for
// its address, so there is no memory behind it.
void LCEnable() {}
void LCDisable() {}

// --- MEMAllocator ---
void* MEMAllocFromAllocator(MEMAllocator* allocator, u32 bytes) { return allocator->pFunc->pfAlloc(allocator, bytes); }
void MEMFreeToAllocator(MEMAllocator* allocator, void* block) { allocator->pFunc->pfFree(allocator, block); }

}  // extern "C"

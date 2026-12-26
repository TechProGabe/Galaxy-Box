// Memory: the one way to get it. Every block belongs to a line of port/ledger.toml, and going over that line's budget stops
// the program with a message that says who, what and how much. docs/memory.md has the rules and what each line holds.
//
// Works from C and C++, in game code and in src/hw/ alike, so it uses only built-in types. The bookkeeping is in
// src/sdk/mem/, the same for the console and the host build; src/hw/mem.cpp and src/host/pools.cpp get the memory itself.
#pragma once

#include <stdint.h>

// Names the ledger line that a block is on. tools/ledger.py finds it in the source and checks it; it does nothing here:
//   gxb_mem_take("audio", "streams", GXB_POOL("audio", 256 * 1024), 0, GXB_MEM_CACHED);
#define GXB_POOL(id, bytes) (bytes)

// Which parts of the game's memory have a size that the compiler must know. The rest is read from the ledger.
#define GXB_MEM_ARAM_BYTES (3128u * 1024u)  // audio.aram; src/sdk/mem/pools.cpp checks that they agree

// --- addresses ---------------------------------------------------------------------------------------------------------
// The Xbox has one memory for CPU and GPU. Contiguous memory is at 0x80000000 + its physical address, which is where the Wii
// has it too. So on both, the top bit is set in every pointer into the game's heaps. Not so for the program itself, its
// statics (from 0x00010000) and gxb_mem_take_pages(): those are below, and the GPU can't read them. Thread stacks are at
// 0xD0000000 and up. The physical address is what the GPU is given; OSCachedToPhysical() and its relatives mean the same.
#define GXB_MEM_CACHED_BASE 0x80000000u
#if defined(__linux__)
#define GXB_MEM_COMBINED_BASE GXB_MEM_CACHED_BASE  // the host build has no second view
#else
#define GXB_MEM_COMBINED_BASE 0xF0000000u  // all of physical memory again, write-combined
#endif

static inline uint32_t gxb_gpu_address(const void* contiguous) { return (uint32_t)(uintptr_t)contiguous & 0x0FFFFFFFu; }
static inline void* gxb_gpu_cached(uint32_t physical) { return (void*)(uintptr_t)(physical | GXB_MEM_CACHED_BASE); }
// For writing in order, or for reading what the GPU wrote. Never mix with writes through the cached address.
static inline void* gxb_gpu_combined(uint32_t physical) { return (void*)(uintptr_t)(physical | GXB_MEM_COMBINED_BASE); }
// False for statics, stacks and gxb_mem_take_pages(), whose addresses mean nothing to the GPU.
static inline int gxb_gpu_can_see(const void* p) {
    uint32_t top = (uint32_t)(uintptr_t)p >> 28;
    return top == GXB_MEM_CACHED_BASE >> 28 || top == GXB_MEM_COMBINED_BASE >> 28;
}

#ifdef __cplusplus
extern "C" {
#endif

// --- start -------------------------------------------------------------------------------------------------------------
// Console only. When memory runs out, `show` gets the message, with line breaks, before gxb_fatal() writes the report and stops.
// It may be called on any thread, so it must only draw, and not wait for anything.
void gxb_mem_show(void (*show)(const char* text));

// Console only, once, before anything else allocates: takes every page above 64 MB and keeps it. Returns the MB that the
// program can use from now on: 64, or 128 if the hold failed, which is logged and marked in every report.
uint32_t gxb_mem_hold(void);

// --- blocks ------------------------------------------------------------------------------------------------------------
enum {
    GXB_MEM_CACHED,    // for the CPU. If the GPU reads it, call gxb_mem_cpu_wrote() after writing
    GXB_MEM_COMBINED,  // write-combined: the CPU writes it once, in order, and never reads it. Seen by the GPU
    GXB_MEM_UNCACHED,  // small things that both sides change
};

// Never null: these stop when there is no room. `id` is a pool in port/ledger.toml, `name` says what it is for, in the log.
// Contiguous, for the GPU or sound. `align` is a power of two; 0 means 4096, the least there is.
void* gxb_mem_take(const char* id, const char* name, uint32_t bytes, uint32_t align, int mode);
// For the CPU only: scattered 4 KB pages, so it can't fail because free memory is in pieces.
void* gxb_mem_take_pages(const char* id, const char* name, uint32_t bytes, int mode);
void gxb_mem_give(void* block);  // null is fine
// Memory that a library or the kernel takes by itself: Direct3D's buffers, a thread's stack. Counted like a block.
void gxb_mem_note(const char* id, const char* name, uint32_t bytes);

uint32_t gxb_mem_budget(const char* id);
uint32_t gxb_mem_used(const char* id);  // of the budget, with the lines inside it

// --- the game's arenas ---------------------------------------------------------------------------------------------------
// MEM1 and MEM2 of the Wii: one contiguous block, or two if there is no single piece that big. Taken at the first call.
enum { GXB_MEM1, GXB_MEM2 };
int gxb_mem_arena_open(void);  // 0 when the memory isn't there; nothing is taken then
void gxb_mem_arena(int which, void** low, void** high);  // opens them if needed, and stops when that fails

// --- caches --------------------------------------------------------------------------------------------------------------
// The CPU wrote cached memory that the GPU will read. Costs one store, so call it as often as the game does.
void gxb_mem_cpu_wrote(const void* start, uint32_t bytes);
// Call this before writing commands that make the GPU read such memory, not just before a kick: Direct3D also kicks by itself
// when enough is waiting. Writes the caches back if anything was marked since the last time, else only empties the
// write-combining buffers.
void gxb_mem_gpu_sync(void);

// Console only, and only in a build made for it: measures the cache modes and logs a table. Uses the back buffer.
void gxb_mem_cache_test(void* d3d_device, uint64_t (*time_ns)(void));

// --- reports ---------------------------------------------------------------------------------------------------------------
// The [mem] lines that `tools/ledger.py report` and `peaks` read.
void gxb_mem_report(void);
// For a crash report: the same from our own tables only, so it reads no heap, takes no lock, and works after anything broke.
void gxb_mem_crash_lines(void (*print)(const char* format, ...));
// Around freeing a scene: the first writes a report and names the scene, the second logs what was freed and what stayed.
void gxb_mem_scene_end(const char* scene);
void gxb_mem_scene_freed(void);

// A heap of the game that fills an arena part, so the report shows what is used inside. `read` gives its size and free bytes.
void gxb_mem_watch(const char* id, void* heap, void* start, void (*read)(void* heap, uint32_t* size, uint32_t* free));
void gxb_mem_unwatch(void* heap);
// The heaps that are watched, one after another: its line, size, and bytes in use, now and at most. 0 when there is no such index.
int gxb_mem_heap_at(int index, const char** id, uint32_t* size, uint32_t* used, uint32_t* peak);
// From now on the peaks of the game's heaps start again with every scene, when the last one has been freed (H08). Its report is written before.
void gxb_mem_peaks_by_scene(void);
void gxb_mem_watch_peak(void* heap);  // after each allocation; does nothing for a heap that isn't watched
void gxb_mem_heap_full(const void* start, uint32_t asked, int align, uint32_t biggest, uint32_t free);  // logs and stops

#ifdef __cplusplus
}

// src/sdk/mem/heaps.cpp, for the patches in JKRHeap.cpp and HeapMemoryWatcher.cpp.
class JKRHeap;
void gxbHeapWatch(const char* id, JKRHeap* heap);
void gxbHeapForget(JKRHeap* heap);
void gxbHeapAllocated(JKRHeap* heap);
void gxbHeapFull(void* heap, unsigned long bytes, int align);
// src/sdk/mem/beside.cpp: what one of the scene's two heaps has no room for goes to the other
void gxbSceneHeaps(JKRHeap* napa, JKRHeap* gddr);
void gxbSceneHeapsEnd();  // before either is destroyed
void* gxbSceneAlloc(JKRHeap* heap, unsigned long bytes, int align);  // null: not one of them, or no room in either
#endif

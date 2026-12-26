// The host's side of include/gxb/mem.h: memory from Linux, with the budgets and the bookkeeping of the console's build.
//
// Blocks come from the C library one by one, so AddressSanitizer sees reads past their end. The game's arenas are mapped at
// 0x80000000, where the console has contiguous memory, so pointers into the game's heaps have the same top bit here.
#include "gxb/mem.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "host/host.h"
#include "sdk/mem/backend.h"

namespace {

// Recursive, as on the console.
pthread_mutex_t mutex = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;

struct Mapping {
    void* at;
    uint32_t bytes;
};
Mapping arenas[2];
uint32_t next_arena = GXB_MEM_CACHED_BASE;

void* take_arena(uint32_t bytes) {
    for (Mapping& arena : arenas) {
        if (arena.at) continue;
        void* want = reinterpret_cast<void*>(next_arena);
        void* at = mmap(want, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (at == MAP_FAILED) return nullptr;
        if (at != want) {  // a kernel older than 4.17 takes the address as a wish
            munmap(at, bytes);
            return nullptr;
        }
        arena = {at, bytes};
        next_arena += bytes;
        return at;
    }
    return nullptr;
}

}  // namespace

extern "C" {

void gxb_mem_show(void (*)(const char*)) {}
uint32_t gxb_mem_hold(void) { return 64; }

void* gxb_mem_backend_take(int kind, uint32_t bytes, uint32_t align, int) {
    void* at = nullptr;
    if (kind == GXB_BLOCK_ARENA) {
        at = take_arena(bytes);
        if (!at) return nullptr;
    } else if (posix_memalign(&at, align, bytes ? bytes : 1) != 0) {
        return nullptr;
    }
    memset(at, 0xCD, bytes);
    return at;
}

void gxb_mem_backend_give(int kind, void* block) {
    if (kind != GXB_BLOCK_ARENA) {
        free(block);
        return;
    }
    for (Mapping& arena : arenas) {
        if (arena.at != block) continue;
        munmap(arena.at, arena.bytes);
        arena.at = nullptr;
    }
}

uint32_t gxb_mem_backend_in_use(void) { return 0; }  // Linux's figure would mean nothing: the ledger's lines are added up
uint32_t gxb_mem_backend_image(void) { return 0; }
int gxb_mem_backend_held(void) { return 1; }

void gxb_mem_backend_lock(void) { pthread_mutex_lock(&mutex); }
void gxb_mem_backend_unlock(void) { pthread_mutex_unlock(&mutex); }

void gxb_mem_backend_write_back(void) {}
void gxb_mem_backend_fence(void) {}

void gxb_mem_backend_log(const char* line) { gxb::host::log_line("%s", line); }
[[noreturn]] void gxb_mem_backend_stop(const char*, int out_of_memory) {
    gxb::host::quit(out_of_memory ? gxb::host::kOutOfMemory : gxb::host::kFailed);
}

}  // extern "C"

namespace gxb::host {

void* pool_take(const char* id, uint32_t bytes) { return gxb_mem_take(id, "host", bytes, 0, GXB_MEM_CACHED); }
void pool_give(void* at) { gxb_mem_give(at); }
uint32_t pool_used(const char* id) { return gxb_mem_used(id); }
uint32_t pool_budget(const char* id) { return gxb_mem_budget(id); }

}  // namespace gxb::host

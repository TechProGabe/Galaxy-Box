// What the bookkeeping in pools.cpp needs from the machine: src/hw/mem.cpp on the console, src/host/pools.cpp in the host
// build, a model in tests/mem/pools_test.cpp.
#pragma once

#include <stdint.h>

extern "C" {

enum { GXB_BLOCK_PAGES, GXB_BLOCK_CONTIGUOUS, GXB_BLOCK_ARENA };

void* gxb_mem_backend_take(int kind, uint32_t bytes, uint32_t align, int mode);  // null when there is no room
void gxb_mem_backend_give(int kind, void* block);
uint32_t gxb_mem_backend_in_use(void);  // bytes in use on a 64 MB machine, or 0 if it can't tell
uint32_t gxb_mem_backend_image(void);   // the program itself in memory, or 0
int gxb_mem_backend_held(void);         // 0 if this machine has more than 64 MB and the rest could not be held
void gxb_mem_backend_lock(void);
void gxb_mem_backend_unlock(void);
void gxb_mem_backend_write_back(void);  // everything in the CPU's caches is in memory when this returns
void gxb_mem_backend_fence(void);       // the same for the write-combining buffers
void gxb_mem_backend_log(const char* line);
[[noreturn]] void gxb_mem_backend_stop(const char* text, int out_of_memory);

}

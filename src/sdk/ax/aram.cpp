// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Wii's sample memory (ARAM) is the first part of MEM2 here. The game copies waves into it with ARStartDMA and otherwise
// only keeps offsets, so nothing else had to change. The copy goes past the CPU's cache, because nobody says whether the sound
// chip sees it (docs/audio.md). That also keeps a file of 1 MB from emptying the cache of everything else.
#include "gxb/game_audio.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "sdk/ax/aram.h"

#include <revolution/aralt.h>
#include <cstring>

namespace {

unsigned char* cached;    // the block as the game's heaps know it
unsigned char* combined;  // the same, write-combined
u32 taken = GXB_ARAM_RESERVED;

void open() {
    if (cached) return;
    void *low, *high;
    gxb_mem_arena(GXB_MEM2, &low, &high);
    // Whatever was written here before must leave the cache now, or it would land on top of the samples later.
    gxb_mem_cpu_wrote(low, GXB_MEM_ARAM_BYTES);
    gxb_mem_gpu_sync();
    cached = static_cast<unsigned char*>(low);
#if defined(__i386__)
    combined = static_cast<unsigned char*>(gxb_gpu_combined(gxb_gpu_address(low)));
#else
    combined = cached;  // the tests on this computer
#endif
    __builtin_memset(combined, 0, GXB_ARAM_RESERVED);
}

// Empties the write-combining buffers: the chip may read this at once.
void done_writing() {
#if defined(__i386__)
    __asm__ volatile("sfence" ::: "memory");
#endif
}

bool inside(u32 address, u32 bytes) {
    return address >= GXB_ARAM_RESERVED && address <= GXB_MEM_ARAM_BYTES && bytes <= GXB_MEM_ARAM_BYTES - address;
}

}  // namespace

unsigned char* gxbAramBlock() {
    open();
    return cached;
}

void gxbAramWrite(unsigned address, const void* from, unsigned bytes) {
    open();
    memcpy(combined + address, from, bytes);
    done_writing();
}

void gxbAramClear(unsigned address, unsigned bytes) {
    open();
    __builtin_memset(combined + address, 0, bytes);
    done_writing();
}

// The CPU waits for each load from this memory, so the loads are 16 bytes each.
void gxbAramRead(unsigned address, void* to, unsigned bytes) {
    typedef float Four __attribute__((vector_size(16)));
    open();
    const Four* from = reinterpret_cast<const Four*>(combined + (address & ~15u));
    unsigned char* out = static_cast<unsigned char*>(to);
    for (unsigned skip = address & 15; bytes; skip = 0) {
        const Four loaded = *from++;
        const unsigned part = bytes < 16 - skip ? bytes : 16 - skip;
        memcpy(out, reinterpret_cast<const unsigned char*>(&loaded) + skip, part);
        out += part, bytes -= part;
    }
}

extern "C" {

u32 ARInit(u32*, u32) {
    open();
    return GXB_ARAM_RESERVED;
}

u32 ARGetBaseAddress() { return GXB_ARAM_RESERVED; }

// JKRAram gives audio GXB_MEM_ARAM_BYTES, and the graphics the rest after what is reserved: nothing.
u32 ARGetSize() { return GXB_MEM_ARAM_BYTES + GXB_ARAM_RESERVED; }

u32 ARAlloc(u32 bytes) {
    const u32 address = taken;
    taken += bytes;
    return address;
}

void ARQInit() {}

// type 0: to the sample memory. 1: back.
void ARStartDMA(u32 type, u32 main, u32 aram, u32 bytes) {
    void* memory = reinterpret_cast<void*>(static_cast<uintptr_t>(main));
    if (!inside(aram, bytes)) {
        static unsigned char told;
        if (!told) gxb_log("audio: a copy of %u bytes, sample memory at %x", static_cast<unsigned>(bytes), static_cast<unsigned>(aram));
        gxb_log_once(&told, "audio: that is outside the sample memory. Not copied; what was to be there sounds wrong");
        return;
    }
    if (type) {
        open();
        memcpy(memory, combined + aram, bytes);
    } else {
        gxbAramWrite(aram, memory, bytes);
    }
}

}  // extern "C"

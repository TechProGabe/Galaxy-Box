// SPDX-License-Identifier: GPL-3.0-or-later
//
// DirectSound's memory. Its library makes its objects with the C++ operator `new` and leaves that to the program. In this program `new` is the
// game's, JKRHeap's: it gives nothing before the game has made its first heap, which is when the sound starts, and later it would put the sound
// chip's objects into whatever heap the game is just using. So cmake/xbe.cmake links a copy of the library in which `new`, `delete` and three kernel
// calls have the names below. `new` takes from the kernel's pool, as Microsoft's own library did.
//
// Built without LTO, because a library refers to these names.
//
// Memory: about 40 bytes of state. What DirectSound takes is on the ledger's audio.hw line.
#include "hw/audio_memory.h"

#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

#include "gxb/log.h"

namespace gxb::audio {

constexpr uint32_t kChip = 0xFE800000, kCodec = 0xFEC00100, kOut = kCodec + 0x10, kDigital = kCodec + 0x70;

Taken taken;
#if GXB_AUDIO_TRACE
bool say_all = true;
uint8_t say_steps = 1;
void trace_voices() {
    gxb_log("audio: DirectSound is there, now its voices");
    say_all = false;
}
#endif

namespace {

void* pool(uint32_t bytes, const char* what) {
    void* const block = ExAllocatePool(bytes);  // GXB_NOT_A_POOL: DirectSound's, which src/hw/audio.cpp measures and notes on the line audio.hw
    ++(block ? taken.objects : taken.failed);
    if (block) taken.object_bytes += ExQueryPoolBlockSize(block);
    if (!block || say_all) gxb_log("audio: %s of %lu bytes: %p%s", what, static_cast<ULONG>(bytes), block, block ? "" : ". NO MEMORY");
    return block;
}

uint8_t read8(uint32_t at) { return *reinterpret_cast<const volatile uint8_t*>(at); }
uint16_t read16(uint32_t at) { return *reinterpret_cast<const volatile uint16_t*>(at); }
uint32_t read32(uint32_t at) { return *reinterpret_cast<const volatile uint32_t*>(at); }

}  // namespace

void say_units(const char* when) {
    gxb_log("audio: %s: chip status %08x, interrupts %08x, front end %08x, setup engine %08x, processors %x %x", when,
            read32(kChip + 0x1000), read32(kChip + 0x1004), read32(kChip + 0x1100), read32(kChip + 0x2000), read32(kChip + 0x3FFFC), read32(kChip + 0x5FFFC));
    gxb_log("audio: %s: codec control %08x, status %08x; out at %u of %u, state %04x, control %02x; digital at %u of %u, state %04x, control %02x", when,
            read32(kCodec + 0x2C), read32(kCodec + 0x30), read8(kOut + 4), read8(kOut + 5), read16(kOut + 6), read8(kOut + 0xB), read8(kDigital + 4),
            read8(kDigital + 5), read16(kDigital + 6), read8(kDigital + 0xB));
}

void rest() {
    *reinterpret_cast<volatile uint8_t*>(kOut + 0xB) = 0;  // stop, no interrupts
    *reinterpret_cast<volatile uint8_t*>(kDigital + 0xB) = 0;
    const uint32_t engine = read32(kChip + 0x2000);
    *reinterpret_cast<volatile uint32_t*>(kChip + 0x2000) = engine & ~0x18u;  // voices aren't worked on any more
}

}  // namespace gxb::audio

using namespace gxb::audio;

extern "C" {

void* __cdecl gxb_dsound_new(size_t bytes) { return pool(bytes, "object"); }
void __cdecl gxb_dsound_delete(void* block) {
    if (block) ExFreePool(block);
}

static PVOID __stdcall table(SIZE_T bytes) { return pool(bytes, "table"); }

static PVOID __stdcall contiguous(SIZE_T bytes, ULONG_PTR lowest, ULONG_PTR highest, ULONG align, ULONG protect) {
    // GXB_NOT_A_POOL: as above
    void* const block = MmAllocateContiguousMemoryEx(bytes, lowest, highest, align, protect);
    ++(block ? taken.contiguous : taken.failed);
    if (block) taken.contiguous_bytes += MmQueryAllocationSize(block);
    if (!block || say_all) {
        gxb_log("audio: contiguous, %lu bytes from %08lx to %08lx, to %lu, protection %lx: %p%s", static_cast<ULONG>(bytes), static_cast<ULONG>(lowest),
                static_cast<ULONG>(highest), align, protect, block, block ? "" : ". NO MEMORY");
    }
    return block;
}

static BOOLEAN __stdcall connect(PKINTERRUPT interrupt) {
    if (say_all) gxb_log("audio: connecting interrupt level %lu", interrupt->Irql);
    const BOOLEAN good = KeConnectInterrupt(interrupt);
    if (!good || say_all) gxb_log("audio: interrupt level %lu: %s", interrupt->Irql, good ? "connected" : "NOT CONNECTED");
    return good;
}

// The library calls the kernel through a pointer. These are the pointers it finds.
decltype(&table) gxb_dsound_pool = table;
decltype(&contiguous) gxb_dsound_contiguous = contiguous;
decltype(&connect) gxb_dsound_connect = connect;

}  // extern "C"

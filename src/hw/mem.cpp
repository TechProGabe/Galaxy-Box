// The console's side of include/gxb/mem.h: the kernel's memory calls, the 64 MB hold and the CPU's caches. This is the only
// file that asks the kernel for memory. Who may have how much is decided in src/sdk/mem/pools.cpp.
//
// Costs no memory of its own. gxb_mem_hold() runs once at boot, on the main thread; the rest on any thread, but not at raised
// IRQL: the kernel's memory calls don't allow it.
#include <stdint.h>
#include <stdio.h>

#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "hw/mem_hold.h"
#include "sdk/mem/backend.h"

namespace {

void (*show_hook)(const char*);
gxb::Hold hold;

// Set up before main(), so it is there for whoever allocates first.
struct Guard {
    CRITICAL_SECTION section;
    Guard() { InitializeCriticalSection(&section); }
} guard;

MM_STATISTICS statistics() {
    MM_STATISTICS stats = {};
    stats.Length = sizeof stats;
    MmQueryStatistics(&stats);
    return stats;
}

struct Kernel {
    uint32_t total() { return statistics().TotalPhysicalPages; }
    uint32_t free() { return statistics().AvailablePages; }
    bool claim(uint32_t bytes, uint32_t low, uint32_t high) {
        // GXB_NOT_A_POOL: memory that a 64 MB console doesn't have, taken so that nobody uses it
        return MmAllocateContiguousMemoryEx(bytes, low, high, 0, PAGE_READWRITE) != nullptr;
    }
    // GXB_NOT_A_POOL: the same, one page at a time
    void* page() { return MmAllocateSystemMemory(gxb::kHoldPage, PAGE_READWRITE); }
    void give(void* page) { MmFreeSystemMemory(page, gxb::kHoldPage); }
    uint32_t physical(void* page) { return static_cast<uint32_t>(MmGetPhysicalAddress(page)); }
};

// Our own XBE's header, which the kernel leaves in memory: xbe.cmake checks the same two fields in the file.
uint32_t xbe_header(uint32_t offset) { return *reinterpret_cast<const volatile uint32_t*>(0x00010000u + offset); }
constexpr uint32_t kImageSize = 0x10C, kStackSize = 0x130;

ULONG protection(int mode) {
    return PAGE_READWRITE | (mode == GXB_MEM_COMBINED ? PAGE_WRITECOMBINE : mode == GXB_MEM_UNCACHED ? PAGE_NOCACHE : 0);
}

}  // namespace

extern "C" {

void gxb_mem_show(void (*show)(const char* text)) { show_hook = show; }

uint32_t gxb_mem_hold(void) {
    Kernel kernel;
    hold = gxb::hold_upper(kernel);
    char line[200];
    if (hold.total <= gxb::kHoldPages) {
        snprintf(line, sizeof line, "mem: a console with %u MB", static_cast<unsigned>(hold.total / 256));
    } else if (hold.by_bios) {
        snprintf(line, sizeof line, "mem: a console with %u MB, and the BIOS keeps to the XBE's 64 MB flag",
                 static_cast<unsigned>(hold.total / 256));
    } else {
        snprintf(line, sizeof line, "mem: a console with %u MB; held %u KB above 64 MB and %u KB below for what was in use above%s",
                 static_cast<unsigned>(hold.total / 256), static_cast<unsigned>(hold.held * 4),
                 static_cast<unsigned>(hold.ballast * 4), hold.ok ? "" : ". THAT IS NOT ALL OF IT: going on with more than 64 MB");
    }
    gxb_mem_backend_log(line);
    gxb_mem_note("system.stack_main", "main thread", xbe_header(kStackSize));
    return hold.ok ? 64 : hold.total / 256;
}

void* gxb_mem_backend_take(int kind, uint32_t bytes, uint32_t align, int mode) {
    if (kind == GXB_BLOCK_PAGES) {
        // GXB_NOT_A_POOL: the caller names the line
        return VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, protection(mode));
    }
    // Never above 64 MB, so a build that works here works there, even when the hold failed.
    // GXB_NOT_A_POOL: the caller names the line
    return MmAllocateContiguousMemoryEx(bytes, 0, gxb::kHoldLimit - 1, align, protection(mode));
}

void gxb_mem_backend_give(int kind, void* block) {
    if (kind == GXB_BLOCK_PAGES) {
        VirtualFree(block, 0, MEM_RELEASE);
    } else {
        MmFreeContiguousMemory(block);
    }
}

uint32_t gxb_mem_backend_in_use(void) {
    MM_STATISTICS stats = statistics();
    gxb::Hold now = hold;
    now.total = stats.TotalPhysicalPages;
    return now.in_use(stats.AvailablePages) * gxb::kHoldPage;
}

int gxb_mem_backend_held(void) { return hold.ok || statistics().TotalPhysicalPages <= gxb::kHoldPages; }
uint32_t gxb_mem_backend_image(void) { return xbe_header(kImageSize); }

void gxb_mem_backend_lock(void) { EnterCriticalSection(&guard.section); }
void gxb_mem_backend_unlock(void) { LeaveCriticalSection(&guard.section); }

void gxb_mem_backend_write_back(void) { __asm__ volatile("wbinvd" : : : "memory"); }
void gxb_mem_backend_fence(void) { __asm__ volatile("sfence" : : : "memory"); }

void gxb_mem_backend_log(const char* line) { gxb_log("%s", line); }

[[noreturn]] void gxb_mem_backend_stop(const char* text, int) {
    if (show_hook) show_hook(text);
    char line[160];
    uint32_t used = 0;
    for (; *text && used < sizeof line - 3; ++text) {
        if (*text == '\n') line[used++] = ',';
        line[used++] = *text == '\n' ? ' ' : *text;
    }
    line[used] = '\0';
    gxb_fatal("%s", line);
}

}  // extern "C"

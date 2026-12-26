// Makes a 128 MB console behave like one with 64: takes every page above 64 MB before anything else can, and gives none of
// them back. The kernel, Direct3D and we then allocate from what is left, and run out where a 64 MB console would.
//
// The way of claiming the upper half, big pieces first, is that of Prime-X, xbox/src/hw/xhw_sys.c, xhw_mem_hold_upper
// (GPL-3.0-or-later), at commit 429ece07. The rest is ours. No kernel calls here, so tests/mem can run it on a model of one.
#pragma once

#include <stdint.h>

namespace gxb {

constexpr uint32_t kHoldPage = 4096;
constexpr uint32_t kHoldLimit = 0x04000000u;                   // the first address that a 64 MB console doesn't have
constexpr uint32_t kHoldPages = kHoldLimit / kHoldPage;        // what a 64 MB console has
constexpr uint32_t kHoldMostInUse = 16u * 1024 * 1024 / kHoldPage;  // more than the kernel and the XBE can ever take
constexpr uint32_t kHoldSpare = 1024 * 1024 / kHoldPage;       // left alone while searching page by page

struct Hold {
    uint32_t total = 0;     // pages the console has
    uint32_t held = 0;      // pages above 64 MB that are ours, or that the BIOS keeps from us
    uint32_t ballast = 0;   // pages below 64 MB, held in place of those above that were in use already
    bool by_bios = false;   // the XBE's 64 MB flag did the work
    bool ok = false;        // the rest of the program gets what a 64 MB console would give it

    // Of the pages in use, those that would also be in use on a 64 MB console.
    uint32_t in_use(uint32_t free) const { return total - free - held - ballast; }
};

// Kernel has: uint32_t total(), uint32_t free(), both in pages;
//   bool claim(uint32_t bytes, uint32_t low, uint32_t high)   takes one piece in that range of physical addresses for good
//   void* page(), void give(void*), uint32_t physical(void*)  one page, wherever the kernel likes
template <typename Kernel>
uint32_t hold_range(Kernel& kernel, uint32_t low, uint32_t high, uint32_t most) {
    static const uint32_t kPieces[] = {4096u * 1024, 1024u * 1024, 64u * 1024, kHoldPage};
    uint32_t pages = 0;
    for (uint32_t bytes : kPieces) {
        while (pages + bytes / kHoldPage <= most && kernel.claim(bytes, low, high)) pages += bytes / kHoldPage;
    }
    return pages;
}

template <typename Kernel>
Hold hold_upper(Kernel& kernel) {
    Hold hold;
    hold.total = kernel.total();
    if (hold.total <= kHoldPages) {
        hold.ok = true;
        return hold;
    }
    const uint32_t upper = hold.total - kHoldPages;
    hold.held = hold_range(kernel, kHoldLimit, hold.total * kHoldPage - 1, upper);

    // More in use than 64 MB before we have anything: the BIOS counts the upper half as used, which is what the flag is for.
    if (!hold.held && hold.total - kernel.free() > kHoldPages) {
        hold.held = upper;
        hold.by_bios = hold.ok = true;
        return hold;
    }

    // Some kernels may not honor the address range. Then take single pages from anywhere, keep those from above, and give
    // the others back at the end. The pages not to keep are linked through their first word.
    // One pass ends before the kernel runs dry, so it can miss a few; the next one finds them.
    for (uint32_t found = 1; found && hold.held < upper;) {
        void* below = nullptr;
        found = 0;
        while (hold.held < upper && kernel.free() > kHoldSpare) {
            void* page = kernel.page();
            if (!page) break;
            if (kernel.physical(page) >= kHoldLimit) {
                ++found;
                ++hold.held;
            } else {
                *static_cast<void**>(page) = below;
                below = page;
            }
        }
        while (below) {
            void* next = *static_cast<void**>(below);
            kernel.give(below);
            below = next;
        }
    }

    // What was up there before us, part of the kernel or of the XBE, would be below on a 64 MB console. Take as much there.
    const uint32_t before_us = upper - hold.held;
    if (before_us > kHoldMostInUse) return hold;  // that isn't in use, it's memory we were refused
    hold.ballast = hold_range(kernel, 0, kHoldLimit - 1, before_us);
    hold.ok = hold.ballast == before_us;
    return hold;
}

}  // namespace gxb

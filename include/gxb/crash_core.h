// The part of the crash report that needs no console: finding the calls on a stack. Shared by src/hw/crash.cpp and
// tests/crash/. Everyone else uses gxb/crash.h.
#pragma once

#include <stdint.h>

namespace gxb::core {

// Machine code that is in memory. `bytes` is where it can be read; on the console that is `start` itself.
struct CodeRange {
    uint32_t start, end;
    const uint8_t* bytes;
};

inline const CodeRange* find_code(const CodeRange* ranges, uint32_t count, uint32_t address) {
    for (uint32_t i = 0; i < count; ++i) {
        if (address >= ranges[i].start && address < ranges[i].end) return &ranges[i];
    }
    return nullptr;
}

struct Frame {
    uint32_t address;  // where the call returns to
    uint32_t target;   // what it called, 0 when the instruction doesn't say (through a pointer or a register)
};

// Is the instruction that ends at `address` a call? Release builds have no frame pointers, so this is how a return address
// is told from any other number on the stack. It can still be an old one that nobody has overwritten: "likely", not sure.
// sym.py drops doubt further by comparing `target` with the function the next frame is in.
inline bool after_call(const CodeRange* ranges, uint32_t count, uint32_t address, Frame* frame) {
    const CodeRange* range = find_code(ranges, count, address);
    if (!range) return false;
    uint32_t before = address - range->start;
    const uint8_t* at = range->bytes + before;
    if (before >= 5 && at[-5] == 0xE8) {
        uint32_t step = at[-4] | static_cast<uint32_t>(at[-3]) << 8 | static_cast<uint32_t>(at[-2]) << 16 |
                        static_cast<uint32_t>(at[-1]) << 24;
        if (find_code(ranges, count, address + step)) {
            *frame = {address, address + step};
            return true;
        }
    }
    // FF /2: call through a register or memory. The byte after FF has 2 in its middle bits, and its length must fit.
    for (uint32_t length = 2; length <= 7 && length <= before; ++length) {
        const uint8_t* code = at - length;
        if (code[0] != 0xFF || (code[1] >> 3 & 7) != 2) continue;
        uint32_t mode = code[1] >> 6, base = code[1] & 7, need = 2;
        if (mode != 3) {
            if (base == 4) {
                if (length < 3) continue;
                ++need;
                if (mode == 0 && (code[2] & 7) == 5) need += 4;
            } else if (mode == 0 && base == 5) {
                need += 4;
            }
            need += mode == 1 ? 1 : mode == 2 ? 4 : 0;
        }
        if (need != length) continue;
        *frame = {address, 0};
        return true;
    }
    return false;
}

// Goes up the stack from `*at` to `end` and stops when `out` is full. `*at` is then where to go on.
inline uint32_t find_calls(const uint32_t** at, const uint32_t* end, const CodeRange* ranges, uint32_t count, Frame* out,
                           uint32_t room) {
    uint32_t found = 0;
    for (; *at < end && found < room; ++*at) {
        if (after_call(ranges, count, **at, &out[found])) ++found;
    }
    return found;
}

// A thread that lost the CPU in the middle of its own code, so not in a call to the kernel, has an interrupt frame on its
// stack: EIP, code segment 8, flags. This is the only way to see where an endless loop is.
// From Prime-X, xbox/src/hw/xhw_prof.c, xhw_thread_eip() (429ece07, GPL-3.0-or-later).
inline const uint32_t* interrupted_frame(const uint32_t* stack, const uint32_t* end) {
    for (int i = 0; i < 160 && stack + 2 < end; ++i, ++stack) {
        if (stack[1] == 8 && (stack[2] & 0x202) == 0x202 && !(stack[2] & 0xFFC00000u)) return stack;
    }
    return nullptr;
}
inline uint32_t interrupted_at(const uint32_t* stack, const uint32_t* end) {
    const uint32_t* frame = interrupted_frame(stack, end);
    return frame ? *frame : 0;
}

}  // namespace gxb::core

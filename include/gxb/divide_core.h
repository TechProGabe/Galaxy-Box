// Whole-number divisions that x86 refuses and the Wii doesn't (S09): what the instruction is, and what the Wii would have got.
// The part that needs no console, shared by src/hw/crash.cpp and tests/. It runs in an exception, so it uses no floating point.
//
// PowerPC's divw has no exceptions. By 0, and for 0x80000000 / -1, Broadway gives 0, or -1 if the number divided is below 0; divwu by 0
// gives 0 (as Dolphin has it, Interpreter_Integer.cpp). It has no instruction for the rest: compilers calculate a - quotient * b.
// That is the number itself for a division by 0, and 0x7FFFFFFF for 0x80000000 % -1.
#pragma once

#include <stdint.h>

#include "gxb/clock.h"

namespace gxb::core {

struct Divider {
    uint32_t r[8];  // in the order of the instructions: eax, ecx, edx, ebx, esp, ebp, esi, edi
    uint32_t ip;
};

// If the instruction at `code` is a `div` or `idiv` that the CPU refused, sets the registers as above, moves `ip` behind it and is true.
// Anything else changes nothing and is false. load(address) is a byte of the program's memory, and `room` how many bytes there are.
template <class Load> GXB_INTEGER_ONLY inline bool divide_as_the_wii(Divider& now, const uint8_t* code, uint32_t room, const Load& load) {
    uint32_t at = 0, bytes = 4;
    // The size prefix, and segments: all but fs and gs start at 0. Nothing else belongs before a division
    for (;; ++at) {
        if (at >= room || at > 4) return false;
        if (code[at] == 0x66) bytes = 2;
        else if (code[at] != 0x26 && code[at] != 0x2E && code[at] != 0x36 && code[at] != 0x3E) break;
    }
    if (room - at < 2 || (code[at] & 0xFE) != 0xF6) return false;
    if (code[at] == 0xF6) bytes = 1;
    const uint32_t mode = code[at + 1] >> 6, kind = code[at + 1] >> 3 & 7, base = code[at + 1] & 7;
    if (kind < 6) return false;  // test, not, neg, mul
    const bool is_signed = kind == 7;
    at += 2;

    uint32_t by = 0;
    if (mode == 3) {
        by = bytes == 1 ? now.r[base & 3] >> (base & 4 ? 8 : 0) : now.r[base];
    } else {
        uint32_t place = 0, low = base, extra = mode == 1 ? 1 : mode == 2 ? 4 : 0;
        if (base == 4) {
            if (at >= room) return false;
            const uint32_t index = code[at] >> 3 & 7;
            if (index != 4) place = now.r[index] << (code[at] >> 6);
            low = code[at++] & 7;
        }
        if (mode == 0 && low == 5) extra = 4;
        else place += now.r[low];
        if (room - at < extra) return false;
        if (extra == 1) place += static_cast<uint32_t>(static_cast<int8_t>(code[at]));
        for (uint32_t i = 0; extra == 4 && i < 4; ++i) place += static_cast<uint32_t>(code[at + i]) << i * 8;
        at += extra;
        for (uint32_t i = 0; i < bytes; ++i) by |= static_cast<uint32_t>(load(place + i)) << i * 8;
    }

    // The number divided is twice as wide. The compiler only ever fills that up from one of the plain size
    const uint32_t unused = 32 - bytes * 8;
    const auto whole = [&](uint32_t v) GXB_INTEGER_ONLY {
        v <<= unused;
        return is_signed ? static_cast<uint32_t>(static_cast<int32_t>(v) >> unused) : v >> unused;
    };
    const uint32_t a = whole(now.r[0]), upper = whole(bytes == 1 ? now.r[0] >> 8 : now.r[2]);
    by = whole(by);
    const bool below = is_signed && a >> 31;
    if (upper != (below ? ~0u : 0)) return false;
    uint32_t quotient, rest;
    if (!by) {
        quotient = below ? ~0u : 0, rest = a;
    } else if (is_signed && by == ~0u && a == ~0u << (bytes * 8 - 1)) {
        // Shorter numbers are divided as 32 bits there, where the result fits
        if (bytes == 4) quotient = ~0u, rest = a - 1;
        else quotient = 0 - a, rest = 0;
    } else {
        return false;  // the CPU could have done this one
    }

    if (bytes == 4) {
        now.r[0] = quotient, now.r[2] = rest;
    } else if (bytes == 2) {
        now.r[0] = (now.r[0] & 0xFFFF0000) | (quotient & 0xFFFF), now.r[2] = (now.r[2] & 0xFFFF0000) | (rest & 0xFFFF);
    } else {
        now.r[0] = (now.r[0] & 0xFFFF0000) | (rest & 0xFF) << 8 | (quotient & 0xFF);
    }
    now.ip += at;
    return true;
}

}  // namespace gxb::core

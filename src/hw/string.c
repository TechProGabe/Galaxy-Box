// SPDX-License-Identifier: GPL-3.0-or-later
//
// memcpy, memmove, memset and memcmp (O12), for everything in the program: the game, Direct3D, DirectSound, the compiler's own calls. RXDK's take
// a byte at a time (`rep movsb`, `rep stosb`, `repe cmpsb`). These take four.
//
// - Only integer registers: Direct3D and DirectSound call these in places where they don't expect the FPU's or SSE's to change. CMakeLists.txt
//   has the flags for that, and builds this file without LTO, which would drop it before the compiler asks for it.
// - Nothing beyond either end is read or written, not even in the same word: a block may end where its memory ends, or belong to the GPU.
// - memcpy is memmove. The Wii's copies from the end if the destination is the higher address, so the game may count on it
//   (src/MSL_C/mem.c in Petari), and RXDK's doesn't.
// - Bytes go in the order of their addresses where that is possible, for write-combined memory.
//
// kLong is where the processor's own copy begins to pay for its start, a guess until src/hw/string_test.cpp has run on a console.
// Tests: tests/string/.
#include <stddef.h>
#include <stdint.h>

enum { kLong = 128 };

typedef uint32_t __attribute__((aligned(1), may_alias)) Word;

void* memmove(void* to, const void* from, size_t bytes) {
    uint8_t* d = to;
    const uint8_t* s = from;
    if ((uintptr_t)d - (uintptr_t)s >= bytes) {  // no part of the source is overwritten before it is read
        if (bytes >= 8) {
            for (; (uintptr_t)d & 3; --bytes) *d++ = *s++;
            if (bytes >= kLong) {
                size_t words = bytes / 4;
                __asm__ volatile("cld; rep movsl" : "+D"(d), "+S"(s), "+c"(words) : : "memory");
                bytes &= 3;
            }
            for (; bytes >= 16; bytes -= 16, d += 16, s += 16) {
                const uint32_t a = ((const Word*)s)[0], b = ((const Word*)s)[1];
                ((Word*)d)[0] = a, ((Word*)d)[1] = b;
                const uint32_t e = ((const Word*)s)[2], f = ((const Word*)s)[3];
                ((Word*)d)[2] = e, ((Word*)d)[3] = f;
            }
        }
        for (; bytes >= 4; bytes -= 4, d += 4, s += 4) *(Word*)d = *(const Word*)s;
        for (; bytes; --bytes) *d++ = *s++;
        return to;
    }
    // From the end. The processor's own copy is slow in this direction
    d += bytes, s += bytes;
    if (bytes >= 8) {
        for (; (uintptr_t)d & 3; --bytes) *--d = *--s;
        for (; bytes >= 16; bytes -= 16) {
            d -= 16, s -= 16;
            const uint32_t a = ((const Word*)s)[3], b = ((const Word*)s)[2];
            ((Word*)d)[3] = a, ((Word*)d)[2] = b;
            const uint32_t e = ((const Word*)s)[1], f = ((const Word*)s)[0];
            ((Word*)d)[1] = e, ((Word*)d)[0] = f;
        }
    }
    for (; bytes >= 4; bytes -= 4) d -= 4, s -= 4, *(Word*)d = *(const Word*)s;
    for (; bytes; --bytes) *--d = *--s;
    return to;
}

void* memcpy(void* to, const void* from, size_t bytes) __attribute__((alias("memmove")));

void* memset(void* to, int value, size_t bytes) {
    uint8_t* d = to;
    const uint32_t word = (uint8_t)value * 0x01010101u;
    if (bytes >= 8) {
        for (; (uintptr_t)d & 3; --bytes) *d++ = (uint8_t)word;
        if (bytes >= kLong) {
            size_t words = bytes / 4;
            __asm__ volatile("cld; rep stosl" : "+D"(d), "+c"(words) : "a"(word) : "memory");
            bytes &= 3;
        }
        for (; bytes >= 16; bytes -= 16, d += 16) ((Word*)d)[0] = word, ((Word*)d)[1] = word, ((Word*)d)[2] = word, ((Word*)d)[3] = word;
    }
    for (; bytes >= 4; bytes -= 4, d += 4) *(Word*)d = word;
    for (; bytes; --bytes) *d++ = (uint8_t)word;
    return to;
}

// The difference of the first two bytes that differ, as RXDK's gives it
int memcmp(const void* one, const void* two, size_t bytes) {
    const uint8_t* a = one;
    const uint8_t* b = two;
    for (; bytes >= 8; bytes -= 8, a += 8, b += 8) {
        if (((const Word*)a)[0] != ((const Word*)b)[0]) break;
        if (((const Word*)a)[1] != ((const Word*)b)[1]) break;
    }
    // What is left: less than 8 bytes, or 8 with a difference
    if (bytes >= 4 && *(const Word*)a == *(const Word*)b) bytes -= 4, a += 4, b += 4;
    for (; bytes; --bytes, ++a, ++b) {
        if (*a != *b) return *a - *b;
    }
    return 0;
}

// SPDX-License-Identifier: GPL-3.0-or-later
//
// What picture.cpp needs to be a program of its own for the console's CPU. Compiled with the toolchain, run by test_picture.cpp.
#include "sdk/thp/picture.h"

extern "C" {
void* memset(void* to, int value, unsigned bytes) {
    void* const start = to;
    __asm__ volatile("rep stosb" : "+D"(to), "+c"(bytes) : "a"(value) : "memory");
    return start;
}
void* memcpy(void* to, const void* from, unsigned bytes) {
    void* const start = to;
    __asm__ volatile("rep movsb" : "+D"(to), "+S"(from), "+c"(bytes) : : "memory");
    return start;
}
int entry(const unsigned char* file, unsigned bytes, int width, int height, const gxb::thp::Planes* to, void* work, float* half) {
    const bool good = !gxb::thp::decode_picture(file, bytes, width, height, *to, work);
    *half *= 0.5f;  // as the game's next function might, on the x87 if the compiler likes
    __asm__ volatile("fld1\n\tfaddp" : "=t"(*half) : "0"(*half));
    return good;
}
}

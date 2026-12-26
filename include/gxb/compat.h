/* Included before every Petari file (tools/parse_petari.py passes -include). Gives clang the names Metrowerks' compiler
 * had built in, with the results the Wii's CPU gave. No RXDK or Petari header may be included here: the port layer uses
 * this file too. See "Building Petari for x86" in docs/toolchain.md. */
#ifndef GXB_COMPAT_H
#define GXB_COMPAT_H

/* Set only for our build. Patches use it where Petari's own #else is wrong for a real program. */
#define GXB_PORT 1

/* Things the game takes for granted. If one changes, layouts or names stop matching the port layer. */
#ifdef __cplusplus
#define GXB_STATIC_ASSERT(test, text) static_assert(test, text)
#define GXB_INLINE inline
extern "C" {
#else
#define GXB_STATIC_ASSERT(test, text) _Static_assert(test, text)
#define GXB_INLINE static inline
#endif

enum gxb_enum_check { GXB_ENUM_CHECK };

GXB_STATIC_ASSERT(sizeof(void*) == 4 && sizeof(long) == 4 && sizeof(long long) == 8, "the game needs 32-bit long and pointers");
GXB_STATIC_ASSERT(sizeof(__WCHAR_TYPE__) == 2 && (__WCHAR_TYPE__)-1 > 0, "wchar_t is an unsigned 16-bit type on the Wii");
GXB_STATIC_ASSERT(sizeof(long double) == 8, "build with -mlong-double-64, like RXDK");
GXB_STATIC_ASSERT(sizeof(enum gxb_enum_check) == 4, "enums are int, as with -enum int");
GXB_STATIC_ASSERT((char)-1 < 0, "char is signed in Metrowerks' PowerPC compiler");

/* PowerPC instructions */

GXB_INLINE unsigned long __cntlzw(unsigned long x) {
    /* __builtin_clz(0) is undefined; the instruction gives 32. */
    return x ? (unsigned long)__builtin_clzl(x) : 32;
}

GXB_INLINE long __abs(long x) {
    return x < 0 ? -x : x;
}

GXB_INLINE double __fabs(double x) {
    return __builtin_fabs(x);
}

GXB_INLINE float __fabsf(float x) {
    return __builtin_fabsf(x);
}

/* The Wii gives an estimate good to about 12 bits, which every caller then refines with one Newton step. This gives the
 * exact value, so refined results can differ from the Wii in the last bits. Same special cases: 0 gives infinity, negative
 * numbers give NaN. */
GXB_INLINE float __frsqrte(float x) {
    return 1.0f / __builtin_sqrtf(x);
}

/* Metrowerks compiler built-ins and run-time functions */

GXB_INLINE void* __memcpy(void* dst, const void* src, int size) {
    return __builtin_memcpy(dst, src, (__SIZE_TYPE__)size);
}

/* Despite the name it clamps to the signed 64-bit range. */
GXB_INLINE unsigned long long __cvt_dbl_usll(double x) {
    if (x >= -9223372036854775808.0 && x < 9223372036854775808.0) {
        return (unsigned long long)(long long)x;
    }
    return __builtin_signbit(x) ? 0x8000000000000000ULL : 0x7FFFFFFFFFFFFFFFULL;
}

/* Metrowerks' numbers: 1 NaN, 2 infinite, 3 zero, 4 normal, 5 denormal. */
GXB_INLINE int __fpclassifyf(float x) {
    return __builtin_fpclassify(1, 2, 4, 5, 3, x);
}

GXB_INLINE int __fpclassifyd(double x) {
    return __builtin_fpclassify(1, 2, 4, 5, 3, x);
}

/* Paired-single stores: cut the fraction off and clamp to the type. NaN gives 0. */

GXB_INLINE unsigned char gxb_f32_to_u8(float x) {
    return x >= 255.0f ? 255 : x > 0.0f ? (unsigned char)(int)x : 0;
}

GXB_INLINE unsigned short gxb_f32_to_u16(float x) {
    return x >= 65535.0f ? 65535 : x > 0.0f ? (unsigned short)(int)x : 0;
}

GXB_INLINE short gxb_f32_to_s16(float x) {
    return x >= 32767.0f ? 32767 : x > -32768.0f ? (short)(int)x : x <= -32768.0f ? -32768 : 0;
}

#ifdef __cplusplus
/* Some game files declare these themselves and forget extern "C". Being first settles it. */
int swprintf(wchar_t*, __SIZE_TYPE__, const wchar_t*, ...);
int vswprintf(wchar_t*, __SIZE_TYPE__, const wchar_t*, __builtin_va_list);
}
#endif

#endif

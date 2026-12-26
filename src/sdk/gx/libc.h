/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * memcpy and its family, size_t and stdint.h's types, for both ways this folder is built. Include it before anything
 * else. The Xbox and host builds use the game's flags, so C headers are Petari's, and those differ from real ones:
 * there is no string.h, memset is in mem.h, stddef.h has another size_t than size_t.h (the compiler accepts only the
 * second), and uint32_t is a long. src/gx/ and src/nv2a/ are built with real headers, where it is an int: the same
 * bits, but another name in the linker's eyes, so their functions wouldn't be found. The tests use the computer's
 * own headers. */
#ifndef GXB_GX_LIBC_H
#define GXB_GX_LIBC_H

#if __has_include(<revolution/gx.h>)
#define GXB_GX_PETARI 1
#define __INTERNAL_SIZE_T_H__      /* leaves out stddef.h's */
#define __STDC_STDINT_H__          /* leaves out stdint.h */
typedef __INT8_TYPE__ int8_t;
typedef __INT16_TYPE__ int16_t;
typedef __INT32_TYPE__ int32_t;
typedef __INT64_TYPE__ int64_t;
typedef __UINT8_TYPE__ uint8_t;
typedef __UINT16_TYPE__ uint16_t;
typedef __UINT32_TYPE__ uint32_t;
typedef __UINT64_TYPE__ uint64_t;
typedef __INTPTR_TYPE__ intptr_t;
typedef __UINTPTR_TYPE__ uintptr_t;
#include <size_t.h>
#include <cstring>
#include <mem.h>
#else
#include <string.h>
#endif

#endif

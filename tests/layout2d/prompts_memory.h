/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Included before src/port/prompts.cpp: an address of the GPU is a place in the test's own memory. */
#include "gxb/mem.h"
#ifdef __cplusplus
extern "C"
#endif
void* test_cached(uint32_t physical);
#define gxb_gpu_cached test_cached

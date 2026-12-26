/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef GXB_TESTS_NV2A_VP_RUN_H
#define GXB_TESTS_NV2A_VP_RUN_H
#include <stdint.h>
/* NULL, or what is wrong. Outputs the program doesn't write are NaN. */
const char* vp_run(const uint32_t (*insn)[4], unsigned start, const float (*constants)[4], const float (*in)[4], float (*out)[4]);
#endif

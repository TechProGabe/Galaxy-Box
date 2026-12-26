/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The vertex program interpreter of tests/vp, lent to the picture model: one definition of what an instruction does. */
#define main vp_test_main
#include "../vp/vp_test.cpp"
#undef main

#include "vp_run.h"

const char* vp_run(const uint32_t (*insn)[4], unsigned start, const float (*constants)[4], const float (*in)[4], float (*out)[4]) {
    static Machine m;
    static VpProgram p;
    memcpy(m.c, constants, sizeof m.c);
    memcpy(m.v, in, sizeof m.v);
    p.n = 0;
    do {
        if (start + p.n >= 136) return "a program without an end";
        memcpy(&p.words[p.n * 4], insn[start + p.n], 16);
    } while (!(insn[start + p.n++][3] & 1));
    run(m, p, false);
    memcpy(out, m.o, sizeof m.o);
    return m.bad;
}

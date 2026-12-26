/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The kinds of screen copy that the graphics test tries on page 12 (nv2a.h, BendCopy). A console that refuses one stands still until it
 * is switched off. So what is tried is written to the disk before the first draw, and a start that finds it there takes the next one:
 * the owner's one visit answers for all of them. Built-in types only; gfx_test_loop.cpp keeps the file. */
#ifndef GXB_NV2A_GFX_TEST_WAYS_H
#define GXB_NV2A_GFX_TEST_WAYS_H

namespace gxb {
namespace nv2a {

struct TestWays {
    enum { COUNT = 3, HEAD = 7 };         /* the file: HEAD letters that name this test, then a letter for each way */
    enum State : char { NEW = '-', TRYING = 'T', PASSED = 'P', STOPPED = 'S' };
    static const char* head() { return "bends 1"; }

    char is[COUNT] = {NEW, NEW, NEW};     /* 565 with Z16, 8888 with Z24S8, without a swizzled surface */
    unsigned now = 0;

    /* What the last start left. True: it ended while it tried one, so the test begins with the next. Anything else is as new */
    bool begin(const char* file, unsigned bytes) {
        *this = TestWays();
        if (bytes != HEAD + COUNT) return false;
        for (unsigned i = 0; i < HEAD; i++) if (file[i] != head()[i]) return false;
        bool ended = false;
        for (unsigned i = 0; i < COUNT; i++) {
            const char c = file[HEAD + i];
            is[i] = c == PASSED || c == STOPPED ? c : c == TRYING ? static_cast<char>(STOPPED) : static_cast<char>(NEW);
            ended |= c == TRYING;
        }
        now = COUNT - 1;                  /* the first that hasn't stopped the chip; the last can't */
        for (unsigned i = COUNT; i-- > 0;) if (is[i] != STOPPED) now = i;
        return ended;
    }
    void file(char (&to)[HEAD + COUNT]) const {
        for (unsigned i = 0; i < HEAD; i++) to[i] = head()[i];
        for (unsigned i = 0; i < COUNT; i++) to[HEAD + i] = is[i];
    }
    /* The owner wants to see another one. Those that stopped the chip aren't shown again */
    void next() {
        for (unsigned i = 1; i <= COUNT; i++) {
            const unsigned to = (now + i) % COUNT;
            if (is[to] == STOPPED) continue;
            now = to;
            return;
        }
    }
};

} /* namespace nv2a */
} /* namespace gxb */
#endif

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The owner's graphics test: pages of small cases drawn through the GX layer and this driver. In every cell the left
 * half is drawn by the feature under test and the right half is the answer worked out by the CPU and drawn with plain
 * colored rectangles, so a photo is enough to judge: the two halves must look the same. docs/renderer.md, "The test
 * program". tests/nv2a renders the same pages on a model and compares the halves.
 *
 * The pages are plain GX calls. gfx_test_loop.cpp runs them on the console. */
#ifndef GXB_NV2A_GFX_TEST_H
#define GXB_NV2A_GFX_TEST_H

#include <stdint.h>

namespace gxb {
namespace nv2a {

struct TestMemory {          /* contiguous, only written */
    uint8_t* at;
    uint32_t gpu, bytes;
};
enum { kTestMemory = 128 * 1024, kTestCopies = 1740 * 1024 };     /* copies: the game's own pool */

/* Calls GXInit with fifo, at least gx::kFifoUsed + 16 bytes of ordinary memory. False: too little memory */
bool test_load(const TestMemory& m, void* fifo, uint32_t fifo_bytes);
unsigned test_pages();
const char* test_name(unsigned page);
/* One whole frame, GXCopyDisp included. status: a line for the bottom of the screen */
void test_draw(unsigned page, float seconds, const char* status);

struct TestCell {            /* of the page drawn last: the left half; the right one follows at x + w */
    const char* label;
    int x, y, w, h;
    int tolerance;           /* in 1/255: what rounding may do */
};
const TestCell* test_cells(unsigned* count);

/* gfx_test_loop.cpp, only on the console. next: called once a frame; returns 0, or the pages to move by. Returns only if
 * it can't start */
void test_run(int (*next)());
extern char test_where[40];  /* "PAGE 6 TEXTURE FORMATS" */

/* Page 12's screen copy, which has more than one way: gfx_test_ways.h */
unsigned test_bent_page();
extern const char* const kTestWays[3];    /* by BendCopy's order of trying */
extern const char* test_way;              /* what page 12 says in large letters, NULL for nothing */
extern const char* test_way_states;       /* and below it */

} /* namespace nv2a */
} /* namespace gxb */
#endif

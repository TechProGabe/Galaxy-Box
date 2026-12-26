/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What the game reads back from the picture (G14), called by the patches in its own classes: src/fx/query.cpp. On GX it looked
 * at the depth and the alpha of single pixels while the chip stood still. Here points are drawn that leave no trace, and the
 * chip counts which of them pass the depth test. docs/renderer.md, "What the game reads back".
 *
 * Asking never waits. An answer belongs to the picture in which it was asked, and can be had from the first game step after the
 * program has waited for that picture anyway: two pictures later, and always the same step, however fast the GPU was. Nobody is
 * called back: whoever asked looks for the answer, so one who is gone gets none.
 *
 * Ask from the thread that draws, with the projection of the picture set. Asking changes GX's state as TDDraw::setup() does, and
 * leaves drawing to color on, to alpha off. */
#ifndef GXB_QUERY_H
#define GXB_QUERY_H

#ifdef __cplusplus
extern "C" {
#endif

/* --- which of some points can be seen --- */
enum { GXB_QUERY_POINTS = 32 };
/* n points, in the camera's space (it looks along -z). Returns the question's number, 0: nothing was asked. A point off the
 * screen isn't seen. */
unsigned gxb_points_ask(const float (*points)[3], unsigned n);
/* 1: bit i of *seen is point i. 0: not yet. -1: there will be no answer, also for number 0. n: as asked */
int gxb_points_answer(unsigned question, unsigned n, unsigned* seen);

/* --- how deep the picture is at a pixel --- */
typedef struct {
    struct {
        unsigned question;
        float closest, farthest;     /* the planes of the projection */
        float fine;                  /* where the closer look began, 0: there was none */
        float scale, offset;         /* from one over the distance to GX's depth */
    } asked[2];
    float distance;                  /* the last answer. 0: none */
    unsigned depth;
    unsigned char next, age;         /* steps since it came */
} GxbDepth;                          /* zeros to begin with */

/* x, y: a pixel of GX's frame buffer. projection, viewport: as GXGetProjectionv and GXGetViewportv give them; only a perspective
 * one is asked about. */
void gxb_depth_ask(GxbDepth* d, float x, float y, const float* projection, const float* viewport);
/* Once in every game step: the last known depth as GXPeekZ gives it, to 0.2% of the distance, or 4% in the first picture after a
 * jump. 0: nobody has asked for a while, or the first answer isn't there yet; *depth stays. */
int gxb_depth_answer(GxbDepth* d, unsigned* depth);

#ifdef __cplusplus
}
#endif
#endif

/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The game's main loop on the Xbox (S08): one picture, then as many game steps as sixtieths of a second have passed. Called
 * by the patches in GameSystem.cpp and MainLoopFramework.cpp, on the game's main thread. src/port/frame.cpp; what runs per
 * step and what per picture: docs/performance.md, "Pacing". Works from C and C++, with built-in types only. */
#ifndef GXB_FRAME_H
#define GXB_FRAME_H

#ifdef __cplusplus
extern "C" {
#endif

/* Right before the game starts. Until its first picture the start counts as a load. */
void gxb_frame_start(void);

/* After a picture is drawn: how many game steps follow. Waits first until the GPU has finished the picture before this one,
 * so the steps may change or free what that one used, as on the Wii. */
int gxb_frame_steps(void);

/* The same number again, for the few things that count time while they draw. */
int gxb_frame_last_steps(void);

/* While on, the game draws its pictures as always and no step runs: the same picture again and again, with the options screen
 * over it (U04). gxb_frame_steps() says 0, and nobody is called between two pictures. */
void gxb_frame_hold(int on);
int gxb_frame_held(void);

/* While held: how many steps would have followed the last picture, for the one thing that goes on, which is the sound. */
int gxb_frame_due_steps(void);

/* How many pictures there were, for logs that count by the picture. */
unsigned gxb_frame_pictures(void);

/* At the start of each of these steps, with how many are left, this one too. src/port/frame_skip.cpp has it and the next two (O07). */
void gxb_frame_step(int left);

/* After each of these steps: how many are left. That is one less, but while the game runs fast. */
int gxb_frame_left(int left);

/* From the next step on the game runs as fast as it can: many steps for each picture (gxb/skip.h). Turned off by a step, only one more follows
 * before the picture, a drawn one. */
void gxb_frame_fast(int on);

/* Called after each step, on the game's main thread. One function; null is none. */
void gxb_frame_after_step(void (*fn)(void));

/* In a step that another one follows before the next picture: nobody sees what it looks like. 0 on all threads but the game's main one. */
int gxb_frame_undrawn(void);

/* From within a step: what it asks for needs the picture as this step leaves it, so the picture comes next, however many steps were to follow.
 * For copies of the screen that a change of scene comes right after. */
void gxb_frame_picture_next(void);

/* Something is about to draw into the finished picture to copy it from there. On the Wii that picture is on its way to the screen before the
 * steps begin, here only after them. So within a step this keeps it from being shown: the one before it stays. While the game draws: nothing. */
void gxb_frame_drawn_over(void);

/* 1: every step does all of its work, as on the Wii. For comparing: a script's line `whole` (gxb/pad_script.h). */
void gxb_frame_whole_steps(int on);

/* Shows the picture. Not before the last one has had its time on the screen, so that pictures stay evenly spaced. */
void gxb_frame_show(void* xfb);

/* Until the next picture may start. Other threads of the game run meanwhile. */
void gxb_frame_wait(void);

/* Between two looks at what the GPU has done: half a millisecond or a little more for the game's other threads. */
void gxb_frame_rest(void);

/* SEAM O11: 1 draws 60 pictures a second when there is time, 2 (the default) 30. */
void gxb_frame_set_least_steps(int steps);

/* SEAM U03: called between two pictures, on the game's main thread, when no step is running. One function; null is none. */
void gxb_frame_between(void (*fn)(void));

/* When a picture is drawn, as far as the CPU goes, and not shown yet: for what is written over it. One function for each place, called
 * in this order; null is none. */
enum { GXB_SHOW_FPS, GXB_SHOW_SKIP_HINT, GXB_SHOW_STAGE_LIST, GXB_SHOW_PLACES };
void gxb_frame_before_show(int place, void (*fn)(void));

#ifdef __cplusplus
}
#endif
#endif

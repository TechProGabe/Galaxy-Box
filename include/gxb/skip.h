/* SPDX-License-Identifier: GPL-3.0-only
 *
 * A button that skips what a player may not want to watch (U10): Start, held for a second. src/port/skip.cpp. Which scenes can be
 * skipped, and how, is in docs/controls-and-ui.md.
 *
 * The scene asks in each step. While it does, Start is ours and the game doesn't see it, also afterwards until it is let go: held until
 * the scene is gone, it would open the pause menu. A press of any button shows how it works. Everything runs in the game's step, on
 * its thread. */
#ifndef GXB_SKIP_H
#define GXB_SKIP_H

#ifdef __cplusplus
extern "C" {
#endif

/* Asked by a scene in each step in which it could end now. 1, once: it must. */
int gxb_skip(void);

/* The same for a talk, where A turns the pages: A alone doesn't bring the hint. */
int gxb_skip_talk(void);

/* A scene of the game that is on its way to its end by itself (src/port/scenes_game.cpp). Until this is off again the game sees nothing of the
 * first player's buttons, and the hint stays, full. In a talk we turn the pages. Fast, all else happens too: many steps for each picture, which
 * is black, no sounds but the music, which can't be heard, and no rumble. */
enum { GXB_SKIP_NOT, GXB_SKIP_TALK, GXB_SKIP_FAST };
void gxb_skip_run(int how);
int gxb_skip_fast(void);

/* gxb::remote_hooks.given: buttons that the first player's pad has in this step although nobody holds them. The page of a talk ends with A held
 * for 12 steps, let go, and pressed anew; everything else that waits wants one press. */
void gxb_skip_press_a(int on);
unsigned gxb_skip_given(void);

/* gxb::remote_hooks.taken. What the player's pad holds, before the game reads it in this step; what comes back isn't for the game. */
unsigned gxb_skip_pad(unsigned held);

/* The hint on the screen: how much of the second is over, 0 to 100, or -1 for no hint. */
int gxb_skip_hint(void);

/* Draws the hint over the game's pictures from now on, and looks for scenes of the game after each step. */
void gxb_skip_install(void);
void gxb_scenes_step(void); /* src/port/scenes_game.cpp */
/* For a script in developer builds: such a scene is seen and heard and runs at its usual speed, with the same presses of A. So it can be compared
 * step by step. */
extern bool gxb_scenes_slow;

#ifdef __cplusplus
}
#endif
#endif

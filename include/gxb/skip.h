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

/* gxb::remote_hooks.taken. What the player's pad holds, before the game reads it in this step; what comes back isn't for the game. */
unsigned gxb_skip_pad(unsigned held);

/* The hint on the screen: how much of the second is over, 0 to 100, or -1 for no hint. */
int gxb_skip_hint(void);

/* Draws the hint over the game's pictures from now on. */
void gxb_skip_install(void);

#ifdef __cplusplus
}
#endif
#endif

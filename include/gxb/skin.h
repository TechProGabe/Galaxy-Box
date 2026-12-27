/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The options in the game's own look, and their row in the pause menu (U04). src/port/options/skin.cpp.
 *
 * Nothing of the game is in the program for it: the game's code draws its own question window, buttons and letters, from the files it has
 * loaded anyway, in other places and with our words. No heap is touched. */
#ifndef GXB_SKIN_H
#define GXB_SKIN_H

#ifdef __cplusplus
namespace gxb {
class Options;
}
class PauseMenu;
class SysInfoWindow;

extern "C" {
#endif

/* 0: the game can't draw the screen now, so the simple look has to. Otherwise the screen comes up, and gxb_frame_hold() is on. */
int gxb_skin_open(void);

/* Lets the screen go away as the game's windows do, and ends the hold. */
void gxb_skin_close(void);

/* One more picture of the game, without a step, and the screen over it. The game's sound goes on. */
void gxb_skin_picture(void);

/* From the game: at the end of all that it draws. Nothing while the screen is closed. */
void gxb_skin_draw(void);

/* "Hold Start to skip" (gxb/skip.h) is drawn by gxb_skin_draw() too, as a button of the game that fills. 1, once: the last picture has it. */
int gxb_skin_hinted(void);

/* From the game: is this layout, by its file's name, left out of the picture now? While the options are open, its windows and balloons are: one that
 * was fading would stand still half way, beside ours and through it. */
int gxb_skin_hides(const char* layout);

#ifdef __cplusplus
/* The cursor or a value is another one: what to draw from now on. */
void gxb_skin_show(const gxb::Options* options);

/* The row in the pause menu. From the game, at the same places as its own buttons. */
void gxb_pause_row_init(PauseMenu* menu);
void gxb_pause_row_appear(void);
void gxb_pause_row_disappear(void);
void gxb_pause_row_update(void);
int gxb_pause_row_selecting(void); /* 1: it was pressed, and the game's own buttons aren't asked */
void gxb_pause_row_draw(void);

/* The same below "Press A and B". The game has no pointer there: down lights it up, A opens the options, up or B leaves it. `window` is the file
 * select's own for questions, idle until the title is over. */
void gxb_title_row_init(SysInfoWindow* window);
void gxb_title_row_appear(void);
int gxb_title_row_step(void);        /* once a step. 1: it is lit up, and A and B don't start the game */
void gxb_title_row_leave(int gone);  /* instead of it, once the game starts. 1: the last time */
void gxb_title_row_draw(void);
}
#endif
#endif

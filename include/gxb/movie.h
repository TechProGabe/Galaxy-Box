/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What the game's movie player asks ours that THPSimplePlayerWrapper has no name for (G15). src/sdk/thp/game.cpp; on the game's main
 * thread. */
#ifndef GXB_MOVIE_H
#define GXB_MOVIE_H

#ifdef __cplusplus
extern "C" {
#endif

/* The movie that was opened can't be played, or it is over: at its end, where its file is cut, or because the drive says nothing any
 * more. The game's player must stop then. */
int gxb_movie_gone(void);

/* The drive hasn't answered to the last read of the movie that was stopped: its memory can't be freed yet. */
int gxb_movie_reads(void);

#ifdef __cplusplus
}
#endif
#endif

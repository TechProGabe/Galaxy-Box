/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The game's own prompts show Xbox controls (U07): our pictures go over those of a Remote, a Nunchuk and their buttons in memory, once
 * after each load. src/port/prompts.cpp, docs/controls-and-ui.md. The pack stays as it is. */
#ifndef GXB_PROMPTS_H
#define GXB_PROMPTS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The characters of the game's picture font that we draw over. Those that no text uses on the disc carry what one picture of a Remote
 * can't say: whether it is shaken, pointed or tilted. */
enum {
    GXB_PROMPT_CHAR_A = 48,
    GXB_PROMPT_CHAR_B = 49,       /* the right trigger */
    GXB_PROMPT_CHAR_C = 50,       /* not used by a text. Ours: the B button */
    GXB_PROMPT_CHAR_REMOTE = 51,  /* X, which shakes it. For the rest there are gxb_prompts_text()'s rules */
    GXB_PROMPT_CHAR_NUNCHUK = 52, /* the pad */
    GXB_PROMPT_CHAR_ONE = 53,     /* not used by a text. Ours: the right stick */
    GXB_PROMPT_CHAR_STICK = 63,   /* the left stick */
    GXB_PROMPT_CHAR_MINUS = 71,   /* both pause: Start */
    GXB_PROMPT_CHAR_PLUS = 72,
    GXB_PROMPT_CHAR_Z = 73        /* the left trigger */
};
/* The number i, or 0 after the last */
unsigned gxb_prompts_char(unsigned i);

/* Draws over one character. `sheet` is its texture record, x and y the place of its cell in it. 0: it stays as it was. */
int gxb_prompts_glyph(void* sheet, unsigned x, unsigned y, unsigned width, unsigned height, unsigned character);

/* The number that a file name goes by here: the names of the disc's files stay out of the repository. */
uint32_t gxb_prompts_name(const char* file);
/* If the layout's picture with that name shows a control, draws ours over it. 0: it doesn't, or it isn't as expected. */
int gxb_prompts_picture(uint32_t name, void* record);

/* The names of the messages whose pictures get other numbers, 0 after the last. */
const char* gxb_prompts_message(unsigned i);
/* Gives them to the text of that message. The number of changed ones; a second call finds none. */
unsigned gxb_prompts_text(unsigned i, uint16_t* text);

#ifdef __cplusplus
}
#endif
#endif

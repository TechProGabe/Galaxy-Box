/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Our own lines in place of the game's where those speak of a Remote or of what one does with it (U08). They go into the messages in
 * memory, once after each load. src/port/words.cpp, docs/controls-and-ui.md. The pack stays as it is. */
#ifndef GXB_WORDS_H
#define GXB_WORDS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The messages of one file */
typedef struct GxbMessages {
    uint8_t* texts;   /* where they begin, UTF-16 */
    uint8_t* entries; /* one of `size` bytes for each. Its first 4 are where its text is, in bytes from `texts` */
    unsigned count, size;
    int (*find)(const void* of, const char* name); /* its number, or below 0 */
    const void* of;
} GxbMessages;

enum { GXB_WORDS_ENGLISH, GXB_WORDS_FRENCH, GXB_WORDS_SPANISH };

/* How many now say something else. Nothing is allocated. What isn't as expected, or has no room, stays the game's, with a line in the log. */
unsigned gxb_words(const GxbMessages* messages, int language);

/* The names of the messages that nothing should ask for, 0 after the last. Their room is lent out, and they have no text any more. */
const char* gxb_words_lent(unsigned i);

#ifdef __cplusplus
}
#endif
#endif

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Between the two halves of this test. game_side.cpp is compiled like the game, with Petari's headers; the others are ordinary
 * C++ with the chip model. Only plain types cross. */
#ifndef GXB_TESTS_LAYOUT2D_BRIDGE_H
#define GXB_TESTS_LAYOUT2D_BRIDGE_H
#ifdef __cplusplus
extern "C" {
#endif

/* The files an archive would hold. The game asks for them by kind, 'timg' or 'font', and name. */
struct BridgeFile { unsigned kind; const char* name; void* data; };
void b_archive(const struct BridgeFile* files, int count);

/* As LayoutManager does it. A broken file ends in stop(), which must not return. */
extern void (*b_stop)(const char* message);
void* b_layout(const void* brlyt);
void b_free(void* layout);
void* b_animation(void* layout, const void* brlan);
void b_frame(void* animation, float frame);
void b_calculate(void* layout, int wide);
void b_draw(void* layout, int height);
int b_text(void* layout, const char* pane, const unsigned short* text, int length);
/* Gives the pane the game's own tag reader and a buffer it may write numbers into. */
void b_tags(void* layout, const char* pane, int index, int number);
void b_picture_font(void* brfnt);         /* null: takes it away, before its memory goes */
int b_find(void* layout, const char* pane);
void b_alternate(const char* font, int code);
unsigned b_blocks(void);                  /* allocated through the layouts' allocator and not given back */
unsigned b_bytes(void);                   /* the same in bytes */

/* J2D: colors are 0xRRGGBBAA, for the corners left top, right top, right bottom, left bottom. */
void b_fill(float x, float y, float w, float h, const unsigned colors[4], float width, float height);
void b_picture(const void* timg, float x, float y, float w, float h, unsigned char alpha, float width, float height);

/* Sizes that the files made in files.h must agree with; 0 at the end. */
struct BridgeSize { const char* name; unsigned size; };
extern const struct BridgeSize b_sizes[];

#ifdef __cplusplus
}
#endif
#endif

/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The screen (S08), for code that doesn't see Direct3D: src/sdk/vi/ and src/port/frame.cpp. src/hw/video.cpp has it for the
 * console, src/sdk/vi/host_display.cpp for the host build. Works from C and C++, with built-in types only. */
#ifndef GXB_VIDEO_H
#define GXB_VIDEO_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GxbVideo {
    int width, height;
    int refresh_hz;             /* 50 or 60. 0 before the screen is open */
    int progressive;            /* 480p */
    int wide;                   /* the picture is stretched to 16:9 by the TV */
} GxbVideo;
const GxbVideo* gxb_video(void);

/* Vertical blanks since the screen was opened. Any thread. */
unsigned gxb_video_blanks(void);

/* fn(arg) in the vertical blank interrupt, where nothing may wait and no floating point is allowed. There is one. */
void gxb_video_on_blank(void (*fn)(int), int arg);

/* For the game's main thread, once it draws: */

void gxb_video_place(int width, int height);  /* the size of the game's picture. Where it goes: gxb_video_adjust() */
void gxb_video_black(void);                   /* black until the next picture. Nothing before the first one */
void gxb_video_next(void);                    /* right before a picture goes to the driver */
unsigned gxb_video_gpu_wait_us(void);         /* how long the CPU waited for the GPU in the last picture */

/* Where the game's picture is on the screen, in pixels of 640x480. What is beside it is black. */
typedef struct GxbVideoArea { int x, y, width, height; } GxbVideoArea;
GxbVideoArea gxb_video_area(void);
/* The settings: percent of the picture's size, 0 for the port's own choice, and pixels to the right and down. From the next picture on;
 * call it only between two pictures. The game knows nothing of it: the GX layer draws, clears and copies in that area. */
void gxb_video_adjust(int width, int height, int across, int down);
void gxb_video_borders(void);                 /* somebody drew over all of the screen: black beside the picture again, with the next one */

/* Pictures that stayed on the screen for 1, 2, 3 and 4 or more vertical blanks since the last call. */
void gxb_video_shown(unsigned blanks[4]);

#ifdef __cplusplus
}
#endif
#endif

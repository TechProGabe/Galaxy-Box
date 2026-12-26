/* Written by tools/make_art.py. Do not edit.
 *
 * Where each button prompt is in assets/prompts.png, in pixels: P(name, x0, y0, x1, y1).
 * Corners are given as they appear on screen, so x0 > x1 or y0 > y1 means the picture is mirrored: use them as texture
 * coordinates as they are, and take the absolute difference for the size. Draw at 1:1 on a 640x480 screen, with alpha
 * blending. The last column and row of each picture are clear, so filtering can't pick up its neighbour.
 *
 * This is a list, not a table, so including it costs no memory. Make one table, in one file.
 */
#ifndef GXB_ASSETS_PROMPTS_H
#define GXB_ASSETS_PROMPTS_H

#define GXB_PROMPTS_WIDTH 256
#define GXB_PROMPTS_HEIGHT 64

#define GXB_PROMPT_LIST(P) \
    P(A, 0, 0, 28, 32) \
    P(B, 28, 0, 56, 32) \
    P(X, 56, 0, 84, 32) \
    P(Y, 84, 0, 112, 32) \
    P(BLACK, 112, 0, 140, 32) \
    P(WHITE, 140, 0, 168, 32) \
    P(LTRIGGER, 168, 0, 196, 32) \
    P(RTRIGGER, 196, 0, 224, 32) \
    P(DPAD, 224, 0, 252, 32) \
    P(DPAD_UP, 0, 32, 28, 64) \
    P(DPAD_LEFT, 28, 32, 56, 64) \
    P(LSTICK, 56, 32, 84, 64) \
    P(RSTICK, 84, 32, 112, 64) \
    P(LSTICK_CLICK, 112, 32, 140, 64) \
    P(RSTICK_CLICK, 140, 32, 168, 64) \
    P(START, 168, 32, 212, 64) \
    P(BACK, 212, 32, 256, 64) \
    P(DPAD_DOWN, 0, 64, 28, 32) \
    P(DPAD_RIGHT, 56, 32, 28, 64)

enum GxbPrompt {
#define GXB_PROMPT_ENUM(name, x0, y0, x1, y1) GXB_PROMPT_##name,
    GXB_PROMPT_LIST(GXB_PROMPT_ENUM)
#undef GXB_PROMPT_ENUM
    GXB_PROMPT_COUNT
};

#endif

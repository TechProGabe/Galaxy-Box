/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What a developer build tells tests/console/play.cpp about a draw, for its option judge= (tests/console/judge.h): the TEV as the game set it,
 * and the pass that draws it. The number goes through the push buffer too, in front of the pass's words, so that whoever runs the words knows
 * which draw they are of: as GXB_GX_TOLD_METHOD, the eye of the chip's own lighting, which this program never uses. (A NO_OPERATION with a
 * number is Direct3D's: it makes an interrupt.) Nothing on a console switches it on. */
#ifndef GXB_GX_TOLD_H
#define GXB_GX_TOLD_H
#include <stdint.h>

enum { GXB_GX_TOLD_METHOD = 0x0A50 };       /* SET_EYE_POSITION */

struct GxbGxTold {
    uint32_t number;                 /* from 1 */
    uint32_t hash;                   /* of the state, as in the notes */
    int16_t reg[4][4];               /* PREV, REG0..2 */
    uint8_t konst[4][4];
    uint32_t channels[9];            /* XF 0x1009..0x1011: how many color channels, their colors and controls */
    uint32_t color_icw[8], alpha_icw[8];
    uint8_t ncombiners, pass, passes, why, max_error, fog;
    uint8_t unit[4], mode[4], bend[4];   /* as in gxb::tev::Pass */
    uint8_t pad[2];
    char name[64];                   /* of who draws, if somebody said */
    uint8_t state[272];              /* gxb::tev::State */
};

#ifdef __cplusplus
extern "C" {
#endif
extern volatile uint32_t gxb_gx_tells;                 /* a debugger's or a test's: not 0, and each draw is told */
extern struct GxbGxTold gxb_gx_draw;
void gxb_gx_told(void);                                /* gxb_gx_draw is ready. Does nothing: for who watches the program from outside */
#ifdef __cplusplus
}
#endif
#endif

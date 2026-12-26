// SPDX-License-Identifier: GPL-3.0-or-later
//
// MarineSnow::draw without a matrix, a register and up to 16 draws for each of 512 blocks. See gxb/water.h.
#include "sdk/gx/hw.h"  // first: its integer types

#include <math.h>

#include "gxb/water.h"
#include "sdk/gx/gx_calls.h"

extern "C" void gxb_marine_snow(const GxbMarineSnow* snow) {
    const GxbMarineSnow& s = *snow;
    struct Block {
        float at[3];
        uint8_t alpha, step;
    } blocks[512];
    const float half = s.cell / 2, ball = half * 1.7320508f + 20;   // around a block and its specks' corners
    const float wide = ball * sqrtf(1 + s.half_wide * s.half_wide), high = ball * sqrtf(1 + s.half_high * s.half_high);
    unsigned n = 0, specks = 0;

    for (int i = -4; i < 4; i++) {
        for (int j = -4; j < 4; j++) {
            for (int k = -4; k < 4; k++) {
                Block& b = blocks[n];
                const int step[3] = {i, j, k};
                float above = 0;
                for (int a = 0; a < 3; a++) {
                    b.at[a] = static_cast<float>(s.origin[a]) + static_cast<float>(step[a]) * s.cell;
                    above += (b.at[a] + s.up[a] * s.cell - s.mario[a]) * s.up[a];
                }
                if (above > s.surface) continue;
                const int far = (i < 0 ? -i : i) + (j < 0 ? -j : j) + (k < 0 ? -k : k);
                const float near = 1.0f - static_cast<float>(far) / 12.0f;
                b.alpha = static_cast<uint8_t>(242.0f * near * near * near * s.fade);
                if (!b.alpha) continue;
                float c[3];
                for (int a = 0; a < 3; a++) c[a] = s.view[a][0] * (b.at[0] + half) + s.view[a][1] * (b.at[1] + half) + s.view[a][2] * (b.at[2] + half) + s.view[a][3];
                if (c[2] > ball || fabsf(c[0]) > wide - c[2] * s.half_wide || fabsf(c[1]) > high - c[2] * s.half_high) continue;
                b.step = far > 8 ? 8 : far > 5 ? 4 : far > 3 ? 2 : 1;
                specks += static_cast<unsigned>((s.count + b.step - 1) / b.step);
                n++;
            }
        }
    }

    GxbWaterPoint* to = gxb_water_points(specks * 4);
    if (!to) return;
    float corner[4][3];
    for (int a = 0; a < 3; a++) corner[0][a] = -s.right_down[a], corner[1][a] = s.right_up[a], corner[2][a] = s.right_down[a], corner[3][a] = -s.right_up[a];
    for (unsigned i = 0; i < n; i++) {
        const Block& b = blocks[i];
        for (int p = 0; p < s.count; p += b.step) {
            const float x = b.at[0] + s.specks[p][0], y = b.at[1] + s.specks[p][1], z = b.at[2] + s.specks[p][2];
            for (int c = 0; c < 4; c++, to++) {
                to->x = x + corner[c][0], to->y = y + corner[c][1], to->z = z + corner[c][2];
                to->more = gxb_water_white(b.alpha);
                to->s = c == 1 || c == 2 ? 1.0f : 0.0f, to->t = c >= 2 ? 1.0f : 0.0f;
            }
        }
    }
    GXSetNumChans(1);
    GXSetChanCtrl(GX_COLOR0A0, GX_FALSE, GX_SRC_VTX, GX_SRC_VTX, 0, GX_DF_NONE, GX_AF_NONE);
    gxb_water_quads(GXB_WATER_COLOR, specks * 4);
}

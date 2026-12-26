/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GX values -> the constant rows the programs read. Fog is from Prime-X's
 * xbox/src/hw/nv2a_fog.c, the projection from its nv2a.c (429ece07,
 * GPL-3.0-or-later, same owner). */
#include "vp.h"

namespace gxb {

static inline void row(float* d, float x, float y, float z, float w) { d[0] = x, d[1] = y, d[2] = z, d[3] = w; }
static float pow2i(int e) {   /* exact, for |e| < 127 */
    const uint32_t u = (uint32_t)(e + 127) << 23;
    float f;
    __builtin_memcpy(&f, &u, 4);
    return f;
}
static float mag(float f) { return f < 0 ? -f : f; }

void vp_put_proj(VpRow* c, const float p[4][4], float x, float y, float w, float h, float zn, float zf, float zmax) {
    const float sx = w * 0.5f, ox = x + sx, sy = -h * 0.5f, oy = y + h * 0.5f;   /* GX's y points up */
    for (int i = 0; i < 4; i++) {
        c[VPC_PROJ][i] = sx * p[0][i] + ox * p[3][i];
        c[VPC_PROJ + 1][i] = sy * p[1][i] + oy * p[3][i];
        c[VPC_PROJ + 2][i] = zmax * ((zf - zn) * p[2][i] + zf * p[3][i]);   /* z/w: -1 near, 0 far */
        c[VPC_PROJ + 3][i] = p[3][i];
    }
}

void vp_put_k(VpRow* c, int pos_frac, float point_size) { row(c[VPC_K], 0, 1, point_size, pow2i(-pos_frac)); }

void vp_put_size(VpRow* c, float s, float t) { row(c[VPC_SIZE], s, t, 0, 0); }
void vp_put_shell(VpRow* c, float length) { row(c[VPC_SHELL], length / 32767, (1 - length) / 32767, 0, 0); }

void vp_put_color(VpRow* c, int r, const uint8_t rgba[4]) {
    for (int i = 0; i < 4; i++) c[r][i] = rgba[i] * (1.0f / 255.0f);
}

unsigned vp_put_light(VpRow* c, int n, const VpLight& l) {
    const int r = VPC_LIGHT + n * 3, at = VPC_ATTN + (n >> 2) * 6, lane = n & 3;
    row(c[r], l.pos[0], l.pos[1], l.pos[2], 1);
    row(c[r + 1], l.dir[0], l.dir[1], l.dir[2], 0);
    vp_put_color(c, r + 2, l.color);
    /* GX takes n / 0 as 1 for n > 0, else 0. A divisor of 0 everywhere is a light
     * whose distance curve was never set; 1 gives the same for a = (1, 0, 0) and
     * keeps infinities away. Other curves reaching 0 at a vertex saturate. */
    const bool none = l.k[0] == 0 && l.k[1] == 0 && l.k[2] == 0;
    for (int i = 0; i < 3; i++) {
        c[at + i][lane] = l.a[i];
        c[at + 3 + i][lane] = none && i == 0 ? 1.0f : l.k[i];
    }
    return (l.a[0] == 1 && l.a[1] == 0 && l.a[2] == 0 ? 1u : 0u) |
           (none || (l.k[0] == 1 && l.k[1] == 0 && l.k[2] == 0) ? 2u : 0u);
}

void vp_put_unit(VpRow* c, int u, const VpUnit& t, const float m[3][4], const float post[3][4], float scale) {
    static const float unity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    VpRow *const gen = c + VPC_TEXGEN + u * 3, *const after = c + VPC_POST + u * 3;
    const bool st = t.flags & VPU_ST, normalize = t.flags & VPU_NORMALIZE;
    if (t.kind == VPT_COLOR) return;
    if (t.kind == VPT_COPY) {
        row(gen[0], scale, scale, 0, 1);
        return;
    }
    if (!post) post = unity;
    if (t.flags & VPU_POST) __builtin_memcpy(after, post, sizeof(float) * 12);
    if (t.kind == VPT_PALETTE) {
        /* 2x4 makes the third component 1: its column joins the constant one */
        if (st && !normalize)
            for (int i = 0; i < 3; i++) after[i][3] += after[i][2], after[i][2] = 0;
        return;
    }
    /* texture sources are (s, t, 1), and so is a missing one, at 0, 0 */
    const bool z_one = t.slot >= 8;
    for (int i = 0; i < 3; i++) {
        float r[4];
        for (int j = 0; j < 4; j++)
            r[j] = normalize ? m[i][j]
                             : post[i][0] * m[0][j] + post[i][1] * m[1][j] + post[i][2] * m[2][j] + (j == 3 ? post[i][3] : 0);
        row(gen[i], r[0] * scale, r[1] * scale, z_one ? 0 : r[2] * scale, z_one ? r[2] + r[3] : r[3]);
    }
}

/* ---- fog ----
 *
 * GXSetFog turns (type, start, end, near, far) into registers: A and C as
 * floats cut to 11 mantissa bits, and for perspective B as a 24-bit magnitude
 * and a shift. Per pixel the hardware takes the 24-bit depth Zs and computes
 *     perspective:  ze = A * 2^24 / (B_mag - (Zs >> B_shift))
 *     orthographic: ze = A * Zs / 2^24
 *     x = clamp(ze - C, 0, 1);  F = x, 1 - 2^(-8x), 1 - 2^(-8x^2),
 *                                   2^(-8(1-x)), 2^(-8(1-x)^2)
 * Zs is a ratio of two linear functions of the view position P, so x (1 - x
 * for the last two) is one as well: (num . P) / (den . P), exact per vertex.
 * With the projection's own near and far, den is constant and x is linear in
 * P: one instruction, and exact over the whole triangle. The exponential curves
 * are exact at vertices only; GX has them per pixel. */

static float cut11(float f) {
    uint32_t u;
    __builtin_memcpy(&u, &f, 4);
    u &= 0xFFFFF000u;
    __builtin_memcpy(&f, &u, 4);
    return f;
}

unsigned vp_put_fog(VpRow* c, unsigned type, float startz, float endz, float nearz, float farz, float zmax,
                    float zfar) {
    const float *zrow = c[VPC_PROJ + 2], *wrow = c[VPC_PROJ + 3];
    float *num = c[VPC_FOG], *den = c[VPC_FOG + 1], *curve = c[VPC_FOG + 2];
    const unsigned kind = type & 7;
    if (!kind) return 0;
    const bool rev = kind >= 6, exp = kind >= 4, square = kind == 5 || kind == 7;
    const double s = rev ? -1.0 : 1.0;
    double a[4], n[4] = {}, d[4] = {}, k;
    for (int i = 0; i < 4; i++) a[i] = zrow[i] * (16777215.0 / 16777216.0) / zmax;   /* Zs / 2^24 = a.P / w.P */
    const bool odd = farz == nearz || endz == startz;   /* GXSetFog: ze = 0 */
    double Ah = 0, D = 0;
    float C = 0;
    if (type & 8) {
        if (!odd) Ah = cut11((farz - nearz) / (endz - startz)), C = cut11((startz - nearz) / (endz - startz));
        k = (rev ? 1.0 : 0.0) - s * C;
        for (int i = 0; i < 4; i++) n[i] = s * Ah * a[i] + k * wrow[i], d[i] = wrow[i];
    } else {
        if (!odd) {
            float A = (farz * nearz) / ((farz - nearz) * (endz - startz)), B = farz / (farz - nearz);
            int shift = 1;
            C = cut11(startz / (endz - startz));
            while (B > 1.0f) B *= 0.5f, shift++;
            while (B > 0.0f && B < 0.5f) B *= 2.0f, shift--;
            const uint32_t mant = B > 0.0f ? (uint32_t)(B * 8388638.0f) & 0xFFFFFFu : 0;
            /* A is stored as A / 2^shift: the same bits kept, so cut first or last is one */
            Ah = cut11(A);
            D = mant * (double)pow2i(shift - 24);
        }
        k = (rev ? 1.0 : 0.0) - s * C;
        for (int i = 0; i < 4; i++) {
            n[i] = odd ? 0 : (s * Ah + k * D) * wrow[i] - k * a[i];
            d[i] = odd ? 0 : D * wrow[i] - a[i];
        }
        if (odd) n[3] = k, d[3] = 1;
    }
    /* the exponential curves work on x stretched to 0..8, or 0..sqrt(8) before
     * the square: 2^-x is then the curve */
    const double stretch = !exp ? 1.0 : square ? 2.8284271247461903 : 8.0;
    row(curve, (float)stretch, rev ? 0.0f : 1.0f, rev ? 1.0f : -1.0f, 0);

    /* flat: what is left of den's dependence on P is rounding (GX's 24-bit B and
     * its odd factor 8388638), and leaving it out moves no color by a quarter
     * step. Past endz the fog is full and an error can't show */
    const double reach = endz > 0 && endz < zfar ? endz : zfar;
    const double drift = (mag((float)d[0]) + mag((float)d[1]) + mag((float)d[2])) * reach;
    const double slope = (exp ? 5.6 : 1.0) * (odd || type & 8 ? 1.0 : reach / mag(endz - startz));   /* 8 ln 2 */
    const bool flat = d[3] != 0 && drift * slope <= mag((float)d[3]) * 1e-3;
    for (int i = 0; i < 4; i++) {
        num[i] = (float)(n[i] * stretch / (flat ? d[3] : 1.0));
        den[i] = (float)d[i];
    }
    return flat;
}

} /* namespace gxb */

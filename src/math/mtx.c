/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 keepvaibin (Nebula Engine)
 *
 * Matrices. PSMTXInverse, PSMTXRotTrig, PSMTXRotAxisRad, PSMTXQuat, the C_ functions and gxb_mtx_inverse_transpose33 are
 * adapted from Nebula's native/math/src/nebula_math.c, commit e10421e3, and changed: the SDK's names, the Wii's order of
 * operations, double-precision sine and cosine as in the SDK, and one shared cofactor step. The rest is new. */
#include "gxb_math.h"

#include <math.h>
#include <string.h>

void PSMTXIdentity(Mtx m) {
    PSMTXScale(m, 1.0f, 1.0f, 1.0f);
}

void PSMTXCopy(const Mtx src, Mtx dst) {
    memcpy(dst, src, sizeof(Mtx));
}

/* Four floats, wherever they are in memory */
typedef float Four __attribute__((vector_size(16)));
typedef float FourAnywhere __attribute__((vector_size(16), aligned(4), may_alias));

static inline Four four(float f) {
    return (Four){f, f, f, f};
}

/* One row of a * b. Written in fours, since the compiler packs the plain sums so badly that half of the function moves things to the stack and
 * back. Only the last of the four has a[3] added: the others get a -0, which leaves every number as it is, a -0 too. */
static inline Four concat_row(const float a[4], Four b0, Four b1, Four b2) {
    const Four sum = (b0 * four(a[0]) + b1 * four(a[1])) + b2 * four(a[2]);
    return sum + (Four){-0.0f, -0.0f, -0.0f, a[3]};
}

static inline Four row_of(const Mtx m, int i) {
    return *(const FourAnywhere*)m[i];
}

void PSMTXConcat(const Mtx a, const Mtx b, Mtx ab) {
    const Four b0 = row_of(b, 0), b1 = row_of(b, 1), b2 = row_of(b, 2);
    const Four r0 = concat_row(a[0], b0, b1, b2), r1 = concat_row(a[1], b0, b1, b2), r2 = concat_row(a[2], b0, b1, b2);
    *(FourAnywhere*)ab[0] = r0;
    *(FourAnywhere*)ab[1] = r1;
    *(FourAnywhere*)ab[2] = r2;
}

void gxb_mtx_concat_array(const Mtx a, const Mtx* b, Mtx* ab, gxb_math_u32 count) {
    for (gxb_math_u32 i = 0; i < count; i++) {
        PSMTXConcat(a, b[i], ab[i]);
    }
}

void gxb_mtx_concat_madd(Mtx sum, const Mtx a, const Mtx b, float weight) {
    const Four b0 = row_of(b, 0), b1 = row_of(b, 1), b2 = row_of(b, 2), w = four(weight);
    for (int i = 0; i < 3; i++) {
        *(FourAnywhere*)sum[i] = row_of((const float(*)[4])sum, i) + concat_row(a[i], b0, b1, b2) * w;
    }
}

void gxb_mtx_concat_proj(const Mtx a, const Mtx44 b, Mtx dst) {
    for (int i = 0; i < 3; i++) {
        const float a0 = a[i][0], a1 = a[i][1], a2 = a[i][2], a3 = a[i][3];
        for (int j = 0; j < 4; j++) {
            dst[i][j] = ((a0 * b[0][j] + a1 * b[1][j]) + a2 * b[2][j]) + a3 * b[3][j];
        }
    }
}

int gxb_mtx_inverse_transpose33(const Mtx src, Mtx33 dst) {
    const float m00 = src[0][0], m01 = src[0][1], m02 = src[0][2];
    const float m10 = src[1][0], m11 = src[1][1], m12 = src[1][2];
    const float m20 = src[2][0], m21 = src[2][1], m22 = src[2][2];
    const float c00 = m11 * m22 - m21 * m12, c01 = m12 * m20 - m22 * m10, c02 = m10 * m21 - m11 * m20;
    const float c10 = m21 * m02 - m01 * m22, c11 = m22 * m00 - m02 * m20, c12 = m01 * m20 - m00 * m21;
    const float c20 = m01 * m12 - m11 * m02, c21 = m02 * m10 - m12 * m00, c22 = m00 * m11 - m01 * m10;
    const float det = (m00 * c00 + m10 * c10) + m20 * c20;
    float r;

    if (det == 0.0f) {
        return 0;
    }
    r = 1.0f / det;
    dst[0][0] = c00 * r, dst[0][1] = c01 * r, dst[0][2] = c02 * r;
    dst[1][0] = c10 * r, dst[1][1] = c11 * r, dst[1][2] = c12 * r;
    dst[2][0] = c20 * r, dst[2][1] = c21 * r, dst[2][2] = c22 * r;
    return 1;
}

gxb_math_u32 PSMTXInverse(const Mtx src, Mtx inv) {
    const float x = src[0][3], y = src[1][3], z = src[2][3];
    Mtx33 t;

    if (!gxb_mtx_inverse_transpose33(src, t)) {
        return 0;
    }
    for (int i = 0; i < 3; i++) {
        inv[i][0] = t[0][i];
        inv[i][1] = t[1][i];
        inv[i][2] = t[2][i];
        inv[i][3] = -(t[2][i] * z + (t[1][i] * y + t[0][i] * x));
    }
    return 1;
}

void PSMTXTrans(Mtx m, float x, float y, float z) {
    PSMTXIdentity(m);
    m[0][3] = x;
    m[1][3] = y;
    m[2][3] = z;
}

void PSMTXTransApply(const Mtx src, Mtx dst, float x, float y, float z) {
    PSMTXCopy(src, dst);
    dst[0][3] += x;
    dst[1][3] += y;
    dst[2][3] += z;
}

void PSMTXScale(Mtx m, float x, float y, float z) {
    memset(m, 0, sizeof(Mtx));
    m[0][0] = x;
    m[1][1] = y;
    m[2][2] = z;
}

void PSMTXScaleApply(const Mtx src, Mtx dst, float x, float y, float z) {
    for (int j = 0; j < 4; j++) {
        dst[0][j] = src[0][j] * x;
        dst[1][j] = src[1][j] * y;
        dst[2][j] = src[2][j] * z;
    }
}

void PSMTXRotTrig(Mtx m, char axis, float sine, float cosine) {
    switch (axis | 0x20) {
    case 'x':
        PSMTXScale(m, 1.0f, cosine, cosine);
        m[1][2] = -sine;
        m[2][1] = sine;
        break;
    case 'y':
        PSMTXScale(m, cosine, 1.0f, cosine);
        m[0][2] = sine;
        m[2][0] = -sine;
        break;
    case 'z':
        PSMTXScale(m, cosine, cosine, 1.0f);
        m[0][1] = -sine;
        m[1][0] = sine;
        break;
    }
}

void PSMTXRotAxisRad(Mtx m, const Vec* axis, float radians) {
    const float s = (float)sin(radians), c = (float)cos(radians), t = 1.0f - c;
    Vec n;
    float tx, ty, tz, sx, sy, sz;

    PSVECNormalize(axis, &n);
    tx = n.x * t, ty = n.y * t, tz = n.z * t;
    sx = n.x * s, sy = n.y * s, sz = n.z * s;
    m[0][0] = tx * n.x + c, m[0][1] = tx * n.y - sz, m[0][2] = tx * n.z + sy, m[0][3] = 0.0f;
    m[1][0] = tx * n.y + sz, m[1][1] = ty * n.y + c, m[1][2] = ty * n.z - sx, m[1][3] = 0.0f;
    m[2][0] = tx * n.z - sy, m[2][1] = ty * n.z + sx, m[2][2] = tz * n.z + c, m[2][3] = 0.0f;
}

void PSMTXQuat(Mtx m, const Quaternion* q) {
    const float x = q->x, y = q->y, z = q->z, w = q->w;
    const float xx = x * x, yy = y * y, zz = z * z;
    const float s = 2.0f / ((zz + xx) + (w * w + yy));
    m[0][0] = 1.0f - (zz + yy) * s, m[0][1] = (x * y - z * w) * s, m[0][2] = (x * z + y * w) * s, m[0][3] = 0.0f;
    m[1][0] = (x * y + z * w) * s, m[1][1] = 1.0f - (zz + xx) * s, m[1][2] = (y * z - x * w) * s, m[1][3] = 0.0f;
    m[2][0] = (x * z - y * w) * s, m[2][1] = (y * z + x * w) * s, m[2][2] = 1.0f - (xx + yy) * s, m[2][3] = 0.0f;
}

void PSMTXMultVec(const Mtx m, const Vec* src, Vec* dst) {
    const float x = src->x, y = src->y, z = src->z;
    dst->x = (m[0][2] * z + m[0][0] * x) + (m[0][3] + m[0][1] * y);
    dst->y = (m[1][2] * z + m[1][0] * x) + (m[1][3] + m[1][1] * y);
    dst->z = (m[2][2] * z + m[2][0] * x) + (m[2][3] + m[2][1] * y);
}

void PSMTXMultVecSR(const Mtx m, const Vec* src, Vec* dst) {
    const float x = src->x, y = src->y, z = src->z;
    dst->x = (m[0][0] * x + m[0][1] * y) + m[0][2] * z;
    dst->y = (m[1][0] * x + m[1][1] * y) + m[1][2] * z;
    dst->z = (m[2][0] * x + m[2][1] * y) + m[2][2] * z;
}

/* The Wii's loop needs a count of 2 or more; this takes any. It sums the last row in another order than PSMTXMultVecSR. */
void PSMTXMultVecArraySR(const Mtx m, const Vec* src, Vec* dst, gxb_math_u32 count) {
#pragma clang loop vectorize(disable)
    for (; count != 0; count--, src++, dst++) {
        const float x = src->x, y = src->y, z = src->z;
        dst->x = (m[0][0] * x + m[0][1] * y) + m[0][2] * z;
        dst->y = (m[1][0] * x + m[1][1] * y) + m[1][2] * z;
        dst->z = (m[2][2] * z + m[2][0] * x) + m[2][1] * y;
    }
}

void PSMTX44Identity(Mtx44 m) {
    memset(m, 0, sizeof(Mtx44));
    m[0][0] = m[1][1] = m[2][2] = m[3][3] = 1.0f;
}

void PSMTX44Copy(const Mtx44 src, Mtx44 dst) {
    memcpy(dst, src, sizeof(Mtx44));
}

void C_MTXOrtho(Mtx44 m, float t, float b, float l, float r, float n, float f) {
    const float width = 1.0f / (r - l), height = 1.0f / (t - b), depth = 1.0f / (f - n);
    memset(m, 0, sizeof(Mtx44));
    m[0][0] = 2.0f * width;
    m[0][3] = -(r + l) * width;
    m[1][1] = 2.0f * height;
    m[1][3] = -(t + b) * height;
    m[2][2] = -depth;
    m[2][3] = -f * depth;
    m[3][3] = 1.0f;
}

void C_MTXLightPerspective(Mtx m, float fov_y, float aspect, float scale_s, float scale_t, float trans_s, float trans_t) {
    const float angle = (fov_y * 0.5f) * 0.01745329252f;
    const float cot = 1.0f / (float)tan(angle);
    memset(m, 0, sizeof(Mtx));
    m[0][0] = (cot / aspect) * scale_s;
    m[0][2] = -trans_s;
    m[1][1] = cot * scale_t;
    m[1][2] = -trans_t;
    m[2][2] = -1.0f;
}

void C_MTXLightOrtho(Mtx m, float t, float b, float l, float r, float scale_s, float scale_t, float trans_s, float trans_t) {
    const float width = 1.0f / (r - l), height = 1.0f / (t - b);
    memset(m, 0, sizeof(Mtx));
    m[0][0] = (2.0f * width) * scale_s;
    m[0][3] = (-(r + l) * width) * scale_s + trans_s;
    m[1][1] = (2.0f * height) * scale_t;
    m[1][3] = (-(t + b) * height) * scale_t + trans_t;
    m[2][3] = 1.0f;
}

void C_QUATMtx(Quaternion* r, const Mtx m) {
    const float trace = (m[0][0] + m[1][1]) + m[2][2];

    if (trace > 0.0f) {
        const float root = sqrtf(1.0f + trace), s = 0.5f / root;
        r->w = root * 0.5f;
        r->x = (m[2][1] - m[1][2]) * s;
        r->y = (m[0][2] - m[2][0]) * s;
        r->z = (m[1][0] - m[0][1]) * s;
    } else {
        /* i is the largest diagonal element, j and k the two after it. */
        int i = m[1][1] > m[0][0] ? 1 : 0, j, k;
        float q[3], root, s;
        if (m[2][2] > m[i][i]) {
            i = 2;
        }
        j = (i + 1) % 3;
        k = (j + 1) % 3;
        root = sqrtf((m[i][i] - (m[j][j] + m[k][k])) + 1.0f);
        s = root != 0.0f ? 0.5f / root : root;
        q[i] = root * 0.5f;
        q[j] = (m[i][j] + m[j][i]) * s;
        q[k] = (m[i][k] + m[k][i]) * s;
        r->w = (m[k][j] - m[j][k]) * s;
        r->x = q[0];
        r->y = q[1];
        r->z = q[2];
    }
}

void C_QUATSlerp(const Quaternion* p, const Quaternion* q, Quaternion* r, float t) {
    float dot = ((p->x * q->x + p->y * q->y) + p->z * q->z) + p->w * q->w;
    float sign = 1.0f, a, b;

    if (dot < 0.0f) {
        dot = -dot;
        sign = -1.0f;
    }
    if (dot <= 1.0f - 0.00001f) {
        const float theta = (float)acos(dot), whole = (float)sin(theta);
        a = (float)sin((1.0f - t) * theta) / whole;
        b = sign * ((float)sin(t * theta) / whole);
    } else {
        a = 1.0f - t;
        b = sign * t;
    }
    r->x = a * p->x + b * q->x;
    r->y = a * p->y + b * q->y;
    r->z = a * p->z + b * q->z;
    r->w = a * p->w + b * q->w;
}

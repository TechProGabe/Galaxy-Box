/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Vectors and quaternions. Sums keep the Wii's order, which depends on how each function pairs the elements. */
#include "gxb_math.h"

#include <math.h>

void PSVECAdd(const Vec* a, const Vec* b, Vec* dst) {
    dst->x = a->x + b->x;
    dst->y = a->y + b->y;
    dst->z = a->z + b->z;
}

void PSVECSubtract(const Vec* a, const Vec* b, Vec* dst) {
    dst->x = a->x - b->x;
    dst->y = a->y - b->y;
    dst->z = a->z - b->z;
}

void PSVECScale(const Vec* src, Vec* dst, float scale) {
    dst->x = src->x * scale;
    dst->y = src->y * scale;
    dst->z = src->z * scale;
}

static float square_mag(const Vec* v) {
    return (v->z * v->z + v->x * v->x) + v->y * v->y;
}

void PSVECNormalize(const Vec* src, Vec* dst) {
    PSVECScale(src, dst, 1.0f / sqrtf(square_mag(src)));
}

float PSVECMag(const Vec* v) {
    return sqrtf(square_mag(v));
}

float C_VECMag(const Vec* v) {
    return sqrtf((v->x * v->x + v->y * v->y) + v->z * v->z);
}

float PSVECDistance(const Vec* a, const Vec* b) {
    const float x = a->x - b->x, y = a->y - b->y, z = a->z - b->z;
    return sqrtf((x * x + y * y) + z * z);
}

float PSVECDotProduct(const Vec* a, const Vec* b) {
    return (a->x * b->x + a->y * b->y) + a->z * b->z;
}

void PSVECCrossProduct(const Vec* a, const Vec* b, Vec* dst) {
    const float x = a->y * b->z - b->y * a->z;
    /* Negated differences, not swapped ones: zero comes out as -0, which atan2 can tell apart. */
    const float y = -(a->x * b->z - b->x * a->z);
    const float z = -(a->y * b->x - b->y * a->x);
    dst->x = x;
    dst->y = y;
    dst->z = z;
}

void PSQUATMultiply(const Quaternion* p, const Quaternion* q, Quaternion* pq) {
    const float px = p->x, py = p->y, pz = p->z, pw = p->w;
    const float qx = q->x, qy = q->y, qz = q->z, qw = q->w;
    pq->x = (py * qz + pw * qx) + (px * qw - pz * qy);
    pq->y = (pz * qx - px * qz) + (py * qw + pw * qy);
    pq->z = (pw * qz - py * qx) - (-pz * qw - px * qy);
    pq->w = (-pz * qz - px * qx) - (py * qy - pw * qw);
}

float PSQUATDotProduct(const Quaternion* p, const Quaternion* q) {
    return (p->z * q->z + p->x * q->x) + (p->w * q->w + p->y * q->y);
}

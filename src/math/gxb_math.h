/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Plain C versions of the Wii math the game links: the SDK's PSMTX, PSVEC, PSQUAT and C_ functions under their own names,
 * and larger kernels (gxb_) that the patched JSystem files call. O06 replaces the hot ones with SSE behind this interface.
 *
 * Results follow the paired-single code: same order of operations, same handling of zero and NaN, and dst may be any
 * input unless a comment says otherwise. Three things differ, everywhere:
 * - multiply-add rounds twice, not once;
 * - frsqrte and fres, estimates there, are exact here, so refined results can differ in the last bits;
 * - an infinite length: the Wii's refinement step gives NaN, these give infinity (or 0 for a normalized vector).
 * "Math on x86" in docs/nonmatching.md has the details. */
#ifndef GXB_MATH_H
#define GXB_MATH_H

/* Beside Petari's own header the types and every prototype must agree; tests/math compiles that. */
#ifdef MTX_H
typedef u32 gxb_math_u32;
#else
typedef struct { float x, y, z; } Vec;
typedef struct { float x, y, z, w; } Quaternion;
typedef float Mtx[3][4];
typedef float Mtx33[3][3];
typedef float Mtx44[4][4];
typedef unsigned int gxb_math_u32;
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* vec.c */
void PSVECAdd(const Vec* a, const Vec* b, Vec* dst);
void PSVECSubtract(const Vec* a, const Vec* b, Vec* dst);
void PSVECScale(const Vec* src, Vec* dst, float scale);
/* A zero vector gives NaN, as on the Wii. The game checks first. */
void PSVECNormalize(const Vec* src, Vec* dst);
float PSVECMag(const Vec* v);
float C_VECMag(const Vec* v);
float PSVECDistance(const Vec* a, const Vec* b);
float PSVECDotProduct(const Vec* a, const Vec* b);
void PSVECCrossProduct(const Vec* a, const Vec* b, Vec* dst);
void PSQUATMultiply(const Quaternion* p, const Quaternion* q, Quaternion* pq);
float PSQUATDotProduct(const Quaternion* p, const Quaternion* q);

/* mtx.c */
void PSMTXIdentity(Mtx m);
void PSMTXCopy(const Mtx src, Mtx dst);
void PSMTXConcat(const Mtx a, const Mtx b, Mtx ab);
/* Returns 0 and leaves inv alone when the determinant is 0. */
gxb_math_u32 PSMTXInverse(const Mtx src, Mtx inv);
void PSMTXTrans(Mtx m, float x, float y, float z);
void PSMTXTransApply(const Mtx src, Mtx dst, float x, float y, float z);
void PSMTXScale(Mtx m, float x, float y, float z);
void PSMTXScaleApply(const Mtx src, Mtx dst, float x, float y, float z);
/* Any axis but x, y, z (either case) leaves m alone. */
void PSMTXRotTrig(Mtx m, char axis, float sine, float cosine);
void PSMTXRotAxisRad(Mtx m, const Vec* axis, float radians);
void PSMTXQuat(Mtx m, const Quaternion* q);
void PSMTXMultVec(const Mtx m, const Vec* src, Vec* dst);
void PSMTXMultVecSR(const Mtx m, const Vec* src, Vec* dst);
void PSMTXMultVecArraySR(const Mtx m, const Vec* src, Vec* dst, gxb_math_u32 count);
void PSMTX44Identity(Mtx44 m);
void PSMTX44Copy(const Mtx44 src, Mtx44 dst);
void C_MTXOrtho(Mtx44 m, float t, float b, float l, float r, float n, float f);
void C_MTXLightPerspective(Mtx m, float fov_y, float aspect, float scale_s, float scale_t, float trans_s, float trans_t);
void C_MTXLightOrtho(Mtx m, float t, float b, float l, float r, float scale_s, float scale_t, float trans_s, float trans_t);
void C_QUATMtx(Quaternion* r, const Mtx m);
void C_QUATSlerp(const Quaternion* p, const Quaternion* q, Quaternion* r, float t);

/* ab[i] = a * b[i]. ab may be b, not a. */
void gxb_mtx_concat_array(const Mtx a, const Mtx* b, Mtx* ab, gxb_math_u32 count);
/* sum += (a * b) * weight, all 3x4. sum must not be a or b. */
void gxb_mtx_concat_madd(Mtx sum, const Mtx a, const Mtx b, float weight);
/* A 3x4 matrix times a full 4x4 one, giving 3x4. dst may be a, not b. */
void gxb_mtx_concat_proj(const Mtx a, const Mtx44 b, Mtx dst);
/* For normals. Returns 0 and leaves dst alone when the determinant is 0. */
int gxb_mtx_inverse_transpose33(const Mtx src, Mtx33 dst);

#ifdef __cplusplus
}
#endif

#endif

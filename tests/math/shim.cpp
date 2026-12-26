// SPDX-License-Identifier: GPL-3.0-or-later
//
// Plain C names for the patched Petari code, so test_math.py can call it. Compiled for this computer with Petari's own
// headers, which are meant for 32 bits: only code that works on floats and small integers is used.
#define private public
#define protected public
#include <Game/Util/MathUtil.hpp>
#include <JSystem/J3DGraphAnimator/J3DAnimation.hpp>
#include <JSystem/J3DGraphAnimator/J3DJointTree.hpp>
#include <JSystem/J3DGraphAnimator/J3DMtxBuffer.hpp>
#include <JSystem/J3DGraphBase/J3DDrawBuffer.hpp>
#include <JSystem/J3DGraphBase/J3DShapeMtx.hpp>
#include <JSystem/J3DGraphBase/J3DStruct.hpp>
#include <JSystem/J3DGraphBase/J3DTransform.hpp>
#include <JSystem/JGeometry/TVec.hpp>
#include <JSystem/JMath/JMath.hpp>
#include <nw4r/math/arithmetic.h>
// For its inline Hermite function.
#include "../../third_party/petari/src/JSystem/J3DGraphAnimator/J3DAnimation.cpp"

namespace MR {
    void vecScaleAdd(const TVec3f*, const TVec3f*, f32);
    void PSvecBlend(const TVec3f*, const TVec3f*, TVec3f*, f32, f32);
}
void J3DPSMtx33Copy(Mtx3P src, Mtx3P dst);

#if defined(_WIN32)
#define T extern "C" __declspec(dllexport)
#else
#define T extern "C" __attribute__((visibility("default")))
#endif
typedef const TVec3f& In;

T f32 t_fastSqrtf(f32 x) { return MR::fastSqrtf(x); }
T f32 t_JMASqrt(f32 x) { return JMASqrt(x); }
T f32 t_JMAFastSqrt(f32 x) { return JMAFastSqrt(x); }
T f32 t_TUtilSqrt(f32 x) { return JGeometry::TUtil< f32 >::sqrt(x); }
T f32 t_fastReciprocal(f32 x) { return JMath::fastReciprocal(x); }
T f32 t_KillElement(const Vec* a, const Vec* b, const Vec* d) { return PSVECKillElement(a, b, d); }
T void t_vecScaleAdd(TVec3f* a, TVec3f* b, f32 s) { MR::vecScaleAdd(a, b, s); }
T void t_PSvecBlend(TVec3f* a, TVec3f* b, TVec3f* d, f32 s, f32 t) { MR::PSvecBlend(a, b, d, s, t); }

T f32 t_Hermite(f32 a, f32 b, f32 c, f32 d, f32 e, f32 f, f32 g) { return JMAHermiteInterpolation(a, b, c, d, e, f, g); }
T f32 t_HermiteS16(f32 a, s16* k) { return J3DHermiteInterpolation(a, k, k + 1, k + 2, k + 3, k + 4, k + 5); }
T void t_copy3(void* d, void* s) { JMath::gekko_ps_copy3(d, s); }
T void t_copy6(void* d, void* s) { JMath::gekko_ps_copy6(d, s); }
T void t_copy12(void* d, void* s) { JMath::gekko_ps_copy12(d, s); }
T void t_copy16(void* d, void* s) { JMath::gekko_ps_copy16(d, s); }
T void t_QuatLerp(Quaternion* p, Quaternion* q, f32 t, Quaternion* d) { JMAQuatLerp(p, q, t, d); }
T void t_ScaleAdd(Vec* a, Vec* b, Vec* d, f32 s) { JMAVECScaleAdd(a, b, d, s); }
T void t_Lerp(Vec* a, Vec* b, Vec* d, f32 t) { JMAVECLerp(a, b, d, t); }

T void t_inlCopy(Vec* s, Vec* d) { JMathInlineVEC::PSVECCopy(s, d); }
T void t_inlAdd(Vec* a, Vec* b, Vec* d) { JMathInlineVEC::PSVECAdd(a, b, d); }
T void t_inlSubtract(Vec* a, Vec* b, Vec* d) { JMathInlineVEC::PSVECSubtract(a, b, d); }
T void t_inlMultiply(Vec* a, Vec* b, Vec* d) { JMathInlineVEC::PSVECMultiply(a, b, d); }
T void t_inlNegate(Vec* s, Vec* d) { JMathInlineVEC::PSVECNegate(s, d); }
T f32 t_inlDot(Vec* a, Vec* b) { return JMathInlineVEC::PSVECDotProduct(a, b); }
T f32 t_inlSquareMag(Vec* a) { return JMathInlineVEC::PSVECSquareMag(a); }
T f32 t_inlSquareDistance(Vec* a, Vec* b) { return JMathInlineVEC::PSVECSquareDistance(a, b); }

T void t_negateInternal(f32* s, f32* d) { JGeometry::negateInternal(s, d); }
T void t_mulInternal(f32* a, f32* b, f32* d) { JGeometry::mulInternal(a, b, d); }
T void t_vecFromVec(Vec* s, Vec* d) { TVec3f v(*s); *d = v; }
T void t_vecFromTVec(TVec3f* s, Vec* d) { TVec3f v(*s); *d = v; }
T void t_vecAssign(TVec3f* s, TVec3f* d) { *d = *s; }
T f32 t_vecDot(TVec3f* a, TVec3f* b) { return a->dot(*b); }
T f32 t_vecSquared(TVec3f* a, TVec3f* b) { return a->squared(*b); }
T void t_vecScaleAddTo(TVec3f* d, TVec3f* s, f32 t) { d->scaleAdd(t, *s); }

T f32 t_CalcZ(MtxPtr m, Vec* v) { return J3DCalcZValue(m, *v); }
T void t_Mtx33Copy(Mtx3P s, Mtx3P d) { J3DPSMtx33Copy(s, d); }
T void t_Mtx33From34(MtxPtr s, Mtx3P d) { J3DPSMtx33CopyFrom34(s, d); }
T void t_InverseTranspose(MtxPtr s, Mtx3P d) { J3DPSCalcInverseTranspose(s, d); }
T void t_ScaleNrm(MtxPtr m, Vec* s) { J3DScaleNrmMtx(m, *s); }
T void t_ScaleNrm33(Mtx3P m, Vec* s) { J3DScaleNrmMtx33(m, *s); }
T void t_ProjConcat(MtxPtr a, MtxPtr b, MtxPtr d) { J3DMtxProjConcat(a, b, d); }
T void t_ArrayConcat(MtxPtr a, MtxPtr b, MtxPtr d, u32 n) { J3DPSMtxArrayConcat(a, b, d, n); }
T void t_SRTAssign(J3DTextureSRTInfo* s, J3DTextureSRTInfo* d) { *d = *s; }
T void t_setEffectMtx(MtxPtr s, f32* d) {
    J3DTexMtxInfo info;
    info.setEffectMtx(s);
    __builtin_memcpy(d, info.mEffectMtx, sizeof(info.mEffectMtx));
}
T void t_setNrmMtx(MtxPtr s, Mtx33* d) {
    alignas(16) char memory[sizeof(J3DMtxBuffer)] = {};
    J3DMtxBuffer* buffer = reinterpret_cast< J3DMtxBuffer* >(memory);
    Mtx33* views[1] = {d - 1};
    buffer->mpNrmMtxArr[1] = views;
    buffer->setNrmMtx(1, s);
}
T void t_Envelope(int envelopes, u8* mixNum, u16* index, f32* weight, Mtx* inverse, Mtx* world, u8* flags, Mtx* out, u8* outFlags) {
    alignas(16) char memory[sizeof(J3DMtxBuffer)] = {}, treeMemory[sizeof(J3DJointTree)] = {};
    J3DMtxBuffer* buffer = reinterpret_cast< J3DMtxBuffer* >(memory);
    J3DJointTree* tree = reinterpret_cast< J3DJointTree* >(treeMemory);
    tree->mWEvlpMtxNum = envelopes;
    tree->mWEvlpMixMtxNum = mixNum;
    tree->mWEvlpMixMtxIndex = index;
    tree->mWEvlpMixWeight = weight;
    tree->mInvJointMtx = inverse;
    buffer->mJointTree = tree;
    buffer->mpAnmMtx = world;
    buffer->mpScaleFlagArr = flags;
    buffer->mpWeightEvlpMtx = out;
    buffer->mpEvlpScaleFlagArr = outFlags;
    buffer->calcWeightEnvelopeMtx();
}

T int t_f32tos16(f32 x) { s16 r; OSf32tos16(&x, &r); return r; }
T int t_f32tou8(f32 x) { u8 r; OSf32tou8(&x, &r); return r; }
T int t_f32tou16(f32 x) { return nw4r::math::F32ToU16(x); }
T f32 t_u16tof32(int x) { return nw4r::math::U16ToF32(x); }
T f32 t_FAbs(f32 x) { return nw4r::math::FAbs(x); }
T f32 t_FSelect(f32 a, f32 b, f32 c) { return nw4r::math::FSelect(a, b, c); }

// Flushes denormal results to zero, as the console will. ARM also flushes denormal inputs, so tests use none with this on.
T int t_flush(int on) {
#if defined(__SSE__)
    __builtin_ia32_ldmxcsr((__builtin_ia32_stmxcsr() & ~0x8000u) | (on ? 0x8000u : 0));
    return 1;
#elif defined(__aarch64__)
    unsigned long long mode;
    __asm__ volatile("mrs %0, fpcr" : "=r"(mode));
    mode = (mode & ~(1ull << 24)) | ((unsigned long long)(on != 0) << 24);
    __asm__ volatile("msr fpcr, %0" : : "r"(mode));
    return 1;
#else
    return !on;
#endif
}

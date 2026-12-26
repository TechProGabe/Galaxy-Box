// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's own effects, and stand-ins for the few functions they call from the rest of the game.
// Compiled with the game's flags.
#include <Game/LiveActor/ShadowController.hpp>
#include <Game/LiveActor/ShadowVolumeBox.hpp>
#include <Game/LiveActor/ShadowVolumeCylinder.hpp>
#include <Game/LiveActor/ShadowVolumeLine.hpp>
#include <Game/LiveActor/ShadowVolumeOvalPole.hpp>
#include <Game/LiveActor/ShadowVolumeSphere.hpp>
#include <Game/LiveActor/VolumeModelDrawer.hpp>
#include <Game/Map/HitInfo.hpp>
#include <Game/NameObj/NameObjAdaptor.hpp>
#include <Game/Player/J3DModelX.hpp>
#include <Game/Player/MarioShadow.hpp>
#include <Game/Scene/SceneObjHolder.hpp>
#include <Game/Screen/BloomEffect.hpp>
#include <Game/Screen/BloomEffectSimple.hpp>
#include <Game/Screen/DepthOfFieldBlur.hpp>
#include <Game/Screen/ImageEffectResource.hpp>
#include <Game/Screen/ScreenAlphaCapture.hpp>
#include <Game/Screen/ScreenBlurEffect.hpp>
#include <Game/Util/CameraUtil.hpp>
#include <Game/Util/DrawUtil.hpp>
#include <Game/Util/MemoryUtil.hpp>
#include <Game/Util/MtxUtil.hpp>
#include <Game/Util/ObjUtil.hpp>
#include <Game/Util/PlayerUtil.hpp>
#include <Game/Util/SchedulerUtil.hpp>
#include <Game/Util/ScreenUtil.hpp>
#include <JSystem/J2DGraph/J2DManage.hpp>
#include <JSystem/J2DGraph/J2DOrthoGraph.hpp>
#include <JSystem/J3DGraphAnimator/J3DJoint.hpp>
#include <JSystem/J3DGraphAnimator/J3DModelData.hpp>
#include <JSystem/J3DGraphBase/J3DMaterial.hpp>
#include <JSystem/J3DGraphBase/J3DShape.hpp>
#include <JSystem/JKernel/JKRHeap.hpp>
#include <JSystem/JKernel/JKRFileLoader.hpp>
#include <JSystem/JUtility/JUTPalette.hpp>
#include <JSystem/JUtility/JUTTexture.hpp>
#include <JSystem/JUtility/JUTVideo.hpp>
#include <revolution/gx.h>
#include <revolution/mtx.h>

#include "bridge.h"
#include "gxb/gpu.h"

extern "C" {
void* aligned_alloc(__SIZE_TYPE__, __SIZE_TYPE__);
void free(void*);
extern GXRenderModeObj GXNtsc480Int;
}

namespace {
void* take(__SIZE_TYPE__ size) {
    void* const p = aligned_alloc(64, (size + 63) & ~static_cast<__SIZE_TYPE__>(63));
    __builtin_memset(p, 0xCD, size);  // what the game's heap leaves there
    return p;
}
}  // namespace
void* operator new(__SIZE_TYPE__ size) { return take(size); }
void* operator new[](__SIZE_TYPE__ size) { return take(size); }
void* operator new(__SIZE_TYPE__ size, int) { return take(size); }
void* operator new[](__SIZE_TYPE__ size, int) { return take(size); }
void operator delete(void* memory) noexcept { free(memory); }
void operator delete[](void* memory) noexcept { free(memory); }

namespace {
GXRenderModeObj mode;
struct Video {  // JUTVideo's first members
    void* table;
    GXRenderModeObj* mode;
    u8 rest[512];
} video = {nullptr, &mode, {}};

BloomEffectSimple* simple;
BloomEffect* bloom;
ScreenBlurEffect* trail;
DepthOfFieldBlur* dof;
ScreenAlphaCapture* alpha;
ImageEffectResource* resource;
bool is_wide;

ImageEffectBase* effect(char name) {
    return name == 'b' ? static_cast<ImageEffectBase*>(bloom) : name == 's' ? static_cast<ImageEffectBase*>(simple) : name == 'd' ? static_cast<ImageEffectBase*>(dof) : trail;
}
}  // namespace

JUTVideo* JUTVideo::sManager = reinterpret_cast<JUTVideo*>(&video);

extern "C" {

int g_steps = 1;
int gxb_frame_last_steps() { return g_steps; }

void g_scene(int wide) {
    is_wide = wide;
    mode = GXNtsc480Int;
    mode.fbWidth = 640, mode.efbHeight = 456;
    resource = new ImageEffectResource();
    alpha = new ScreenAlphaCapture("alpha");
    alpha->createScreenAlpha(0, 1.0f);
    simple = new BloomEffectSimple();
    bloom = new BloomEffect("bloom");
    trail = new ScreenBlurEffect("blur");
    dof = new DepthOfFieldBlur("depth");
}
void g_effect(char name, int steps) {
    effect(name)->mIsActive = steps > 0;
    if (steps) effect(name)->notifyTurnOn();
    for (int i = 0; i < steps; ++i) effect(name)->calcAnim();
}
void g_step() {
    for (const char* name = "bsdm"; *name; ++name) effect(*name)->calcAnim();
}
void g_bloom_set(u8 threshold, u8 intensity, float ring1, float ring2) { bloom->_20 = threshold, bloom->_14 = intensity, bloom->_18 = ring1, bloom->_1C = ring2; }
void g_bloom_before() { bloom->preDraw(); }
void g_bloom_after() { bloom->postDraw(); }
void g_simple_set(int filter, u8 threshold, float intensity) { simple->mMaskFilter = filter, simple->mThreshold = threshold, simple->mIntensity = intensity; }
void g_simple() { simple->draw(); }
void g_dof_set(float intensity, int sharp, int soft) { dof->mIntensity = intensity, dof->mBlurMinDist = sharp, dof->mBlurMaxDist = soft; }
void g_dof() { dof->draw(); }
void g_trail() { trail->draw(); }

}  // extern "C"

// --- shadows ---
namespace {
// What the disc has as ShadowVolumeSphere and ShadowVolumeCylinder: closed, 100 across the middle, front faces outside. The cylinder
// goes from 0 down to -100.
struct Round : J3DShape {
    bool sphere;
    explicit Round(bool s) : sphere(s) {}
    TVec3f at(int ring, int side) const {
        const f32 a = side * 6.2831853f / 48;
        if (!sphere) return ring == 0 ? TVec3f(0.0f, 0.0f, 0.0f) : ring == 3 ? TVec3f(0.0f, -100.0f, 0.0f) : TVec3f(100 * __builtin_cosf(a), ring == 1 ? 0.0f : -100.0f, 100 * __builtin_sinf(a));
        const f32 b = ring * 3.1415927f / 24, r = 100 * __builtin_sinf(b);
        return TVec3f(r * __builtin_cosf(a), 100 * __builtin_cosf(b), r * __builtin_sinf(a));
    }
    virtual void simpleDraw() const override {
        GXClearVtxDesc();
        GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
        GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
        GXSetCurrentMtx(GX_PNMTX0);
        const int rings = sphere ? 24 : 3;
        GXBegin(GX_QUADS, GX_VTXFMT0, rings * 48 * 4);
        for (int i = 0; i < rings; ++i)
            for (int k = 0; k < 48; ++k) {
                const TVec3f v[4] = {at(i, k), at(i + 1, k), at(i + 1, k + 1), at(i, k + 1)};
                for (int n = 0; n < 4; ++n) GXPosition3f32(v[n].x, v[n].y, v[n].z);
            }
        GXEnd();
    }
};
J3DModelData* round_model(bool sphere) {
    static J3DModelData* models[2];
    if (!models[sphere]) {
        J3DMaterial* const material = static_cast<J3DMaterial*>(take(sizeof(J3DMaterial)));
        __builtin_memset(static_cast<void*>(material), 0, sizeof *material);
        material->mShape = new Round(sphere);
        J3DJoint* const joint = static_cast<J3DJoint*>(take(sizeof(J3DJoint)));
        __builtin_memset(static_cast<void*>(joint), 0, sizeof *joint);
        joint->mMesh = material;
        J3DModelData* const data = static_cast<J3DModelData*>(take(sizeof(J3DModelData)));
        __builtin_memset(static_cast<void*>(data), 0, sizeof *data);
        J3DJoint** const joints = new J3DJoint*[1];
        joints[0] = joint;
        data->mJointTree.mJointNodePointer = joints;
        models[sphere] = data;
    }
    return models[sphere];
}

enum { MOST = 400 };
ShadowVolumeDrawer* volumes[MOST];
int volume_count;
TVec3f vec(const float* v) { return TVec3f(v[0], v[1], v[2]); }
ShadowController* control(const float* pos, const float* dir, float length) {
    ShadowController* const c = static_cast<ShadowController*>(take(sizeof(ShadowController)));
    __builtin_memset(static_cast<void*>(c), 0, sizeof *c);
    c->setDropPosFix(vec(pos));
    if (dir) c->_3C.set(vec(dir));
    c->mDropLength = length;
    c->_48.set(vec(pos)), c->_63 = 1;                // on the ground there
    c->_71 = 1;                                      // valid, and not bound to its host's being seen
    return c;
}
void add(ShadowVolumeDrawer* drawer, ShadowController* c) {
    c->setShadowDrawer(drawer);
    volumes[volume_count++] = drawer;
}
MtxPtr axes_of(const float* a) {
    f32(*const m)[4] = static_cast<f32(*)[4]>(take(48));
    for (int i = 0; i < 3; ++i) m[i][0] = a[i], m[i][1] = a[3 + i], m[i][2] = a[6 + i], m[i][3] = 0;
    return m;
}
CollisionShadow* mario;
Triangle no_triangles[1];
}  // namespace

extern "C" {
void g_shadow_none() { volume_count = 0; }
void g_shadow_box(const float* axes, const float* pos, const float* dir, const float* size, float length) {
    ShadowVolumeBox* const box = new ShadowVolumeBox();
    box->setSize(vec(size));
    ShadowController* const c = control(pos, dir, length);
    c->_18 = axes_of(axes);
    add(box, c);
}
void g_shadow_cylinder(const float* pos, const float* dir, float radius, float length) {
    ShadowVolumeCylinder* const cylinder = new ShadowVolumeCylinder();
    cylinder->setRadius(radius);
    add(cylinder, control(pos, dir, length));
}
void g_shadow_sphere(const float* pos, float radius) {
    static const float down[3] = {0, -1, 0};
    ShadowVolumeSphere* const sphere = new ShadowVolumeSphere();
    sphere->setRadius(radius);
    add(sphere, control(pos, down, 0));
}
void g_shadow_oval_pole(const float* axes, const float* pos, const float* dir, const float* size, float length) {
    ShadowVolumeOvalPole* const pole = new ShadowVolumeOvalPole();
    pole->setSize(vec(size));
    ShadowController* const c = control(pos, dir, length);
    c->_18 = axes_of(axes);
    add(pole, c);
}
void g_shadow_line(const float* from, const float* to, const float* dir, float width, float length) {
    ShadowVolumeLine* const line = new ShadowVolumeLine();
    line->setFromWidth(width), line->setToWidth(width);
    line->setFromShadowController(control(from, dir, length)), line->setToShadowController(control(to, dir, length));
    add(line, control(from, dir, length));
}
void g_shadows() {
    MR::loadProjectionMtx();
    MR::setupShadowVolumeDraw();
    for (int i = 0; i < volume_count; ++i) volumes[i]->draw();
}
void g_light(const float* pos, float radius) {
    VolumeModelDrawer* const light = static_cast<VolumeModelDrawer*>(take(sizeof(VolumeModelDrawer)));  // its constructor wants a file
    f32(*const m)[4] = static_cast<f32(*)[4]>(take(48));
    for (int i = 0; i < 3; ++i) for (int k = 0; k < 4; ++k) m[i][k] = k == 3 ? pos[i] : i == k ? radius / 100 : 0;
    light->mMtx = m, light->mModelData = round_model(true), light->mColor = Color8(0x60, 0x40, 0x10, 0xFF);
    MR::setupShadowVolumeDraw();
    light->VolumeModelDrawer::draw();
}
void g_fill() { MR::fillSilhouetteColor(); }

void g_mario_shadow(int mode, const float* pos, const float* dir, const float* up, const float* half, float length) {
    mario = new CollisionShadow(half[0], length);
    mario->setMode(mode);
    mario->_2F0.set(vec(pos)), mario->_24.set(vec(dir)), mario->_3C.set(vec(up));
    mario->_18 = half[1], mario->_1C = half[0], mario->_30C = 0;
}
void g_mario_triangles(int count, const float* xyz, const float* uv) {
    mario->_54 = count;
    for (int i = 0; i < count * 3; ++i) mario->_60[i].set(vec(xyz + i * 3)), mario->_64[i].set(uv[i * 2], uv[i * 2 + 1]), mario->_68[i] = i;
    for (int i = 0; i < count; ++i) mario->_F0[i] = i;
}
void g_mario_capture() {  // JUTTexture::captureDolTexture, as CollisionShadow::drawAndCaptureTex calls it
    GXSetTexCopySrc(608 - 160, 0, 160, 160);
    GXSetTexCopyDst(160, 160, GX_CTF_A8, GX_FALSE);
    GXCopyTex(mario->_300->mImage, GX_FALSE);
}
void g_mario_clear() { mario->clearAlphaBuffer(); }
void g_mario_draw() { mario->draw(); }

// --- stand-ins ---
void DCFlushRange(void*, u32) {}
void DCStoreRangeNoSync(void*, u32) {}
void DCStoreRange(void*, u32) {}
void PPCSync() {}
void PSMTXRotRad(Mtx m, char axis, f32 radians) { PSMTXRotTrig(m, axis, __builtin_sinf(radians), __builtin_cosf(radians)); }  // Overwrite.cpp
}  // extern "C"

NameObj::NameObj(const char* name) : mName(name), mFlag(0), mExecutorIdx(-1) {}
NameObj::~NameObj() {}
void NameObj::init(const JMapInfoIter&) {}
void NameObj::initAfterPlacement() {}
void NameObj::movement() {}
void NameObj::draw() const {}
void NameObj::calcAnim() {}
void NameObj::calcViewAndEntry() {}

JKRHeap* JKRHeap::sCurrentHeap;
void JUTPalette::storeTLUT(_GXTlut, ResTLUT*) {}
void JUTPalette::storeTLUT(_GXTlut, _GXTlutFmt, JUTTransparency, u16, void*) {}
bool JUTPalette::load() { return false; }
void* JKRFileLoader::getGlbResource(const char*, JKRFileLoader*) { return nullptr; }

void* J2DDataManage::get(const char*) { return nullptr; }

JUtility::TColor& JUtility::TColor::operator=(const TColor& other) { __builtin_memcpy(this, &other, sizeof other); return *this; }
Triangle::Triangle() : mParts(nullptr), mIdx(0), mSensor(nullptr) {}
void J3DModelX::directDraw(J3DModel*) {}  // the projected picture of Mario: this test draws one of its own
void J3DModelX::setDrawView(u32) {}
const TVec3f* Triangle::getPos(int i) const { return &mPos[i]; }

void* operator new(__SIZE_TYPE__ size, JKRHeap*, int) { return take(size); }
NameObj* SceneObjHolder::getObj(int) const { return alpha; }

namespace MR {
SceneObjHolder* getSceneObjHolder() {
    alignas(16) static char nothing[sizeof(SceneObjHolder)];
    return reinterpret_cast<SceneObjHolder*>(nothing);
}
const TPos3f& getCameraViewMtx() {
    static TPos3f m;
    m.identity();
    return m;
}
void connectToScene(NameObj*, int, int, int, int) {}
CurrentHeapRestorer::CurrentHeapRestorer(JKRHeap*) : _0(nullptr) {}
CurrentHeapRestorer::~CurrentHeapRestorer() {}
JKRExpHeap* getStationedHeapGDDR3() { return nullptr; }
JKRSolidHeap* getSceneHeapGDDR3() { return nullptr; }
void createImageEffectSystemHolder() {}
ImageEffectResource* getImageEffectResource() { return resource; }
// ScreenUtil.cpp's
s32 getScreenWidth() { return 608; }
s32 getFrameBufferWidth() { return 640; }
bool isScreen16Per9() { return is_wide; }
// CameraUtil.cpp's
f32 getFovy() { return 45.0f; }
f32 getAspect() { return is_wide ? 16.0f / 9 : 4.0f / 3; }
f32 getNearZ() { return 100.0f; }
f32 getFarZ() { return 500000.0f; }
void loadProjectionMtx() {
    const f32 n = getNearZ(), f = getFarZ(), tall = 2.4142136f;  // cot(getFovy() / 2)
    Mtx44 m = {{tall / getAspect(), 0, 0, 0}, {0, tall, 0, 0}, {0, 0, -n / (f - n), -n * f / (f - n)}, {0, 0, -1, 0}};
    GXSetProjection(m, GX_PERSPECTIVE);
}
void loadViewMtx() {
    GXLoadPosMtxImm(getCameraViewMtx(), GX_PNMTX0);
    GXSetCurrentMtx(GX_PNMTX0);
}
NameObj* createSceneObj(int) { return nullptr; }
bool isValidDraw(const LiveActor*) { return true; }
J3DModelData* getJ3DModelData(const char* name) { return round_model(name[12] == 'S'); }  // ShadowVolumeSphere, ShadowVolumeCylinder
void setMarioShadowTex(JUTTexture*) {}
void copyMemory(void* to, const void* from, u32 size) { __builtin_memcpy(to, from, size); }
void zeroMemory(void* at, u32 size) { __builtin_memset(at, 0, size); }
ProhibitSchedulerAndInterrupts::ProhibitSchedulerAndInterrupts(bool) {}
ProhibitSchedulerAndInterrupts::~ProhibitSchedulerAndInterrupts() {}
}  // namespace MR

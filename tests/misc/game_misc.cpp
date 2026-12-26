// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's own classes that G13 changed, and stand-ins for the few functions they call from the rest of the game. Compiled with
// the game's flags.
#define private public  // the one GameSystem and the one JUTVideo, which nothing but their own code can make
#include <Game/Util/SingletonHolder.hpp>
#include <JSystem/JUtility/JUTVideo.hpp>
#undef private
#include <Game/LiveActor/LiveActor.hpp>
#include <Game/Animation/AnmPlayer.hpp>
#include <Game/LiveActor/MaterialCtrl.hpp>
#include <Game/LiveActor/MirrorCamera.hpp>
#include <Game/LiveActor/ModelManager.hpp>
#include <Game/MapObj/NormalMapBase.hpp>
#include <Game/Player/MarioActor.hpp>
#include <Game/Scene/SceneObjHolder.hpp>
#include <Game/System/GameSystem.hpp>
#include <Game/System/ResourceHolder.hpp>
#include <Game/System/ResourceInfo.hpp>
#include <Game/System/GameSystemObjHolder.hpp>
#include <Game/Util/CameraUtil.hpp>
#include <Game/Util/DirectDraw.hpp>
#include <Game/Util/DrawUtil.hpp>
#include <Game/Util/FurCtrl.hpp>
#include <Game/Util/FurDrawer.hpp>
#include <Game/Util/FurMulti.hpp>
#include <Game/Util/FurParam.hpp>
#include <Game/Util/FurShader.hpp>
#include <Game/Util/LightUtil.hpp>
#include <Game/Util/LiveActorUtil.hpp>
#include <Game/Util/MathUtil.hpp>
#include <Game/Util/MtxUtil.hpp>
#include <Game/Util/MemoryUtil.hpp>
#include <Game/Util/ObjUtil.hpp>
#include <JSystem/J3DGraphAnimator/J3DModel.hpp>
#include <JSystem/J3DGraphAnimator/J3DModelData.hpp>
#include <JSystem/J3DGraphBase/J3DSys.hpp>
#include <JSystem/JUtility/JUTTexture.hpp>
#include <revolution/gx.h>

#include "../model/bridge.h"
#include "bridge.h"
#include "gxb/gpu.h"

namespace {
template <class T> T* blank() {
    T* const p = static_cast<T*>(b_take(sizeof(T), 32));
    __builtin_memset(static_cast<void*>(p), 0, sizeof(T));
    return p;
}
f32 fovy = 45;
FurDrawManager* fur;
TVec3f lights[2];
TProj3f projection;
MirrorCamera* mirror;
JUTTexture* screen;
MarioActor* masked;
}  // namespace
void gxb_mask_texture(JUTTexture*);       // MarioActorSpecialDraw.cpp, called by MarioActorDraw.cpp

extern "C" {
void g_start() {                          // for MR::getRandom()
    GameSystem* const system = blank<GameSystem>();
    system->mObjHolder = blank<GameSystemObjHolder>();
    system->mObjHolder->mRandom.mSeed = 1;
    SingletonHolder<GameSystem>::sInstance = system;
    static GXRenderModeObj mode;          // for MR::clearZBuffer()
    mode.fbWidth = 640, mode.efbHeight = 456;
    JUTVideo::sManager = blank<JUTVideo>();
    JUTVideo::sManager->mRenderObj = &mode;
}
void* g_actor(void* model, const float at[3], const float scale[3]) {
    LiveActor* const actor = blank<LiveActor>();
    actor->mModelManager = static_cast<ModelManager*>(model);
    actor->mPosition.set(at[0], at[1], at[2]);
    actor->mScale.set(scale[0], scale[1], scale[2]);
    return actor;
}
void g_fovy(float degrees) { fovy = degrees; }

void* g_texture(const void* record, unsigned width, unsigned height, unsigned format, const void* texels, unsigned bytes) {
    ResTIMG* const t = static_cast<ResTIMG*>(b_take(sizeof(ResTIMG) + bytes, 32));
    __builtin_memset(static_cast<void*>(t), 0, sizeof(ResTIMG));
    t->mFormat = static_cast<u8>(format), t->mWidth = static_cast<u16>(width), t->mHeight = static_cast<u16>(height);
    t->mWrapS = t->mWrapT = GX_REPEAT, t->mMinType = t->mMagType = GX_LINEAR, t->mImageNum = 1, t->mImageDataOffset = sizeof(ResTIMG);
    __builtin_memcpy(t + 1, record ? record : texels, bytes);
    return t;
}

void g_tiled8(unsigned char* texels, unsigned width, unsigned height) { TDDraw::tileConversion8(texels, width, height); }

void g_dots() {
    masked = blank<MarioActor>();
    for (JUTTexture*& mask : masked->mMaskTextures) {
        mask = new JUTTexture(8, 8, GX_TF_IA4);
        mask->mWrapS = mask->mWrapT = 1, mask->mMinType = mask->mMagType = 0;
        mask->init();
        gxb_mask_texture(mask);
    }
    masked->initDarkMask();               // on the console they start as whatever was in memory
}
const unsigned char* g_dots_step(int dark, float distance) {
    dark ? masked->updateDarkMask(0) : masked->updateRandomTexture(distance);
    return masked->mMaskTextures[masked->_B88]->mImage;
}
void g_dots_draw(const float at[3], const float normal[3]) {
    masked->drawWallShade(TVec3f(at[0], at[1], at[2]), TVec3f(normal[0], normal[1], normal[2]), 0);
}

void g_screen(void* d, const char* name) {
    J3DModelData* const data = static_cast<J3DModelData*>(d);
    if (!screen) screen = new JUTTexture(640, 456, GX_TF_RGB565, true);
    for (u16 i = 0; i < data->getTexture()->getNum(); i++)
        if (!__builtin_strcmp(data->getTextureName()->getName(i), name)) data->getTexture()->setResTIMG(i, *screen->mTIMG);
}
void g_capture() {                                    /* CaptureScreenDirector::capture, when nobody holds the picture */
    gxb_copy_bends(screen->mImage, 1);
    screen->capture(0, 0, GX_TF_RGB565, false, 0);
}
void g_projection(const float matrix[4][4]) { __builtin_memcpy(projection.mMtx, matrix, 64); }
void* g_setter(void* model, int m) {
    J3DModel* const j = static_cast<ModelManager*>(model)->getJ3DModel();
    return m ? static_cast<MaterialCtrl*>(new MirrorReflectionMtxSetter(j, nullptr)) : new ViewProjmapEffectMtxSetter(j->getModelData());
}
void g_update(void* setter) { static_cast<MaterialCtrl*>(setter)->update(); }
void g_mirror(void* data, float view[3][4], float normal[3], float position[3]) {
    mirror = new MirrorCamera("");
    mirror->setMirrorMapInfo(static_cast<J3DModelData*>(data));
    mirror->movement();
    __builtin_memcpy(view, mirror->mViewMtx.toMtxPtr(), 48);
    for (int k = 0; k < 3; k++) normal[k] = (&mirror->_18.x)[k], position[k] = (&mirror->_C.x)[k];
}
void g_mirror_end() {
    MR::clearZBuffer();
    GXColor c = {0, 0, 255, 0};
    MR::fillScreen(c);
}

void* g_normal(void* model, const float at[3], const float turn[3], const float scale[3], const float light_a[3], const float light_b[3], int back_light) {
    NormalMapBase* const n = new NormalMapBase("");
    n->mModelManager = static_cast<ModelManager*>(model);
    n->mPosition.set(at[0], at[1], at[2]), n->mRotation.set(turn[0], turn[1], turn[2]), n->mScale.set(scale[0], scale[1], scale[2]);
    lights[0].set(light_a[0], light_a[1], light_a[2]), lights[1].set(light_b[0], light_b[1], light_b[2]);
    n->_4C5 = 1, n->_4C4 = 0;             // initNormalMap(), with a dimmer light than it has without a .nrm.txt
    n->setupLighting();
    n->mAmbColor = 8, n->mMatColor = 110, n->mAmbAlpha = 0, n->mMatAlpha = 60, n->mBackLightMode = static_cast<u8>(back_light);
    n->setupTexture();
    return n;
}
void g_normal_draw(void* n) { static_cast<NormalMapBase*>(n)->draw(); }

void* g_fur(void* a, int shape, const GameFur* f, void* body, void* length) {
    LiveActor* const actor = static_cast<LiveActor*>(a);
    if (!fur) fur = new FurDrawManager(64);
    FurParam* const p = new FurParam;
    *p = {f->layers, f->length, f->length_curve, 0, 1, f->bright_tip, f->bright_root, 0.6f, f->alpha_tip, f->alpha_root, 1, f->skin_tip, f->skin_root,
          5.419921875f, 4, 1, {54, 48, 44, 0}, {0.8f, 0.6f, 0.3f, 0.09f}, {0.517f, 0.386f, 0.3645f, 0.1713f}, {26, 64, 98, 212}};
    FurMulti* const multi = new FurMulti(actor, 1);
    multi->setLayerDirect(0, 0, static_cast<u32>(shape), static_cast<u32>(f->layers), p, static_cast<ResTIMG*>(body), static_cast<ResTIMG*>(length), nullptr, nullptr);
    multi->mFurCtrls[0]->mDynamicParam.mLightParam = new FurLightParam;
    multi->addToManager();
    return multi->mFurCtrls[0];
}
void g_fur_draw() {
    if (!fur) fur = new FurDrawManager(64);
    fur->draw();
}
void g_fur_near(void* f) { static_cast<FurCtrl*>(f)->mRadius = 0, fovy = 1; }
void g_fur_forget() { fur = nullptr; }

void g_shell(int count, const float* position, int places, const float* normals, const float* coordinates, int units, const unsigned short* normal,
             const unsigned short* coordinate, void* length_map, float length, float* out) {
    J3DModel* const model = blank<J3DModel>();
    J3DVertexData* const data = blank<J3DVertexData>();
    CShader* const shader = blank<CShader>();
    shader->mLengthMap.setLengthMap(static_cast<ResTIMG*>(length_map));
    shader->_1C = length, shader->_20 = static_cast<u8>(units), shader->_21 = static_cast<u8>(places);
    shader->_23 = units ? GX_S16 : GX_F32, shader->_24 = places ? GX_S16 : GX_F32, shader->_25 = GX_F32;
    shader->mIndexArray = new CShader::CIndex[static_cast<u32>(count)];
    u32 last = 0;
    for (int i = 0; i < count; i++) {
        shader->mIndexArray[i]._0 = normal[i], shader->mIndexArray[i]._2 = coordinate[i];
        if (coordinate[i] != 0xFFFF && coordinate[i] > last) last = coordinate[i];
    }
    s16* const fixed = new s16[static_cast<u32>(count) * 3];
    s16* const moved = new s16[static_cast<u32>(count) * 3];
    s16* const fixed_uv = new s16[(last + 1) * 2];
    for (int i = 0; places && i < count * 3; i++) fixed[i] = moved[i] = static_cast<s16>(position[i] * static_cast<f32>(1 << places));
    for (u32 i = 0; units && i < (last + 1) * 2; i++) fixed_uv[i] = static_cast<s16>(coordinates[i] * static_cast<f32>(1 << units) + (coordinates[i] < 0 ? -0.5f : 0.5f));
    data->mVtxNum = static_cast<u32>(count);
    data->mVtxTexCoordArray[0] = units ? static_cast<void*>(fixed_uv) : const_cast<float*>(coordinates);
    J3DVertexBuffer& b = model->mVertexBuffer;
    b.setVertexData(data);
    b.mCurrentVtxPos = places ? static_cast<void*>(fixed) : const_cast<float*>(position);
    b.mCurrentVtxNrm = const_cast<float*>(normals);
    b.mTransformedVtxPosArray[0] = b.mTransformedVtxPosArray[1] = places ? static_cast<void*>(moved) : out;
    if (!places) __builtin_memcpy(out, position, static_cast<u32>(count) * 12);
    shader->CShader::calc(model);
    for (int i = 0; places && i < count * 3; i++) out[i] = static_cast<f32>(moved[i]) / static_cast<f32>(1 << places);
}
}

// ---- the rest of the game ----

NameObj::NameObj(const char* name) : mName(name) {}
NameObj::~NameObj() {}
void NameObj::init(const JMapInfoIter&) {}
void NameObj::initAfterPlacement() {}
void NameObj::movement() {}
void NameObj::draw() const {}
void NameObj::calcAnim() {}
void NameObj::calcViewAndEntry() {}
LiveActorFlag::LiveActorFlag() { __builtin_memset(static_cast<void*>(this), 0, sizeof *this); }
JUTVideo* JUTVideo::sManager;
J3DModelData* ModelManager::getJ3DModelData() const { return getJ3DModel()->getModelData(); }
LiveActor::LiveActor(const char* name) : NameObj(name) { mActorLightCtrl = nullptr; }
void LiveActor::init(const JMapInfoIter&) {}
void LiveActor::movement() {}
void LiveActor::calcAnim() {}
void LiveActor::calcViewAndEntry() {}
void LiveActor::appear() {}
void LiveActor::makeActorAppeared() {}
void LiveActor::kill() {}
void LiveActor::makeActorDead() {}
bool LiveActor::receiveMessage(u32, HitSensor*, HitSensor*) { return false; }
MtxPtr LiveActor::getBaseMtx() const { return mModelManager->getJ3DModel()->mBaseTransformMtx; }
MtxPtr LiveActor::getTakingMtx() const { return getBaseMtx(); }
void LiveActor::startClipped() {}
void LiveActor::endClipped() {}
void LiveActor::calcAndSetBaseMtx() {}
void LiveActor::attackSensor(HitSensor*, HitSensor*) {}
bool LiveActor::receiveMsgApart(HitSensor*, HitSensor*) { return false; }
void* operator new[](__SIZE_TYPE__ size, JKRHeap*, int align) { return b_take(size, static_cast<unsigned>(align)); }
extern "C" void OSLockMutex(OSMutex*) {}
extern "C" void OSUnlockMutex(OSMutex*) {}
void AnmPlayerBase::reflectFrame() {}
void AnmPlayerBase::update() {}
NameObj* SceneObjHolder::getObj(int id) const { return id == SceneObj_MirrorCamera ? static_cast<NameObj*>(mirror) : fur; }

namespace MR {
SceneObjHolder* getSceneObjHolder() {
    alignas(SceneObjHolder) static u8 holder[sizeof(SceneObjHolder)];
    return reinterpret_cast<SceneObjHolder*>(holder);
}
void connectToScene(NameObj*, int, int, int, int) {}
bool isEqualString(const char* a, const char* b) { return !__builtin_strcmp(a, b); }
bool isClipped(const LiveActor*) { return false; }
bool isDead(const LiveActor*) { return false; }
bool isHiddenModel(const LiveActor*) { return false; }
void loadActorLight(const LiveActor*) {}  // the machine has its light
void loadLight(int) {}
s32 getJointNum(const LiveActor* actor) { return actor->mModelManager->getJ3DModel()->getModelData()->getJointNum(); }
J3DJoint* getJoint(const LiveActor* actor, u16 n) { return actor->mModelManager->getJ3DModel()->getModelData()->getJointNodePointer(n); }
MtxPtr getJointMtx(const LiveActor* actor, int n) { return actor->mModelManager->getJ3DModel()->getAnmMtx(n); }
bool isPlayerInAreaObj(const char*) { return true; }
const TProj3f& getCameraProjectionMtx() { return projection; }
const TPos3f& getMirrorCameraViewMtx() { return getMirrorCamera()->mViewMtx; }
const TPos3f& getMirrorModelTexMtx() { return getMirrorCamera()->mModelTexMtx; }
const TPos3f& getCameraViewMtx() { return reinterpret_cast<const TPos3f&>(j3dSys.mViewMtx); }
TVec3f getCamZdir() { return TVec3f(j3dSys.mViewMtx[2][0], j3dSys.mViewMtx[2][1], j3dSys.mViewMtx[2][2]); }
void loadViewMtx() { GXLoadPosMtxImm(j3dSys.mViewMtx, GX_PNMTX0), GXSetCurrentMtx(GX_PNMTX0); }
void loadProjectionMtx() {}               // the machine has its camera
s32 getScreenWidth() { return 608; }
void makeMtxTR(MtxPtr m, const LiveActor* a) { makeMtxTR(m, a->mPosition.x, a->mPosition.y, a->mPosition.z, a->mRotation.x, a->mRotation.y, a->mRotation.z); }
void makeMtxTRS(MtxPtr m, const LiveActor* a) {
    makeMtxTRS(m, a->mPosition.x, a->mPosition.y, a->mPosition.z, a->mRotation.x, a->mRotation.y, a->mRotation.z, a->mScale.x, a->mScale.y, a->mScale.z);
}
void calcLightPos0(TVec3f* to, const LiveActor*) { *to = lights[0]; }
void calcLightPos1(TVec3f* to, const LiveActor*) { *to = lights[1]; }
const char* getModelResName(const LiveActor*) { return "thing"; }
ResourceHolder* getResourceHolder(const LiveActor*) {         // an archive with no other files
    static ResourceHolder* const holder = blank<ResourceHolder>();
    if (!holder->mFileInfoTable) holder->mFileInfoTable = new ResTable;
    return holder;
}
ResTIMG* getTexFromArc(const char*, const LiveActor*) { return nullptr; }
JKRSolidHeap* getSceneHeapGDDR3() { return nullptr; }
u32 getHashCodeLower(const char*) { return 0; }
u32 getFrameBufferWidth() { return 640; }
void scan32(const char*, const char*, s32*) {}
void scans16x4(const char*, const char*, s16*) {}
void scan8(const char*, const char*, u8*) {}
void scan16(const char*, const char*, u16*) {}
f32 getNearZ() { return 10; }
f32 getFarZ() { return 10000; }
f32 getFovy() { return fovy; }
f32 calcCameraDistanceZ(const TVec3f& at) {
    const MtxPtr v = j3dSys.mViewMtx;
    return __builtin_fabsf(at.x * v[2][0] + at.y * v[2][1] + at.z * v[2][2] + v[2][3]);
}
}  // namespace MR

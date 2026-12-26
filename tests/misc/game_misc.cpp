// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's own classes that G13 changed, and stand-ins for the few functions they call from the rest of the game. Compiled with
// the game's flags.
#define private public  // the one GameSystem, which nothing but its own code can make
#include <Game/Util/SingletonHolder.hpp>
#undef private
#include <Game/LiveActor/LiveActor.hpp>
#include <Game/LiveActor/ModelManager.hpp>
#include <Game/Scene/SceneObjHolder.hpp>
#include <Game/System/GameSystem.hpp>
#include <Game/System/GameSystemObjHolder.hpp>
#include <Game/Util/CameraUtil.hpp>
#include <Game/Util/DirectDraw.hpp>
#include <Game/Util/FurCtrl.hpp>
#include <Game/Util/FurDrawer.hpp>
#include <Game/Util/FurMulti.hpp>
#include <Game/Util/FurParam.hpp>
#include <Game/Util/FurShader.hpp>
#include <Game/Util/LightUtil.hpp>
#include <Game/Util/LiveActorUtil.hpp>
#include <Game/Util/MathUtil.hpp>
#include <Game/Util/MemoryUtil.hpp>
#include <Game/Util/ObjUtil.hpp>
#include <JSystem/J3DGraphAnimator/J3DModel.hpp>
#include <JSystem/J3DGraphAnimator/J3DModelData.hpp>
#include <JSystem/J3DGraphBase/J3DSys.hpp>
#include <JSystem/JUtility/JUTTexture.hpp>
#include <revolution/gx.h>

#include "../model/bridge.h"
#include "bridge.h"

namespace {
template <class T> T* blank() {
    T* const p = static_cast<T*>(b_take(sizeof(T), 32));
    __builtin_memset(static_cast<void*>(p), 0, sizeof(T));
    return p;
}
f32 fovy = 45;
FurDrawManager* fur;
}  // namespace

extern "C" {
void g_start() {                          // for MR::getRandom()
    GameSystem* const system = blank<GameSystem>();
    system->mObjHolder = blank<GameSystemObjHolder>();
    system->mObjHolder->mRandom.mSeed = 1;
    SingletonHolder<GameSystem>::sInstance = system;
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
void g_fur_draw() { fur->draw(); }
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
NameObj* SceneObjHolder::getObj(int) const { return fur; }

namespace MR {
SceneObjHolder* getSceneObjHolder() {
    alignas(SceneObjHolder) static u8 holder[sizeof(SceneObjHolder)];
    return reinterpret_cast<SceneObjHolder*>(holder);
}
void connectToScene(NameObj*, int, int, int, int) {}
bool isClipped(const LiveActor*) { return false; }
bool isDead(const LiveActor*) { return false; }
bool isHiddenModel(const LiveActor*) { return false; }
void loadActorLight(const LiveActor*) {}  // the machine has its light
void loadLight(int) {}
s32 getJointNum(const LiveActor* actor) { return actor->mModelManager->getJ3DModel()->getModelData()->getJointNum(); }
J3DJoint* getJoint(const LiveActor* actor, u16 n) { return actor->mModelManager->getJ3DModel()->getModelData()->getJointNodePointer(n); }
MtxPtr getJointMtx(const LiveActor* actor, int n) { return actor->mModelManager->getJ3DModel()->getAnmMtx(n); }
f32 getNearZ() { return 10; }
f32 getFarZ() { return 10000; }
f32 getFovy() { return fovy; }
f32 calcCameraDistanceZ(const TVec3f& at) {
    const MtxPtr v = j3dSys.mViewMtx;
    return __builtin_fabsf(at.x * v[2][0] + at.y * v[2][1] + at.z * v[2][2] + v[2][3]);
}
}  // namespace MR

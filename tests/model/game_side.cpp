// SPDX-License-Identifier: GPL-3.0-or-later
//
// Loads, moves and draws models through the game's own J3D classes and its DrawBuffer, in the order that ResourceHolder,
// ModelManager and the animation players do it, and stands in for the few functions that need the rest of the game. Compiled
// with the game's flags.
#include <Game/LiveActor/ActorLightCtrl.hpp>
#include <Game/LiveActor/LiveActor.hpp>
#include <Game/LiveActor/ModelManager.hpp>
#include <Game/System/DrawBuffer.hpp>
#include <Game/System/ShapePacketUserData.hpp>
#include <Game/Util/CameraUtil.hpp>
#include <Game/Util/LiveActorUtil.hpp>
#include <Game/Util/MemoryUtil.hpp>
#include <Game/Util/ModelUtil.hpp>
#include <Game/Util/MutexHolder.hpp>
#include <Game/Util/SchedulerUtil.hpp>
#include <JSystem/J3DGraphAnimator/J3DAnimation.hpp>
#include <JSystem/J3DGraphAnimator/J3DJoint.hpp>
#include <JSystem/J3DGraphAnimator/J3DMaterialAnm.hpp>
#include <JSystem/J3DGraphAnimator/J3DMaterialAttach.hpp>
#include <JSystem/J3DGraphAnimator/J3DModel.hpp>
#include <JSystem/J3DGraphAnimator/J3DModelData.hpp>
#include <JSystem/J3DGraphBase/J3DDrawBuffer.hpp>
#include <JSystem/J3DGraphBase/J3DFifo.hpp>
#include <JSystem/J3DGraphBase/J3DMaterial.hpp>
#include <JSystem/J3DGraphBase/J3DPacket.hpp>
#include <JSystem/J3DGraphBase/J3DShape.hpp>
#include <JSystem/J3DGraphBase/J3DShapeMtx.hpp>
#include <JSystem/J3DGraphBase/J3DSys.hpp>
#include <JSystem/J3DGraphBase/J3DTexture.hpp>
#include <JSystem/J3DGraphLoader/J3DAnmLoader.hpp>
#include <JSystem/J3DGraphLoader/J3DJointFactory.hpp>
#include <JSystem/J3DGraphLoader/J3DMaterialFactory.hpp>
#include <JSystem/J3DGraphLoader/J3DModelLoader.hpp>
#include <JSystem/JKernel/JKRHeap.hpp>
#include <revolution/gx.h>
#include <revolution/os.h>

#include "bridge.h"

extern "C" {
int vsnprintf(char*, __SIZE_TYPE__, const char*, __builtin_va_list);
void (*b_stop)(const char* message);
void* (*b_take)(unsigned long size, unsigned align);
void (*b_give)(void* memory);

__attribute__((noreturn)) void gxb_fatal(const char* format, ...) {
    static char text[512];
    __builtin_va_list args;
    __builtin_va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    __builtin_va_end(args);
    b_stop(text);
    __builtin_trap();
}
}

namespace {
J3DModel* of(void* model) { return static_cast<J3DModel*>(model); }
J3DModelData* data_of(void* data) { return static_cast<J3DModelData*>(data); }
Mtx inverse_view;
bool undrawn;
/* All that DrawBuffer asks of an actor is its model */
const LiveActor* actor_of(void* model) {
    LiveActor* const actor = static_cast<LiveActor*>(b_take(sizeof(LiveActor), 16));
    __builtin_memset(static_cast<void*>(actor), 0, sizeof(LiveActor));
    actor->mModelManager = static_cast<ModelManager*>(model);
    return actor;
}
}  // namespace

extern "C" {
int gxb_frame_undrawn(void) { return undrawn; }


void b_start() {
    J3DShape::sOldVcdVatCmd = nullptr;
    j3dSys.drawInit();
}

void b_view(const float m[3][4]) {
    PSMTXCopy(m, j3dSys.mViewMtx);
    PSMTXInverse(m, inverse_view);
}

void* b_load(const void* file) {
    if (static_cast<const u32*>(file)[1] >> 8 == 'bdl') {
        J3DModelData* const data = J3DModelLoaderDataBase::loadBinaryDisplayList(file, J3DMLF_Material_UseIndirect | J3DMLF_UseUniqueMaterials);
        if (data) MR::initEnvelopeAndEnvMapOrProjMapModelData(data);
        return data;
    }
    J3DModelData* const data =
        J3DModelLoaderDataBase::load(file, J3DMLF_Material_PE_Full | J3DMLF_Material_UseIndirect | J3DMLF_UseUniqueMaterials | J3DMLF_21);
    if (data) data->newSharedDisplayList(0);
    return data;
}
void* b_materials(const void* file) { return J3DModelLoaderDataBase::loadMaterialTable(file); }

void* b_model(void* d, unsigned changes) {
    J3DModelData* const data = data_of(d);
    if (changes) {  // MaterialAnmBuffer
        J3DMaterialAnm* const anm = new J3DMaterialAnm[data->getMaterialNum()];
        for (u16 i = 0; i < data->getMaterialNum(); ++i)
            if (!data->getMaterialNodePointer(i)->mMaterialAnm) data->getMaterialNodePointer(i)->mMaterialAnm = &anm[i];
    }
    MR::invalidateMtxCalc(data);
    J3DModel* const model = new J3DModel(data, J3DMdlFlag_UseSharedDL | (changes ? J3DMdlFlag_DifferedDLBuffer : 0), 1);
    MR::initJ3DShapePacketUserData(model);
    model->unlock();
    model->calc();
    model->calcMaterial();
    model->viewCalc();
    model->viewCalc();
    if (data->getModelDataType() == 0) model->makeDL();
    model->lock();
    if (changes)
        for (u16 i = 0; i < data->getMaterialNum(); ++i) model->getMatPacket(i)->getShapePacket()->newDifferedDisplayList(changes);
    return model;
}
void b_place(void* model, const float m[3][4], const float scale[3]) {
    PSMTXCopy(m, of(model)->mBaseTransformMtx);
    of(model)->mBaseScale.x = scale[0], of(model)->mBaseScale.y = scale[1], of(model)->mBaseScale.z = scale[2];
}
/* Every second time as a step that isn't drawn does it (O07): the skins' matrices come late, when somebody asks */
void b_joints(void* model) {
    static bool late;
    undrawn = late = !late;
    of(model)->calc();
    undrawn = false;
}
void b_change(void* model, unsigned changes) {
    J3DModelData* const data = of(model)->getModelData();
    of(model)->calcMaterial();
    if (!changes) return;
    for (u16 i = 0; i < data->getMaterialNum(); ++i) {  // DisplayListMaker::diff
        j3dSys.setMatPacket(of(model)->getMatPacket(i));
        data->getMaterialNodePointer(i)->diff(changes);
    }
}
void b_look(void* model) { of(model)->viewCalc(); }

void* b_buffer(void* model, int most) {
    DrawBuffer* const buffer = new DrawBuffer(of(model));
    buffer->init(most);
    return buffer;
}
void b_add(void* buffer, void* model) { static_cast<DrawBuffer*>(buffer)->add(actor_of(model)); }
void b_remove(void* buffer, void* model) { static_cast<DrawBuffer*>(buffer)->remove(actor_of(model)); }
void b_draw(void* buffer, int clear_ones) {
    if (clear_ones) static_cast<DrawBuffer*>(buffer)->drawXlu();
    else static_cast<DrawBuffer*>(buffer)->drawOpa();
}
void b_entry(void* const* models, int count, int sort) {
    static J3DDrawBuffer* opaque;
    static J3DDrawBuffer* clear;
    opaque = new J3DDrawBuffer(0x20), clear = new J3DDrawBuffer(0x20);
    opaque->mSortMode = clear->mSortMode = static_cast<J3DDrawBufSortMode>(sort);
    opaque->frameInit(), clear->frameInit();
    j3dSys.mDrawBuffer[J3DSysDrawBuf_Opa] = opaque, j3dSys.mDrawBuffer[J3DSysDrawBuf_Xlu] = clear;
    for (int i = 0; i < count; ++i) of(models[i])->entry();
    j3dSys.mDrawMode = 3, opaque->draw();
    j3dSys.mDrawMode = 4, clear->draw();
}

static const u8* opened;  // the last animation, for b_read()
void* b_animation(const void* file) {
    opened = static_cast<const u8*>(file);
    return J3DAnmLoaderDataBase::load(file);
}
void b_attach(void* d, void* animation, int kind) {
    J3DModelData* const data = data_of(d);
    J3DMaterialTable& table = data->mMaterialTable;
    if (kind == B_TEXTURE_MATRIX) {
        static_cast<J3DAnmTextureSRTKey*>(animation)->searchUpdateMaterialID(data);
        table.entryTexMtxAnimator(static_cast<J3DAnmTextureSRTKey*>(animation));
    } else if (kind == B_REGISTER) {
        static_cast<J3DAnmTevRegKey*>(animation)->searchUpdateMaterialID(data);
        table.entryTevRegAnimator(static_cast<J3DAnmTevRegKey*>(animation));
    } else if (kind == B_PATTERN) {
        static_cast<J3DAnmTexPattern*>(animation)->searchUpdateMaterialID(data);
        table.entryTexNoAnimator(static_cast<J3DAnmTexPattern*>(animation));
    } else {
        static_cast<J3DAnmColor*>(animation)->searchUpdateMaterialID(data);
        table.entryMatColorAnimator(static_cast<J3DAnmColor*>(animation));
    }
}
void b_frame(void* animation, float frame) { static_cast<J3DAnmBase*>(animation)->setFrame(frame); }
void b_move(void* d, void* animation) {
    J3DModelData* const data = data_of(d);
    for (u16 i = 0; i < data->getJointNum(); ++i)
        static_cast<J3DAnmTransform*>(animation)->getTransform(i, &data->getJointNodePointer(i)->getTransformInfo());
}
void b_moved(void* animation, int joint, float out[9]) {
    J3DTransformInfo t;
    static_cast<J3DAnmTransform*>(animation)->getTransform(static_cast<u16>(joint), &t);
    const float values[9] = {t.mScale.x, t.mScale.y, t.mScale.z, static_cast<f32>(t.mRotation.x), static_cast<f32>(t.mRotation.y),
                             static_cast<f32>(t.mRotation.z), t.mTranslate.x, t.mTranslate.y, t.mTranslate.z};
    __builtin_memcpy(out, values, sizeof values);
}
void b_read(void* a) {
    J3DAnmBase* const base = static_cast<J3DAnmBase*>(a);
    J3DTransformInfo place;
    J3DTextureSRTInfo move;
    GXColorS10 wide;
    GXColor color;
    u16 number;
    u8 seen;
    switch (base->getKind()) {
    case 8:
    case 9:
        for (u16 i = 0; i < static_cast<J3DAnmTransform*>(base)->field_0x1e; ++i) static_cast<J3DAnmTransform*>(base)->getTransform(i, &place);
        break;
    case 10:
    case 11:
        for (u16 i = 0; i < static_cast<J3DAnmColor*>(base)->getUpdateMaterialNum(); ++i) static_cast<J3DAnmColor*>(base)->getColor(i, &color);
        break;
    case 2:
        for (u16 i = 0; i < static_cast<J3DAnmTexPattern*>(base)->getUpdateMaterialNum(); ++i) static_cast<J3DAnmTexPattern*>(base)->getTexNo(i, &number);
        break;
    case 4:
        for (u16 i = 0; i < static_cast<J3DAnmTextureSRTKey*>(base)->getUpdateMaterialNum(); ++i) static_cast<J3DAnmTextureSRTKey*>(base)->getTransform(i, &move);
        break;
    case 5:
        for (u16 i = 0; i < static_cast<J3DAnmTevRegKey*>(base)->getCRegUpdateMaterialNum(); ++i) static_cast<J3DAnmTevRegKey*>(base)->getTevColorReg(i, &wide);
        for (u16 i = 0; i < static_cast<J3DAnmTevRegKey*>(base)->getKRegUpdateMaterialNum(); ++i) static_cast<J3DAnmTevRegKey*>(base)->getTevKonstReg(i, &color);
        break;
    case 12:
    case 13: {
        // J3D doesn't keep how many there are.
        const u16 count = *reinterpret_cast<const u16*>(opened + 0x20 + 0x0C);
        volatile f32 weight = 0;
        for (u16 i = 0; i < count; ++i) weight = static_cast<J3DAnmCluster*>(base)->getWeight(i);
        (void)weight;
        break;
    }
    case 14:
    case 15: {
        J3DAnmVtxColor* const own = static_cast<J3DAnmVtxColor*>(base);
        volatile u16 vertex = 0;
        for (u8 set = 0; set < 2; ++set)
            for (u16 i = 0; i < own->mAnmTableNum[set]; ++i) {
                own->getColor(set, i, &color);
                const J3DAnmVtxColorIndexData& to = own->mAnmVtxColorIndexData[set][i];
                const u16* const list = reinterpret_cast<const u16*>((reinterpret_cast<uintptr_t>(opened) & ~uintptr_t(0xFFFFFFFF)) | to.mpData);
                for (u16 n = 0; n < to.mNum; ++n) vertex = list[n];
            }
        (void)vertex;
        break;
    }
    case 6:
        for (u16 i = 0; i < static_cast<J3DAnmVisibilityFull*>(base)->mUpdateMaterialNum; ++i) static_cast<J3DAnmVisibilityFull*>(base)->getVisibility(i, &seen);
        break;
    }
}
void b_hide(void* model, void* animation) {
    for (u16 i = 0; i < of(model)->getModelData()->getShapeNum(); ++i) {
        u8 seen = 0;
        static_cast<J3DAnmVisibilityFull*>(animation)->getVisibility(i, &seen);
        if (seen) of(model)->mShapePacket[i].offFlag(0x10);
        else of(model)->mShapePacket[i].onFlag(0x10);
    }
}

int b_joint_count(void* data) { return data_of(data)->getJointNum(); }
int b_shape_count(void* data) { return data_of(data)->getShapeNum(); }
int b_material_count(void* data) { return data_of(data)->getMaterialNum(); }
int b_joint_type(void* data, int joint) { return data_of(data)->getJointNodePointer(static_cast<u16>(joint))->getMtxType(); }
unsigned b_list_bytes(void* data) {
    unsigned bytes = 0;
    for (u16 i = 0; i < data_of(data)->getMaterialNum(); ++i)
        bytes += static_cast<unsigned>(data_of(data)->getMaterialNodePointer(i)->getSharedDisplayListObj()->mMaxSize);
    return bytes;
}

#define SIZE(name) {#name, sizeof(name)}
const BridgeSize b_sizes[] = {SIZE(J3DMaterialInitData), SIZE(J3DIndInitData), SIZE(J3DJointInitData), SIZE(J3DMaterialBlock), SIZE(J3DJointBlock),
                              SIZE(J3DTexMtxInfo), SIZE(J3DFogInfo), SIZE(ResTIMG), SIZE(J3DAnmTransformKeyData), SIZE(J3DAnmTextureSRTKeyData),
                              SIZE(J3DAnmTevRegKeyData), SIZE(J3DAnmColorKeyData), SIZE(J3DAnmTexPatternFullData),
                              SIZE(J3DAnmVisibilityFullData), {nullptr, 0}};

// --- stand-ins ---

void DCFlushRange(void*, u32) {}
void DCStoreRange(void*, u32) {}
void DCStoreRangeNoSync(void*, u32) {}
void DCInvalidateRange(void*, u32) {}
void PPCSync() {}
BOOL OSDisableInterrupts() { return TRUE; }
BOOL OSEnableInterrupts() { return TRUE; }
BOOL OSRestoreInterrupts(BOOL) { return TRUE; }
s32 OSDisableScheduler() { return 0; }
s32 OSEnableScheduler() { return 0; }
}  // extern "C"

void* operator new(__SIZE_TYPE__ size) { return b_take(size, 16); }
void* operator new[](__SIZE_TYPE__ size) { return b_take(size, 16); }
void* operator new(__SIZE_TYPE__ size, int align) { return b_take(size, static_cast<unsigned>(align < 0 ? -align : align)); }
void* operator new[](__SIZE_TYPE__ size, int align) { return b_take(size, static_cast<unsigned>(align < 0 ? -align : align)); }
void operator delete(void* memory) noexcept { b_give(memory); }
void operator delete[](void* memory) noexcept { b_give(memory); }

// Overwrite.cpp's
void J3DShapeMtx::loadMtxIndx_PNGP(int slot, u16 index) const {
    J3DFifoLoadIndx(0x20, index, 0xB000 | static_cast<u16>(slot * 12));
    J3DFifoLoadNrmMtxIndx3x3(index, slot * 3);
    ShapePacketUserData* pData = MR::getJ3DShapePacketUserData(j3dSys.getShapePacket());
    if (pData != nullptr) pData->loadTexMtx(j3dSys.getShapePacket()->getShape()->getMaterial(), slot, index);
}

bool ActorLightCtrl::isSameLight(const ActorLightCtrl*) const { return true; }
void ActorLightCtrl::loadLight() const {}

J3DModel* ModelManager::getJ3DModel() const { return reinterpret_cast<J3DModel*>(const_cast<ModelManager*>(this)); }
alignas(JKRHeap) static u8 heap[sizeof(JKRHeap)];
JKRHeap* JKRHeap::sCurrentHeap = reinterpret_cast<JKRHeap*>(heap);
s32 JKRHeap::getTotalFreeSize() { return 0; }

namespace MR {
void copyMemory(void* to, const void* from, u32 size) { __builtin_memcpy(to, from, size); }
ActorLightCtrl* getLightCtrl(const LiveActor*) { return nullptr; }
const TPos3f& getCameraInvViewMtx() { return reinterpret_cast<const TPos3f&>(inverse_view); }
ProhibitSchedulerAndInterrupts::ProhibitSchedulerAndInterrupts(bool) {}
ProhibitSchedulerAndInterrupts::~ProhibitSchedulerAndInterrupts() {}
}  // namespace MR

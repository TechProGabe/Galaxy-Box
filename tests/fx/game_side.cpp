// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's own effects, and stand-ins for the few functions they call from the rest of the game.
// Compiled with the game's flags.
#include <Game/NameObj/NameObjAdaptor.hpp>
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
#include <Game/Util/ObjUtil.hpp>
#include <Game/Util/PlayerUtil.hpp>
#include <Game/Util/ScreenUtil.hpp>
#include <JSystem/J2DGraph/J2DManage.hpp>
#include <JSystem/J2DGraph/J2DOrthoGraph.hpp>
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

// --- stand-ins ---
void DCFlushRange(void*, u32) {}
void DCStoreRangeNoSync(void*, u32) {}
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
void loadProjectionMtx() {}
void loadViewMtx() {}
}  // namespace MR

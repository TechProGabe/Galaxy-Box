// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's own classes that copy the screen, and stand-ins for the few functions they call from the rest of the game.
// Compiled with the game's flags.
#include <Game/NameObj/NameObjAdaptor.hpp>
#include <Game/Scene/SceneObjHolder.hpp>
#include <Game/Screen/BloomEffect.hpp>
#include <Game/Screen/BloomEffectSimple.hpp>
#include <Game/Screen/CaptureScreenDirector.hpp>
#include <Game/Screen/FullScreenBlur.hpp>
#include <Game/Screen/ImageEffectResource.hpp>
#include <Game/Screen/ScreenAlphaCapture.hpp>
#include <Game/Screen/ScreenBlurEffect.hpp>
#include <Game/Screen/ScreenPreserver.hpp>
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
unsigned bytes;
void* take(__SIZE_TYPE__ size) {
    bytes += static_cast<unsigned>(size);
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

CaptureScreenDirector* director;
ScreenPreserver* preserver;
BloomEffectSimple* bloom;
BloomEffect* big_bloom;
ScreenBlurEffect* screen_blur;
ScreenAlphaCapture* alpha;
ImageEffectResource* resource;
JUTTexture *blur_texture, *water;

template <class T> T* visible(T* effect) {
    effect->mIsActive = true;
    for (int i = 0; i < 20; ++i) effect->calcAnim();
    return effect;
}
}  // namespace

JUTVideo* JUTVideo::sManager = reinterpret_cast<JUTVideo*>(&video);

extern "C" {

unsigned g_scene() {
    mode = GXNtsc480Int;
    mode.fbWidth = 640, mode.efbHeight = 456;
    bytes = 0;
    director = new CaptureScreenDirector();
    preserver = new ScreenPreserver();
    resource = new ImageEffectResource();
    alpha = new ScreenAlphaCapture("alpha");
    alpha->createScreenAlpha(0, 1.0f);
    bloom = visible(new BloomEffectSimple());
    big_bloom = visible(new BloomEffect("bloom"));
    screen_blur = visible(new ScreenBlurEffect("blur"));
    blur_texture = new JUTTexture(0x80, 0x40, GX_TF_RGB565);
    water = new JUTTexture(640, 456, GX_TF_RGB565, true);
    return bytes;
}
void g_capture(const char* timing) { director->captureIfAllow(timing); }
void g_pause(int on) { on ? preserver->activate() : preserver->deactivate(); }
void g_pause_capture() { preserver->captureIfAllow(); }
void g_pause_draw() { preserver->draw(); }
void g_blur(float a, float b, u8 now, u8 old) { MR::drawFullScreenBlur(a, b, now, old); }
void g_bloom(float intensity) { bloom->mIntensity = intensity, bloom->draw(); }
void g_big_bloom_before() { big_bloom->preDraw(); }
void g_big_bloom_after() { big_bloom->postDraw(); }
void g_screen_blur() { screen_blur->draw(); }
void g_silhouette() { MR::fillSilhouetteColor(); }
void g_water() {
    water->capture(0, 0, GX_TF_RGB565, false, 0);
    gxb_copy_done(water->mImage);
}
const void* g_image(const char* name) {
    switch (*name) {
    case 's': return director->getTexImage();
    case 'b': return blur_texture->mImage;
    }
    return alpha->getTexture(0)->mImage;
}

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
JUTTexture* getFullScreenBlurTexture() { return blur_texture; }
// ScreenUtil.cpp's, for 4:3
s32 getScreenWidth() { return 608; }
s32 getFrameBufferWidth() { return 640; }
bool isScreen16Per9() { return false; }
void startToCaptureScreen(const char* name) { director->requestCaptureTiming(name); }
void endToCaptureScreen(const char* name) { director->invalidateCaptureTiming(name); }
void captureScreenIfAllow(const char* name) { director->captureIfAllow(name); }
const ResTIMG* getScreenResTIMG() { return director->getResTIMG(); }
// CameraUtil.cpp's
f32 getFovy() { return 45.0f; }
f32 getAspect() { return 4.0f / 3; }
f32 getNearZ() { return 100.0f; }
f32 getFarZ() { return 500000.0f; }
void loadProjectionMtx() {}
void loadViewMtx() {}
}  // namespace MR

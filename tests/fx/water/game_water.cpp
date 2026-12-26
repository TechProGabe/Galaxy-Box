// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's own water, and stand-ins for the few functions it needs from the rest of the game. Compiled with the game's flags, once
// with Petari's sources as they are and once with our patches. run.py makes everything that isn't here stop the test.
#include <Game/LiveActor/LiveActor.hpp>
#include <Game/LiveActor/Nerve.hpp>
#include <Game/Map/OceanBowl.hpp>
#include <Game/Map/OceanBowlBloomDrawer.hpp>
#include <Game/Map/OceanRing.hpp>
#include <Game/Map/OceanRingBloomDrawer.hpp>
#include <Game/Map/OceanRingDrawer.hpp>
#include <Game/Map/OceanRingPipe.hpp>
#include <Game/Map/OceanRingPipeInside.hpp>
#include <Game/Map/OceanRingPipeOutside.hpp>
#include <Game/Map/OceanSphere.hpp>
#include <Game/Map/WaterAreaHolder.hpp>
#include <Game/Map/WaterInfo.hpp>
#include <Game/Map/WaterPlant.hpp>
#include <Game/Map/WaterPoint.hpp>
#include <Game/Map/WaterRoad.hpp>
#include <Game/Map/WhirlPoolAccelerator.hpp>
#include <Game/MapObj/WhirlPool.hpp>
#include <Game/Player/MarineSnow.hpp>
#include <Game/Scene/SceneObjHolder.hpp>
#include <Game/Screen/CaptureScreenDirector.hpp>
#include <Game/Screen/WaterCameraFilter.hpp>
#include <Game/Util.hpp>
#include <JSystem/J3DGraphBase/J3DSys.hpp>
#include <JSystem/JKernel/JKRHeap.hpp>
#include <JSystem/JUtility/JUTPalette.hpp>
#include <JSystem/JUtility/JUTTexture.hpp>
#include <JSystem/JUtility/JUTVideo.hpp>
#include <revolution/gx.h>
#include <revolution/mtx.h>

#include "bridge.h"

extern "C" {
void* aligned_alloc(__SIZE_TYPE__, __SIZE_TYPE__);
void free(void*);
extern GXRenderModeObj GXNtsc480Int;
double cos(double);
double sin(double);
}
namespace {
void* take(__SIZE_TYPE__ size) {
    void* const p = aligned_alloc(64, (size + 63) & ~static_cast<__SIZE_TYPE__>(63));
    __builtin_memset(p, 0, size);
    return p;
}
}  // namespace
void* operator new(__SIZE_TYPE__ size) { return take(size); }
void* operator new[](__SIZE_TYPE__ size) { return take(size); }
void* operator new(__SIZE_TYPE__ size, int) { return take(size); }
void* operator new[](__SIZE_TYPE__ size, int) { return w_gpu_memory(size); }  // aligned: what the GPU may read
void* operator new(__SIZE_TYPE__ size, JKRHeap*, int) { return take(size); }
void* operator new[](__SIZE_TYPE__ size, JKRHeap*, int) { return take(size); }
void operator delete(void* memory) noexcept { free(memory); }
void operator delete[](void* memory) noexcept { free(memory); }

WaterScene w_scene;
const void* (*w_texture)(const char*);

namespace {
GXRenderModeObj mode;
struct Video {  // JUTVideo's first members
    void* table;
    GXRenderModeObj* mode;
    u8 rest[512];
} video = {nullptr, &mode, {}};
TVec3f mario, camera;
int making;
WaterInfo in_what;
OceanBowl* bowl;
OceanSphere* sphere;
OceanRing* ring;
WaterRoad* road;
WhirlPool* whirl;
WhirlPoolAccelerator* funnel;
WaterPlant* plant;
WaterPlantDrawInit* plants;
MarineSnow* snow;
WaterCameraFilter* filter;
CaptureScreenDirector* director;
const Nerve* nerve;

const JMapInfoIter& nothing() {
    alignas(16) static char bytes[sizeof(JMapInfoIter)];
    return *reinterpret_cast<JMapInfoIter*>(bytes);
}

// --- the rail ---
struct Rail {
    float at, x, y, z, radius, part, wave;
    TVec3f pos, dir;
} rail;
float length() { return rail.radius * rail.part * 6.2831853f; }
void where(float coord, TVec3f* pos, TVec3f* dir) {
    const double a = coord / rail.radius;
    if (pos) pos->set(rail.x + rail.radius * static_cast<f32>(cos(a)), rail.y + rail.wave * static_cast<f32>(sin(a * 3)), rail.z + rail.radius * static_cast<f32>(sin(a)));
    if (dir) {
        dir->set(-static_cast<f32>(sin(a)), rail.wave * 3 / rail.radius * static_cast<f32>(cos(a * 3)), static_cast<f32>(cos(a)));
        const f32 l = __builtin_sqrtf(dir->x * dir->x + dir->y * dir->y + dir->z * dir->z);
        dir->x /= l, dir->y /= l, dir->z /= l;
    }
}
}  // namespace

JUTVideo* JUTVideo::sManager = reinterpret_cast<JUTVideo*>(&video);
JKRHeap* JKRHeap::sCurrentHeap;

extern "C" {
void w_make(int kind) {
    mode = GXNtsc480Int;
    mode.fbWidth = 640, mode.efbHeight = 456;
    mario.set(w_scene.mario[0], w_scene.mario[1], w_scene.mario[2]);
    Mtx back;
    PSMTXInverse(w_scene.view, back);
    camera.set(back[0][3], back[1][3], back[2][3]);
    in_what.clear();
    making = kind;
    nerve = nullptr;
    rail = {0, w_scene.at[0], w_scene.at[1], w_scene.at[2], w_scene.rail_radius, w_scene.rail_part, w_scene.rail_wave, TVec3f(), TVec3f()};
    where(0.0f, &rail.pos, &rail.dir);
    switch (kind) {
    case W_BOWL: bowl = new OceanBowl("bowl"), bowl->init(nothing()), in_what.mOceanBowl = bowl; break;
    case W_SPHERE:
    case W_TEAR: sphere = new OceanSphere("sphere"), sphere->init(nothing()), in_what.mOceanSphere = sphere; break;
    case W_RING:
    case W_PIPE:
        ring = new OceanRing("ring"), ring->init(nothing()), in_what.mOceanRing = ring;
        ring->mNearestPos.set(mario);
        break;
    case W_ROAD: road = new WaterRoad("road"), road->init(nothing()); break;
    case W_WHIRL: whirl = new WhirlPool("whirl"), whirl->init(nothing()); break;
    case W_FUNNEL: funnel = new WhirlPoolAccelerator("funnel"), funnel->init(nothing()); break;
    case W_PLANT:
        plants = new WaterPlantDrawInit(), plant = new WaterPlant("plant");
        plant->init(nothing()), plant->initAfterPlacement();
        break;
    case W_SNOW: snow = new MarineSnow(), snow->mFadeStep = 60; break;
    case W_FILTER: filter = new WaterCameraFilter(), filter->init(nothing()); break;
    }
}
void w_step(int kind) {
    switch (kind) {
    case W_BOWL: bowl->movement(); break;
    case W_SPHERE:
    case W_TEAR: sphere->control(); break;
    case W_RING:
        for (int i = 0; i < ring->mWaterPointNum; i++) ring->mWaterPoints[i]->mAlpha = static_cast<u8>(i % 15 == 0 || i % 15 == 14 ? 55 : 255);   // the shore
        ring->mWaveTheta0 += -0.04f, ring->mWaveTheta1 += -0.05f;    // the middle of OceanRing::movement
        ring->updatePointsInLine(0, ring->mSegCount < 40 ? ring->mSegCount - 1 : 40, 3, 3);
        ring->mRingDrawer->update();
        break;
    case W_PIPE:
        ring->mOceanRingPipe->mPipeOutside->movement();
        ring->mOceanRingPipe->_90 = w_scene.in_water;
        if (w_scene.in_water) ring->mOceanRingPipe->mPipeInside->movement();
        break;
    case W_ROAD: road->mTexUV0.x += 0.002f, road->mTexUV1.y += 0.005f, road->mTexUV2.y += 0.005f; break;
    case W_WHIRL: whirl->movement(); break;
    case W_FUNNEL: funnel->movement(); break;
    case W_PLANT: plants->movement(); break;
    case W_FILTER:
        filter->control();
        if (nerve) nerve->execute(filter->mSpine);
        break;
    }
}
void w_draw(int kind) {
    switch (kind) {
    case W_BOWL: bowl->draw(); break;
    case W_SPHERE:
    case W_TEAR: sphere->draw(); break;
    case W_RING: ring->draw(); break;
    case W_PIPE: ring->mOceanRingPipe->mPipeOutside->draw(), ring->mOceanRingPipe->mPipeInside->draw(); break;
    case W_ROAD: road->draw(); break;
    case W_WHIRL: whirl->draw(); break;
    case W_FUNNEL: funnel->draw(); break;
    case W_PLANT: plants->initDraw(), plant->draw(); break;
    case W_SNOW: snow->draw(mario, TVec3f(0.0f, 1.0f, 0.0f), 1e6f); break;
    case W_FILTER: filter->draw(); break;
    }
}
void w_bloom(int kind) { kind == W_BOWL ? bowl->mBloomDrawer->draw() : ring->mBloomDrawer->draw(); }
void w_capture() {
    mode = GXNtsc480Int;
    mode.fbWidth = 640, mode.efbHeight = 456;
    if (!director) director = new CaptureScreenDirector();
    director->capture();
}
const void* w_captured() { return director->getTexImage(); }
void w_grow(float part) { MR::setRailCoord(road, part * length()), nerve = part < 1 ? reinterpret_cast<const Nerve*>(&rail) : nullptr; }
void w_far(int far) {
    if (ring) ring->mIsClipped = far;
    if (far) mario.set(1e6f, 0.0f, 0.0f);
}

void PSMTXRotRad(Mtx m, char axis, f32 radians) { PSMTXRotTrig(m, axis, __builtin_sinf(radians), __builtin_cosf(radians)); }  // Overwrite.cpp
void DCFlushRange(void*, u32) {}
void DCStoreRange(void*, u32) {}
void DCInvalidateRange(void*, u32) {}
}  // extern "C"

// --- the rest of the game ---
void Nerve::executeOnEnd(Spine*) const {}
NameObj::NameObj(const char* name) : mName(name), mFlag(0), mExecutorIdx(-1) {}
NameObj::~NameObj() {}
void NameObj::init(const JMapInfoIter&) {}
void NameObj::initAfterPlacement() {}
void NameObj::movement() {}
void NameObj::draw() const {}
void NameObj::calcAnim() {}
void NameObj::calcViewAndEntry() {}
void NameObj::initWithoutIter() { init(nothing()); }
LiveActorFlag::LiveActorFlag() { __builtin_memset(this, 0, sizeof *this); }
LiveActor::LiveActor(const char* name) : NameObj(name), mPosition(0.0f, 0.0f, 0.0f), mRotation(0.0f, 0.0f, 0.0f), mScale(1.0f, 1.0f, 1.0f) {}
void LiveActor::init(const JMapInfoIter&) {}
void LiveActor::movement() {}
void LiveActor::calcAnim() {}
void LiveActor::calcViewAndEntry() {}
void LiveActor::appear() {}
void LiveActor::makeActorAppeared() {}
void LiveActor::kill() {}
void LiveActor::makeActorDead() {}
bool LiveActor::receiveMessage(u32, HitSensor*, HitSensor*) { return false; }
MtxPtr LiveActor::getBaseMtx() const { return nullptr; }
MtxPtr LiveActor::getTakingMtx() const { return nullptr; }
void LiveActor::startClipped() {}
void LiveActor::endClipped() {}
void LiveActor::calcAndSetBaseMtx() {}
void LiveActor::attackSensor(HitSensor*, HitSensor*) {}
bool LiveActor::receiveMsgApart(HitSensor*, HitSensor*) { return false; }
void LiveActor::initRailRider(const JMapInfoIter&) { rail.at = 0, where(0.0f, &rail.pos, &rail.dir); }
void LiveActor::initHitSensor(int) {}
void LiveActor::initEffectKeeper(int, const char*, bool) {}
void LiveActor::initSound(int, bool) {}
void LiveActor::initNerve(const Nerve* n) {
    void** const spine = static_cast<void**>(take(64));  // its first member is the actor
    *spine = this, mSpine = reinterpret_cast<Spine*>(spine), nerve = n;
}
void LiveActor::setNerve(const Nerve* n) { nerve = n; }
// The road's demo is the one that is asked for first
bool LiveActor::isNerve(const Nerve* n) const {
    static int asked;
    if (nerve != reinterpret_cast<const Nerve*>(&rail)) return n == nerve;
    return ++asked % 2 == 0;                           // draw() asks for the start of the demo, then for its growing
}

void JUTPalette::storeTLUT(_GXTlut, ResTLUT*) {}
void JUTPalette::storeTLUT(_GXTlut, _GXTlutFmt, JUTTransparency, u16, void*) {}
bool JUTPalette::load() { return false; }
void J3DSys::setTexCacheRegion(GXTexCacheSize) {}
JUtility::TColor& JUtility::TColor::operator=(const TColor& other) { __builtin_memcpy(this, &other, sizeof other); return *this; }

void WaterAreaFunction::entryOceanBowl(OceanBowl*) {}
void WaterAreaFunction::entryOceanRing(OceanRing*) {}
void WaterAreaFunction::entryOceanSphere(OceanSphere*) {}
void WaterAreaFunction::entryWhirlPool(WhirlPool*) {}
void WaterAreaFunction::entryWhirlPoolAccelerator(WhirlPoolAccelerator*) {}
f32 WaterAreaFunction::getCameraWaterDepth() { return w_scene.depth; }
WaterInfo* WaterAreaFunction::getCameraWaterInfo() {
    static WaterInfo none;
    none.clear();
    return w_scene.in_water ? &in_what : &none;
}
NameObj* SceneObjHolder::getObj(int) const { return plants; }

namespace MR {
SceneObjHolder* getSceneObjHolder() {
    alignas(16) static char bytes[sizeof(SceneObjHolder)];
    return reinterpret_cast<SceneObjHolder*>(bytes);
}
void connectToScene(NameObj*, int, int, int, int) {}
void connectToScene(LiveActor*, int, int, int, int) {}
void connectToSceneMapObjMovement(NameObj*) {}
void registerPreDrawFunction(const FunctorBase&, int) {}
NameObj* createSceneObj(int) { return nullptr; }
void initDefaultPos(LiveActor* a, const JMapInfoIter&) {
    a->mPosition.set(w_scene.at[0], w_scene.at[1], w_scene.at[2]);
    a->mScale.set(w_scene.scale[0], w_scene.scale[1], w_scene.scale[2]);
}
void calcActorAxis(TVec3f* x, TVec3f* y, TVec3f* z, const LiveActor*) { x->set(1.0f, 0.0f, 0.0f), y->set(0.0f, 1.0f, 0.0f), z->set(0.0f, 0.0f, 1.0f); }
void calcActorAxisX(TVec3f* x, const LiveActor*) { x->set(1.0f, 0.0f, 0.0f); }
void calcActorAxisY(TVec3f* y, const LiveActor*) { y->set(0.0f, 1.0f, 0.0f); }
void makeMtxTR(MtxPtr m, const LiveActor* a) { PSMTXTrans(m, a->mPosition.x, a->mPosition.y, a->mPosition.z); }
const ResTIMG* loadTexFromArc(const char* arc) { return static_cast<const ResTIMG*>(w_texture(arc)); }
const ResTIMG* loadTexFromArc(const char*, const char* name) { return static_cast<const ResTIMG*>(w_texture(name)); }
void invalidateClipping(LiveActor*) {}
void validateClipping(LiveActor*) {}
void setClippingTypeSphere(LiveActor*, f32) {}
void setClippingTypeSphere(LiveActor*, f32, const TVec3f*) {}
void setClippingFarMax(LiveActor*) {}
bool isEqualStageName(const char* name) { return w_scene.teardrop && name[0] == 'T'; }
bool tryRegisterDemoCast(LiveActor*, const JMapInfoIter&) { return false; }
void registerDemoSimpleCastAll(LiveActor*) {}
bool initMultiActorCamera(const LiveActor*, const JMapInfoIter&, ActorCameraInfo**, const char*) { return false; }
bool useStageSwitchWriteA(LiveActor*, const JMapInfoIter&) { return false; }
HitSensor* addHitSensorCallbackBinder(LiveActor*, const char*, u16, f32) { return nullptr; }
void setEffectHostMtx(LiveActor*, const char*, MtxPtr) {}
JAISoundHandle* startLevelSound(const LiveActor*, const char*, s32, s32, s32) { return nullptr; }
JKRHeap* getCurrentHeap() { return nullptr; }
bool getJMapInfoArg0NoInit(const JMapInfoIter&, s32* v) { return *v = making == W_PLANT ? 40 : 0, false; }
bool getJMapInfoArg1NoInit(const JMapInfoIter&, s32*) { return false; }
bool getJMapInfoArg1NoInit(const JMapInfoIter&, f32* v) { return *v = making == W_PLANT ? 800.0f : *v, false; }
bool getJMapInfoArg3NoInit(const JMapInfoIter&, s32* v) { return *v = 0, false; }
bool isValidDraw(const LiveActor*) { return true; }
bool isValidMovement(const LiveActor*) { return true; }
bool isDead(const LiveActor*) { return false; }
bool isName(const NameObj*, const char*) { return false; }
bool isDemoActive() { return true; }                    // the filter is there at once
bool isStartPosCameraEnd() { return true; }
bool isCorePadSwing(s32) { return false; }
bool calcMapGround(const TVec3f& from, TVec3f* to, f32) { return to->set(from.x, w_scene.at[1], from.z), true; }
TVec3f* getPlayerPos() { return &mario; }
TVec3f* getPlayerCenterPos() { return &mario; }
f32 calcDistanceToPlayer(const LiveActor* a) { return a->mPosition.distance(mario); }
f32 calcDistanceToPlayer(const TVec3f& p) { return p.distance(mario); }
f32 getRandom() {
    static u32 seed = 7;
    seed = seed * 1103515245 + 12345;
    return static_cast<f32>(seed >> 16 & 0x7FFF) / 32768.0f;
}
f32 getRandom(f32 lo, f32 hi) { return lo + (hi - lo) * getRandom(); }
CurrentHeapRestorer::CurrentHeapRestorer(JKRHeap*) : _0(nullptr) {}
CurrentHeapRestorer::~CurrentHeapRestorer() {}
JKRExpHeap* getStationedHeapGDDR3() { return nullptr; }
JKRSolidHeap* getSceneHeapGDDR3() { return nullptr; }
ProhibitSchedulerAndInterrupts::ProhibitSchedulerAndInterrupts(bool) {}
ProhibitSchedulerAndInterrupts::~ProhibitSchedulerAndInterrupts() {}
// the screen and the camera
s32 getScreenWidth() { return w_scene.wide ? 832 : 608; }
s32 getFrameBufferWidth() { return 640; }
bool isScreen16Per9() { return w_scene.wide; }
const ResTIMG* getScreenResTIMG() { return director->getResTIMG(); }
bool isCameraInWater() { return w_scene.in_water; }
const TPos3f& getCameraViewMtx() { return *reinterpret_cast<const TPos3f*>(w_scene.view); }
const TVec3f getCamPos() { return camera; }
TVec3f getCamZdir() { return TVec3f(-w_scene.view[2][0], -w_scene.view[2][1], -w_scene.view[2][2]); }
TVec3f getCamYdir() { return TVec3f(w_scene.view[1][0], w_scene.view[1][1], w_scene.view[1][2]); }
f32 getFovy() { return 45.0f; }
f32 getAspect() { return w_scene.wide ? 16.0f / 9 : 4.0f / 3; }
f32 getNearZ() { return 100.0f; }
f32 getFarZ() { return 500000.0f; }
const TProj3f& getCameraProjectionMtx() {
    static TProj3f m;
    const f32 n = getNearZ(), f = getFarZ(), tall = 2.4142136f;
    const f32 v[4][4] = {{tall / getAspect(), 0, 0, 0}, {0, tall, 0, 0}, {0, 0, -n / (f - n), -n * f / (f - n)}, {0, 0, -1, 0}};
    __builtin_memcpy(&m, v, sizeof v);
    return m;
}
void loadProjectionMtx() { GXSetProjection(getCameraProjectionMtx().mMtx, GX_PERSPECTIVE); }
void loadViewMtx() { GXLoadPosMtxImm(w_scene.view, GX_PNMTX0), GXSetCurrentMtx(GX_PNMTX0); }
bool calcNormalizedScreenPosition(TVec3f* to, const TVec3f& p) {
    TVec3f v;
    PSMTXMultVec(w_scene.view, &p, &v);
    const f32 w = -v.z;
    to->set(v.x * 2.4142136f / getAspect() / w, v.y * 2.4142136f / w, 0.0f);
    return true;
}
bool calcScreenPosition(TVec2f* to, const TVec3f& p) {
    TVec3f n;
    calcNormalizedScreenPosition(&n, p);
    to->set((n.x + 1) / 2 * getScreenWidth(), (1 - n.y) / 2 * getScreenHeight());
    return true;
}
// the rail
f32 getRailTotalLength(const LiveActor*) { return length(); }
f32 getRailCoord(const LiveActor*) { return rail.at; }
void setRailCoord(LiveActor*, f32 to) { rail.at = to, where(to, &rail.pos, &rail.dir); }
void moveCoord(LiveActor* a, f32 by) { setRailCoord(a, __builtin_fminf(rail.at + by, isLoopRail(a) ? 1e9f : length())); }
void moveCoordToStartPos(LiveActor* a) { setRailCoord(a, 0.0f); }
void moveCoordToEndPos(LiveActor* a) { setRailCoord(a, length()); }
bool isRailReachedGoal(const LiveActor*) { return rail.at >= length() - 0.01f; }
const TVec3f& getRailPos(const LiveActor*) { return rail.pos; }
const TVec3f& getRailDirection(const LiveActor*) { return rail.dir; }
bool isLoopRail(const LiveActor*) { return rail.part == 1; }
void calcRailPosAtCoord(TVec3f* to, const LiveActor*, f32 at) { where(at, to, nullptr); }
void calcDistanceToCurrentAndNextRailPoint(const LiveActor*, f32* a, f32* b) { *a = 100.0f, *b = 200.0f; }
void calcRailDirectionAtCoord(TVec3f* to, const LiveActor*, f32 at) { where(at, nullptr, to); }
void calcRailPosAndDirectionAtCoord(TVec3f* pos, TVec3f* dir, const LiveActor*, f32 at) { where(at, pos, dir); }
f32 getRailCoordSpeed(const LiveActor*) { return 0.0f; }
void setRailCoordSpeed(LiveActor*, f32) {}
s32 getRailPointNum(const LiveActor*) { return 4; }
bool getRailPointArg1NoInit(const LiveActor*, s32, f32*) { return false; }
bool getCurrentRailPointArg0NoInit(const LiveActor*, f32*) { return false; }
bool getCurrentRailPointArg1NoInit(const LiveActor*, f32*) { return false; }
bool getNextRailPointArg0NoInit(const LiveActor*, f32*) { return false; }
bool getNextRailPointArg1NoInit(const LiveActor*, f32*) { return false; }
bool calcGravityVector(const NameObj*, const TVec3f&, TVec3f* to, GravityInfo*, u32) { return to->set(0.0f, -1.0f, 0.0f), true; }
void calcBoundingBox(const LiveActor*, TBox3f* box, f32) { box->i.set(-1e5f, -1e5f, -1e5f), box->f.set(1e5f, 1e5f, 1e5f); }
}  // namespace MR

// SPDX-License-Identifier: GPL-3.0-or-later
//
// Opens, moves and draws particle files through the game's own JParticle classes, in the order that EffectSystem and the two
// executors do it, and stands in for the few functions that need the rest of the game. Compiled with the game's flags.
#include <Game/Util/MathUtil.hpp>
#include <JSystem/JKernel/JKRFileLoader.hpp>
#include <JSystem/JKernel/JKRHeap.hpp>
#include <JSystem/JParticle/JPABaseShape.hpp>
#include <JSystem/JParticle/JPAChildShape.hpp>
#include <JSystem/JParticle/JPADrawInfo.hpp>
#include <JSystem/JParticle/JPADynamicsBlock.hpp>
#include <JSystem/JParticle/JPAEmitter.hpp>
#include <JSystem/JParticle/JPAEmitterManager.hpp>
#include <JSystem/JParticle/JPAExTexShape.hpp>
#include <JSystem/JParticle/JPAExtraShape.hpp>
#include <JSystem/JParticle/JPAFieldBlock.hpp>
#include <JSystem/JParticle/JPAParticle.hpp>
#include <JSystem/JParticle/JPAResourceManager.hpp>
#include <JSystem/JParticle/JPATexture.hpp>
#include <JSystem/JUtility/JUTPalette.hpp>
#include <revolution/os.h>

#include "bridge.h"

extern "C" {
int vsnprintf(char*, __SIZE_TYPE__, const char*, __builtin_va_list);
void (*b_stop)(const char* message);
void* malloc(__SIZE_TYPE__);
void free(void*);
unsigned long b_taken;

__attribute__((noreturn)) void gxb_fatal(const char* format, ...) {
    static char text[512];
    __builtin_va_list args;
    __builtin_va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    __builtin_va_end(args);
    b_stop(text);
    __builtin_trap();
}
void OSLockMutex(OSMutex*) {}
void OSUnlockMutex(OSMutex*) {}
}

// --- archives ---
JSUList<JKRFileLoader> JKRFileLoader::sVolumeList;
OSMutex JKRFileLoader::sVolumeListMutex;
JKRDisposer::JKRDisposer() : mLink(this) {}
JKRDisposer::~JKRDisposer() {}
JKRFileLoader::JKRFileLoader() : mLoaderLink(this) {}
JKRFileLoader::~JKRFileLoader() {}
void JKRFileLoader::unmount() {}

namespace {
struct Volume : JKRFileLoader {
    const void* file = nullptr;
    unsigned size = 0;
    bool becomeCurrent(const char*) override { return false; }
    void* getResource(const char*) override { return nullptr; }
    void* getResource(unsigned long, const char*) override { return nullptr; }
    u32 readResource(void*, unsigned long, const char*) override { return 0; }
    u32 readResource(void*, unsigned long, unsigned long, const char*) override { return 0; }
    void removeResourceAll() override {}
    bool removeResource(void*) override { return false; }
    bool detachResource(void*) override { return false; }
    s32 getResSize(const void* p) const override { return p == file && size ? static_cast<s32>(size) : -1; }
    s32 countFile(const char*) const override { return 0; }
    JKRArcFinder* getFirstFile(const char*) const override { return nullptr; }
};
JPAEmitterManager* of(void* manager) { return static_cast<JPAEmitterManager*>(manager); }
JPABaseEmitter* emitter_of(void* emitter) { return static_cast<JPABaseEmitter*>(emitter); }
}  // namespace

extern "C" {

void b_archive(const void* file, unsigned size) {
    static Volume none, volume;
    if (!JKRFileLoader::sVolumeList.getFirst()) {
        JKRFileLoader::sVolumeList.append(&none.mLoaderLink);
        JKRFileLoader::sVolumeList.append(&volume.mLoaderLink);
    }
    volume.file = file, volume.size = size;
}
void* b_open(const void* jpc, int particles, int emitters) {
    JPAResourceManager* const file = new JPAResourceManager(jpc, nullptr);
    JPAEmitterManager* const manager = new JPAEmitterManager(particles, emitters, nullptr, 9, 1);
    manager->entryResourceManager(file, 0);
    return manager;
}
void* b_emit(void* manager, int effect, const float at[3], int group) {
    return of(manager)->createSimpleEmitterID(JGeometry::TVec3<f32>(at[0], at[1], at[2]), effect, group, 0, nullptr, nullptr);
}
void b_change(void* emitter, const BridgeEmitter* to) {
    JPABaseEmitter* const e = emitter_of(emitter);
    __builtin_memcpy(e->mGlobalRot, to->turn, sizeof(Mtx));
    e->mGlobalScl.set(to->size[0], to->size[1], to->size[2]);
    e->mGlobalPScl.set(to->particle[0], to->particle[1]);
    __builtin_memcpy(&e->mGlobalPrmClr, to->first, 4), __builtin_memcpy(&e->mGlobalEnvClr, to->second, 4);
    e->setDrawTimes(to->times);
}
void b_stop_emitting(void* emitter) { emitter_of(emitter)->stopCreateParticle(); }
void b_step(void* manager, int group) { of(manager)->calc(group); }
void b_draw(void* manager, const float eye[3][4], const float light[3][4], int group) {
    JPADrawInfo info(eye);
    info.setPrjMtx(light);
    of(manager)->draw(&info, group);
}
int b_particles(void* manager) { return static_cast<int>(of(manager)->ptclNum) - static_cast<int>(of(manager)->mPtclPool.getNum()); }
void b_hide(void* emitter, int every) {
    int i = 0;
    JPAList<JPABaseParticle>* const lists[2] = {&emitter_of(emitter)->mAlivePtclBase, &emitter_of(emitter)->mAlivePtclChld};
    for (auto* list : lists)
        for (JPANode<JPABaseParticle>* n = list->getFirst(); n; n = n->getNext())
            if (++i % every == 0) n->getObject()->setInvisibleParticleFlag();
}

// Files' structs hold no pointers, so they are the console's here too.
const BridgeSize b_sizes[] = {{"JPABaseShapeData", sizeof(JPABaseShapeData), 0x34},     {"JPAExtraShapeData", sizeof(JPAExtraShapeData), 0x60},
                              {"JPAChildShapeData", sizeof(JPAChildShapeData), 0x48},   {"JPAExTexShapeData", sizeof(JPAExTexShapeData), 0x28},
                              {"JPADynamicsBlockData", sizeof(JPADynamicsBlockData), 0x7C}, {"JPAFieldBlockData", sizeof(JPAFieldBlockData), 0x44},
                              {"JPATextureData", sizeof(JPATextureData), 0x40},         {"JPAClrAnmKeyData", sizeof(JPAClrAnmKeyData), 6},
                              {nullptr, 0, 0}};
}  // extern "C"

static void* take(__SIZE_TYPE__ size) {
    void* const p = malloc(size);
    __builtin_memset(p, 0xCD, size);  // what a new block holds is anyone's guess
    b_taken += size;
    return p;
}
void* operator new(__SIZE_TYPE__ size) { return take(size); }
void* operator new[](__SIZE_TYPE__ size) { return take(size); }
void* operator new(__SIZE_TYPE__ size, JKRHeap*, int) { return take(size); }
void* operator new[](__SIZE_TYPE__ size, JKRHeap*, int) { return take(size); }
void operator delete(void* memory) noexcept { free(memory); }
void operator delete[](void* memory) noexcept { free(memory); }
void* JKRHeap::alloc(u32 size, int, JKRHeap*) { return take(size); }
void* operator new[](__SIZE_TYPE__ size, int) { return take(size); }

// --- only for textures with palettes, which the PC tool leaves none of ---
void JUTPalette::storeTLUT(GXTlut, GXTlutFmt, JUTTransparency, u16, void*) { __builtin_trap(); }
bool JUTPalette::load() { __builtin_trap(); }
extern "C" void DCFlushRange(void*, u32) {}

// MathUtil.cpp's
namespace MR {
void normalize(TVec3f* v) { PSVECNormalize(v, v); }
bool normalizeOrZero(TVec3f* v) {
    if (isNearZero(*v, 0.001f)) {
        v->zero();
        return true;
    }
    PSVECNormalize(v, v);
    return false;
}
bool isNearZero(const TVec3f& v, f32 most) { return !(v.x > most || v.x < -most || v.y > most || v.y < -most || v.z > most || v.z < -most); }
bool isSameDirection(const TVec3f& a, const TVec3f& b, f32 most) {
    TVec3f across;
    PSVECCrossProduct(&a, &b, &across);
    return isNearZero(across, most);
}
}  // namespace MR

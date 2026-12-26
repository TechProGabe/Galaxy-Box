// The few functions that the classes in test_remote.cpp call and that need the rest of the game, or its math for the Xbox.
#include <Game/Speaker/SpkSystem.hpp>
#include <Game/Util/CameraUtil.hpp>
#include <Game/Util/HashUtil.hpp>
#include <Game/Util/MathUtil.hpp>
#include <Game/Util/MemoryUtil.hpp>
#include <Game/Util/ScreenUtil.hpp>
#include <JSystem/JUtility/JUTVideo.hpp>
#include <revolution/mtx.h>

extern "C" void* calloc(__SIZE_TYPE__, __SIZE_TYPE__);
extern "C" void free(void*);
void SpkSystem_connect(s32 chan);

void SpkSystem::connect(s32 chan) { SpkSystem_connect(chan); }
void SpkSystem::disconnect(s32) {}
void SpkSystem::extensionProcess(s32, s32) {}

JUTVideo* JUTVideo::sManager;

namespace MR {
void* allocFromWPadHeap(u32 size) { return calloc(1, size); }
u8 freeFromWPadHeap(void* memory) { return free(memory), 0; }
void zeroMemory(void* memory, u32 size) { __builtin_memset(memory, 0, size); }
u32 getHashCode(const char* text) {
    u32 hash = 0;
    while (*text) hash = hash * 31 + *text++;
    return hash;
}
s32 getScreenWidth() { return 608; }
const TPos3f& getCameraInvViewMtx() {
    static f32 same[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    return *reinterpret_cast<TPos3f*>(same);
}
bool normalizeOrZero(TVec3f* v) {
    f32 length = __builtin_sqrtf(v->x * v->x + v->y * v->y + v->z * v->z);
    if (length > 0) v->x /= length, v->y /= length, v->z /= length;
    return length <= 0;
}
}  // namespace MR

extern "C" {
void PSMTXMultVec(const Mtx m, const Vec* v, Vec* out) {
    Vec in = *v;
    f32* to = &out->x;
    for (int i = 0; i < 3; ++i) to[i] = m[i][0] * in.x + m[i][1] * in.y + m[i][2] * in.z + m[i][3];
}
void PSVECCrossProduct(const Vec* a, const Vec* b, Vec* out) {
    *out = {a->y * b->z - a->z * b->y, a->z * b->x - a->x * b->z, a->x * b->y - a->y * b->x};
}
f32 PSVECDistance(const Vec* a, const Vec* b) {
    f32 x = a->x - b->x, y = a->y - b->y, z = a->z - b->z;
    return __builtin_sqrtf(x * x + y * y + z * z);
}
}

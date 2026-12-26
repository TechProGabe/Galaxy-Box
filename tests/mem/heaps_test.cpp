// The game's own heaps on our arenas: Petari's JKRHeap, JKRExpHeap, JKRSolidHeap and HeapMemoryWatcher, patched as in the
// XBE, with the parts of the game and the SDK that they call replaced by the few lines below.
#include <Game/System/HeapMemoryWatcher.hpp>
#include <Game/Util/MemoryUtil.hpp>
#include <Game/Util/SceneUtil.hpp>
#include <JSystem/JAudio2/JASHeapCtrl.hpp>
#include <JSystem/JKernel/JKRExpHeap.hpp>
#include <JSystem/JKernel/JKRSolidHeap.hpp>
#include <JSystem/JKernel/JKRUnitHeap.hpp>
#include <JSystem/JUtility/JUTConsole.hpp>
#include <JSystem/JUtility/JUTException.hpp>
#include <revolution.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "gxb/gpu.h"
#include "gxb/mem.h"
#include "sdk/dvd/shared.h"

// --- what stands in for the rest of the program ---
extern "C" void _exit(int);

namespace gxb::host {
void log_line(const char* format, ...) {
    char line[256];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    printf("%s\n", line);
}
[[noreturn]] void quit(int code) {
    fflush(nullptr);
    _exit(code);
    __builtin_trap();
}
}  // namespace gxb::host

using gxb::host::log_line;
using gxb::host::quit;

// src/hw/gpu_free.cpp: here only what it was asked for last
const void* asked[8];
long asked_bytes[8];
unsigned asked_count;
int logged;  // lines of gxb_log
// src/sdk/dvd/shared.cpp: it has to hear of the same memory just before
const void* forgotten;
u32 forgotten_bytes;
void gxb::dvd::forget(const void* start, u32 bytes) { forgotten = start, forgotten_bytes = bytes; }
unsigned pairs_forgotten;  // it hears of both of a scene's heaps before either goes
void gxb::dvd::forget_files(JKRHeap*) { ++pairs_forgotten; }

extern "C" {
void gxb_log(const char* format, ...) {
    char line[256];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    log_line("%s", line);
    ++logged;
}
void gxb_gpu_let_go(const void* start, long bytes) {
    if (forgotten != start || forgotten_bytes != static_cast<u32>(bytes)) {
        gxb::host::log_line("FAILED: %p goes, and the list of shared pictures wasn't told", start);
        quit(1);
    }
    forgotten = nullptr;
    asked[asked_count % 8] = start, asked_bytes[asked_count % 8] = bytes;
    ++asked_count;
}
void OSInitMutex(OSMutex*) {}
void OSLockMutex(OSMutex*) {}
void OSUnlockMutex(OSMutex*) {}
void OSReport(const char*, ...) {}
void OSPanic(const char*, int, const char*, ...) { quit(1); }
void JUTWarningConsole_f_va(const char*, va_list) {}
void JUTReportConsole_f(const char*, ...) {}
void JUTReportConsole(const char*) {}
}
void gxbSceneFilesFull(const JKRHeap*) {}  // src/sdk/dvd/scene_files.cpp
void JUTException::panic_f(const char* file, int line, const char* text, ...) {
    log_line("panic: %s:%d: %s", file, line, text);
    quit(1);
}

JASGenericMemPool::JASGenericMemPool() {}  // for a static object in Overwrite.cpp

namespace MR {
const char* getCurrentStageName() { return "TestGalaxy"; }
bool isEqualCurrentHeap(JKRHeap* heap) { return heap == JKRHeap::sCurrentHeap; }
void becomeCurrentHeap(JKRHeap* heap) { heap->becomeCurrentHeap(); }
void adjustHeapSize(JKRExpHeap* heap, const char*) { heap->adjustSize(); }
CurrentHeapRestorer::CurrentHeapRestorer(JKRHeap* heap) : _0(JKRHeap::sCurrentHeap) { heap->becomeCurrentHeap(); }
CurrentHeapRestorer::~CurrentHeapRestorer() { _0->becomeCurrentHeap(); }
}  // namespace MR

// --- tests ---
namespace {

int failures;
#define CHECK(what)                                               \
    do {                                                          \
        if (!(what)) {                                            \
            ++failures;                                           \
            log_line("FAIL heaps_test.cpp:%d: %s", __LINE__, #what); \
        }                                                         \
    } while (0)

u32 random_state = 12345;
u32 below(u32 n) {
    random_state = random_state * 1664525u + 1013904223u;
    return (random_state >> 8) % n;
}

struct Block {
    u8* at;
    u32 bytes;
    u8 fill;
};

bool intact(const Block& block) {
    for (u32 i = 0; i < block.bytes; ++i) {
        if (block.at[i] != block.fill) return false;
    }
    return true;
}

// Random blocks, checked against a list of them: aligned, inside the heap, never the same memory twice.
void test_exp_heap(JKRExpHeap* heap) {
    static Block blocks[400];
    int count = 0;
    CHECK(heap->isEmpty());
    const s32 all = heap->getTotalFreeSize();
    CHECK(all == heap->getFreeSize());
    for (int step = 0; step < 20000; ++step) {
        if (count < 400 && below(100) < 54) {
            u32 bytes = 4 + below(below(10) ? 3000 : 60000);
            int align = 4 << below(6);
            if (static_cast<u32>(heap->getFreeSize()) < bytes + 256) continue;  // it would stop the program
            u8* at = static_cast<u8*>(heap->alloc(bytes, below(3) ? align : -align));
            CHECK(at && reinterpret_cast<u32>(at) % align == 0);
            CHECK(at >= heap->getStart() && at + bytes <= heap->getEnd());
            blocks[count] = {at, bytes, static_cast<u8>(step)};
            memset(at, blocks[count++].fill, bytes);
        } else if (count) {
            int which = below(count);
            CHECK(intact(blocks[which]));
            heap->free(blocks[which].at);
            blocks[which] = blocks[--count];
        }
        if (step % 500 == 0) CHECK(heap->check());
    }
    while (count) {
        CHECK(intact(blocks[--count]));
        heap->free(blocks[count].at);
    }
    CHECK(heap->isEmpty() && heap->check());
    CHECK(heap->getTotalFreeSize() == all && heap->getFreeSize() == all);  // one piece again
    log_line("exp heap: %ld bytes, all back in one piece", static_cast<long>(all));
}

// A heap of equal pieces with a map of bits, which the game writes by bytes and searches by words. Random pieces from both ends, one to
// five at a time, against a map of our own.
void test_unit_heap(JKRHeap* parent) {
    static bool used[200];
    static struct {
        int first, count;
    } blocks[200];
    int count = 0, taken = 0;
    JKRUnitHeap* heap = JKRUnitHeap::create(0x34, 0x34 * 150, 4, parent, false);
    CHECK(heap && heap->mUnitCount > 100 && heap->mUnitCount < 150);
    const int units = heap->mUnitCount;
    for (int step = 0; step < 20000; ++step) {
        if (below(100) < 52) {
            const int want = below(3) ? 1 : 1 + below(5);
            u8* at = static_cast<u8*>(heap->alloc(0x34 * want, below(2) ? 4 : -4));
            if (!at) continue;
            const int first = (at - heap->mUnits) / 0x34;
            CHECK(first >= 0 && first + want <= units && at == heap->mUnits + first * 0x34);
            for (int i = first; i < first + want; ++i) {
                CHECK(!used[i]);
                used[i] = true;
            }
            taken += want;
            blocks[count++] = {first, want};
        } else if (count) {
            const int which = below(count);
            for (int i = 0; i < blocks[which].count; ++i) {
                heap->free(heap->mUnits + (blocks[which].first + i) * 0x34);
                used[blocks[which].first + i] = false;
            }
            taken -= blocks[which].count;
            blocks[which] = blocks[--count];
        }
        CHECK(heap->getTotalFreeSize() == (units - taken) * 0x34);
    }
    heap->freeAll();
    for (int i = 0; i < units; ++i) CHECK(heap->alloc(0x34, 4) == heap->mUnits + i * 0x34);
    CHECK(!heap->alloc(0x34, 4) && !heap->alloc(0x34, -4));  // full
    heap->do_destroy();
    log_line("unit heap: %d pieces", units);
}

void test_solid_heap(JKRSolidHeap* heap) {
    static Block blocks[300];
    const s32 all = heap->getFreeSize();
    s32 taken = 0;
    for (int i = 0; i < 300; ++i) {
        u32 bytes = 4 + below(4000);
        int align = 4 << below(6);
        u8* at = static_cast<u8*>(heap->alloc(bytes, below(2) ? align : -align));
        CHECK(at && reinterpret_cast<u32>(at) % align == 0);
        CHECK(at >= heap->getStart() && at + bytes <= heap->getEnd());
        blocks[i] = {at, bytes, static_cast<u8>(i)};
        memset(at, blocks[i].fill, bytes);
        taken += bytes;
    }
    bool good = true;
    for (const Block& block : blocks) good &= intact(block);
    CHECK(good && heap->check());
    CHECK(all - heap->getFreeSize() >= taken);
    heap->freeTail();
    CHECK(heap->check());
    heap->freeAll();
    CHECK(heap->getFreeSize() == all);
    log_line("solid heap: %ld bytes", static_cast<long>(all));
}

bool inside(const JKRHeap* heap, int arena) {
    void* low;
    void* high;
    gxb_mem_arena(arena, &low, &high);
    return heap->getStart() >= low && heap->getEnd() <= high;
}

// An object whose destructor the heap calls, and which looks at another object then.
struct Watched : JKRDisposer {
    Watched* peer = nullptr;
    JKRHeap* where = JKRHeap::findFromRoot(this);
    u8 room[100100];  // more than test_beside can leave free in a full heap
    static int gone;
    ~Watched() {
        ++gone;
        CHECK(where && JKRHeap::findFromRoot(this) == where);
        CHECK(!peer || (peer->where && JKRHeap::findFromRoot(peer) == peer->where));
    }
};
int Watched::gone;

// scene.napa and scene.gddr take what the other has no room for, and scene.files stays out of it.
void test_beside(HeapMemoryWatcher* watcher) {
    JKRHeap* const pair[2] = {watcher->mSceneHeapNapa, watcher->mSceneHeapGDDR};
    for (int own = 0; own < 2; ++own) {
        JKRHeap *const heap = pair[own], *const other = pair[1 - own];
        const s32 before = other->getFreeSize();
        const int lines = logged;
        s32 left = 0;
        void* block;
        do left = heap->getFreeSize(), block = heap->alloc(100000, own ? -32 : 32);
        while (JKRHeap::findFromRoot(block) == heap);
        CHECK(left < 100000 + 32 && heap->getFreeSize() == left);
        CHECK(JKRHeap::findFromRoot(block) == other && before - other->getFreeSize() >= 100000 && before - other->getFreeSize() < 100064);
        CHECK(static_cast<s32>(sizeof(Watched)) > left);  // or it stays, and rightly
        Watched* const over = new (heap, 4) Watched;
        CHECK(over->where == other);
        Watched* const home = new (other, 4) Watched;
        CHECK(home->where == other);
        over->peer = home, home->peer = over;
        CHECK(JKRHeap::findFromRoot(heap->alloc(16, 4)) == heap);  // what fits stays
        CHECK(!gxbSceneAlloc(heap, 1024 * 1024 + 4, 32));
        CHECK(!gxbSceneAlloc(watcher->mFileCacheHeap, 16, 4) && !gxbSceneAlloc(watcher->mStationedHeapNapa, 16, 4));
        CHECK(logged == lines + 1);  // said once, not for every block
        Watched::gone = 0, pairs_forgotten = 0;
        if (own) watcher->destroyGameHeap(), watcher->createFileCacheHeapOnGameHeap(0x1040400);
        else watcher->destroySceneHeap();
        CHECK(Watched::gone == 2 && pairs_forgotten == 1);
        watcher->createSceneHeapOnGameHeap();
        // The new pair is where the old one was, and empty
        CHECK(watcher->mSceneHeapNapa == pair[0] && watcher->mSceneHeapGDDR == pair[1]);
        for (JKRHeap* fresh : pair) CHECK(static_cast<u32>(fresh->getFreeSize()) == fresh->mSize);
    }
    log_line("the scene's two heaps: what one has no room for goes to the other");
}

}  // namespace

int main(int argc, char** argv) {
    const bool full = argc > 1 && !strcmp(argv[1], "full");
    HeapMemoryWatcher::createRootHeap();
    HeapMemoryWatcher* watcher = new HeapMemoryWatcher();
    CHECK(OSGetArenaLo() == OSGetArenaHi());  // the root heap took all of MEM1
    CHECK(JKRHeap::getAltAramStartAdr() == reinterpret_cast<u32>(OSGetMEM2ArenaLo()));
    CHECK(OSCachedToPhysical(watcher) < 0x04000000);
    CHECK(OSPhysicalToCached(OSCachedToPhysical(watcher)) == watcher);

    watcher->createFileCacheHeapOnGameHeap(0x1040400);
    watcher->createSceneHeapOnGameHeap();
    struct {
        JKRHeap* heap;
        const char* id;
        int arena;
    } const heaps[] = {
        {JKRHeap::sSystemHeap, "system.game_heap", GXB_MEM1}, {watcher->mAudSystemHeap, "audio.heap", GXB_MEM1},
        {watcher->mStationedHeapNapa, "stationed.napa", GXB_MEM1}, {watcher->mSceneHeapNapa, "scene.napa", GXB_MEM1},
        {watcher->mStationedHeapGDDR, "stationed.gddr", GXB_MEM2}, {watcher->mFileCacheHeap, "scene.files", GXB_MEM2},
        {watcher->mSceneHeapGDDR, "scene.gddr", GXB_MEM2},
    };
    for (const auto& one : heaps) {
        CHECK(one.heap);
        CHECK(inside(one.heap, one.arena));
        CHECK((reinterpret_cast<u32>(one.heap) & 0x80000000) != 0);
        // Nearly all of its budget: the rest is headers, and the last heap of each arena pays for everyone's.
        u32 budget = gxb_mem_budget(one.id);
        CHECK(one.heap->mSize <= budget && one.heap->mSize + 2048 > budget);
        for (const auto& other : heaps) {
            CHECK(&one == &other || one.heap->getEnd() <= other.heap->getStart() || other.heap->getEnd() <= one.heap->getStart());
        }
    }

    if (full) {
        for (;;) watcher->mSceneHeapNapa->alloc(100000, 32);
    }
    test_exp_heap(watcher->mStationedHeapNapa);
    test_exp_heap(watcher->mStationedHeapGDDR);
    test_unit_heap(watcher->mStationedHeapNapa);
    test_solid_heap(watcher->mSceneHeapNapa);
    test_solid_heap(static_cast<JKRSolidHeap*>(watcher->mSceneHeapGDDR));

    test_beside(watcher);

    // Scene after scene, alternating as the game does between keeping its archives and not.
    void* first = nullptr;
    for (int scene = 0; scene < 500; ++scene) {
        void* block = watcher->mSceneHeapNapa->alloc(50000 + below(50000), 32);
        if (!first) first = block;
        CHECK(block == first);
        watcher->mSceneHeapGDDR->alloc(70000, -32);
        // The GPU is asked before each heap goes, about all of it
        const void* const starts[] = {watcher->mSceneHeapNapa->getStart(), watcher->mSceneHeapGDDR->getStart()};
        const long sizes[] = {static_cast<long>(watcher->mSceneHeapNapa->mSize), static_cast<long>(watcher->mSceneHeapGDDR->mSize)};
        asked_count = 0;
        if (scene % 2) {
            watcher->destroyGameHeap();
            watcher->createFileCacheHeapOnGameHeap(0x1040400);
        } else {
            watcher->destroySceneHeap();
        }
        CHECK(asked_count >= 2);
        for (int i = 0; i < 2; ++i) CHECK(asked[i] == starts[i] && asked_bytes[i] == sizes[i]);
        watcher->createSceneHeapOnGameHeap();
    }
    // One block of a heap that frees single blocks, and one of a heap that doesn't
    asked_count = 0;
    void* const block = watcher->mStationedHeapNapa->alloc(5000, 32);
    gxbBlockLetGo(block, nullptr);
    CHECK(asked_count == 1 && asked[0] == block && asked_bytes[0] >= 5000 && asked_bytes[0] < 5100);
    watcher->mStationedHeapNapa->free(block);
    gxbBlockLetGo(watcher->mSceneHeapNapa->alloc(5000, 32), watcher->mSceneHeapNapa);
    gxbBlockLetGo(nullptr, nullptr);
    CHECK(asked_count == 1);
    log_line("game heaps: %s", failures ? "FAILED" : "ok");
    quit(failures ? 1 : 0);
}

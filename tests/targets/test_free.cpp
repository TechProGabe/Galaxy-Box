/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Memory is freed only when the GPU is done with it (M05): src/hw/gpu_free.cpp, the layer and the driver, on a slow GPU, with the
 * Wii's scheduler in small. main draws, a worker takes scenes down and builds them, a loader more important than main stops it in
 * the middle of its draws and frees single files.
 *
 * The heap here gives freed memory away at once, the newest first. Every block carries the number of its owner, every draw
 * says whose vertices and texture it wants, and the GPU looks when it gets there. */
#include <sys/mman.h>

#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include "../nv2a/chip.h"
#include "gxb/gpu.h"
#include "gxb/mem.h"
#include "gxb/mesh.h"
#include "sdk/gx/gx_calls.h"

using namespace gxb;
using rec::fail;

extern "C" void gxb_log_stub(const char* text) { printf("without a driver: %s\n", text); }
extern "C" uint64_t gxb_time_ns(void) { return chip::chip->ns; }

namespace {

bool careless;                                                   /* free without asking: the test has to notice */

/* ---- threads: one runs at a time, the most important that isn't asleep ---- */
struct Thread {
    int priority = 16;
    uint64_t wake = 0;
    bool done = false, irq_off = false;
    std::condition_variable go;
    std::thread body;
};
std::mutex big;
std::vector<std::unique_ptr<Thread>> threads;
Thread* running;
std::mt19937 rng;
int r(int n) { return (int)(rng() % (unsigned)n); }

void hand_over(std::unique_lock<std::mutex>& lock, Thread* me) {
    Thread* next = nullptr;
    for (;;) {
        bool any = false;
        for (auto& t : threads) {
            if (t->done) continue;
            any = true;
            if (t->wake <= chip::chip->ns && (!next || t->priority < next->priority)) next = t.get();
        }
        if (next || !any) break;
        chip::chip->pass(20000);                                 /* nobody has anything to do: the GPU goes on */
    }
    if (next == me && me) return;
    running = next;
    for (auto& t : threads) t->go.notify_all();
    if (me && !me->done) me->go.wait(lock, [&] { return running == me; });
}
void look_around() {                                             /* an interrupt: does somebody more important want the CPU? */
    if (!running || running->irq_off) return;
    Thread* const me = running;
    for (auto& t : threads)
        if (!t->done && t.get() != me && t->wake <= chip::chip->ns && t->priority < me->priority) {
            std::unique_lock<std::mutex> lock(big);
            return hand_over(lock, me);
        }
}
template <class F> void start(int priority, F f) {
    threads.push_back(std::make_unique<Thread>());
    Thread* const t = threads.back().get();
    t->priority = priority;
    t->body = std::thread([t, f] {
        {
            std::unique_lock<std::mutex> lock(big);
            t->go.wait(lock, [&] { return running == t; });
        }
        f();
        std::unique_lock<std::mutex> lock(big);
        t->done = true;
        hand_over(lock, nullptr);
    });
}
void run_threads() {
    {
        std::unique_lock<std::mutex> lock(big);
        hand_over(lock, nullptr);
    }
    for (auto& t : threads) t->body.join();
    threads.clear();
    running = nullptr;
}
void sleep_ns(uint64_t ns) {
    if (running->irq_off) fail("asleep with interrupts off");
    running->wake = chip::chip->ns + ns;
    std::unique_lock<std::mutex> lock(big);
    hand_over(lock, running);
}

/* ---- the game's memory ---- */
enum : uint32_t { ARENA = 12 * 1024 * 1024 };
uint8_t* arena;                                                  /* its low 32 bits are an address the Xbox has: 0x81100000 */
struct Block { uint32_t at, size, owner; };
std::vector<Block> blocks;                                       /* by address */
uint32_t owners, bad;
struct Stamp { uint32_t owner; };

uint32_t take(uint32_t size) {                                   /* returns the owner's number */
    size = (size + 31) & ~31u;
    uint32_t at = 0;
    size_t i = 0;
    for (; i < blocks.size() && blocks[i].at - at < size; i++) at = blocks[i].at + blocks[i].size;
    if (at + size > ARENA) fail("the heap has grown until it is full", (long)size);
    const uint32_t owner = ++owners;
    blocks.insert(blocks.begin() + (long)i, Block{at, size, owner});
    for (uint32_t k = 0; k + 4 <= size; k += 4) memcpy(arena + at + k, &owner, 4);
    return owner;
}
size_t of(uint32_t owner) {
    for (size_t i = 0; i < blocks.size(); i++) if (blocks[i].owner == owner) return i;
    return fail("a block that isn't there"), 0;
}
uint8_t* at(uint32_t owner) { return arena + blocks[of(owner)].at; }
void give(uint32_t owner) {
    const size_t i = of(owner);
    memset(arena + blocks[i].at, 0xDD, blocks[i].size);
    blocks.erase(blocks.begin() + (long)i);
}
void let_go(const void* p, long bytes) {
    if (!careless) gxb_gpu_let_go(p, bytes);
}

/* ---- things to draw ---- */
enum : uint32_t { COMMANDS = 40 };
struct File {                                                    /* textures and a mesh, as an archive has them */
    uint32_t owner, size;
    GxbTexture* texture() const { return (GxbTexture*)at(owner); }
    uint32_t commands() const { return size / 8 * 5 & ~3u; }
};
uint32_t gpu_of(const void* p) { return gxb_gpu_address(p); }
File load(uint32_t size) {
    File f = {take(size), size};
    GxbTexture t = {};
    t.magic = GXB_TEX_MAGIC, t.version = GXB_TEX_VERSION, t.levels = 1, t.flags = GXB_TEX_LINEAR;
    t.nv_format = 0x00011229, t.nv_control1 = 64 << 16, t.nv_image_rect = 16 << 16 | 16, t.width = t.height = t.src_width = t.src_height = 16;
    t.gx_palette = 0xFF, t.gx_format = 6;
    t.rt_gpu_address = (gpu_of(at(f.owner)) + size / 2) & ~127u;
    memcpy(at(f.owner), &t, sizeof t);
    /* commands long enough to be called where they lie: the GPU reads them there, much later */
    uint32_t w[COMMANDS] = {1u << 18 | 0x17FC, 5, 0x40000000u | (COMMANDS - 6) << 18 | 0x1800};
    for (uint32_t i = 3; i < COMMANDS - 3; i++) w[i] = i * 2 % 4 | (i * 2 + 1) % 4 << 16;
    w[COMMANDS - 3] = 1u << 18 | 0x17FC, w[COMMANDS - 1] = 0x00020000;
    memcpy(at(f.owner) + f.commands(), w, sizeof w);
    return f;
}
struct Want { uint32_t owner; };
std::deque<Want> wanted;                                         /* by the draws the GPU has yet to do */
GxbMeshLayout layout;
void draw_file(const File& f, const File* commands = nullptr) {   /* its own, or those of a file that nothing else keeps */
    GXTexObj o;
    GXInitTexObj(&o, f.texture(), 16, 16, GX_TF_RGBA8, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GXLoadTexObj(&o, GX_TEXMAP0);
    static const uint32_t words[] = {1u << 18 | 0x17FC, 5, 0x40000000u | 2u << 18 | 0x1800, 0 | 1 << 16, 2 | 3 << 16, 1u << 18 | 0x17FC, 0};
    gx::Mesh m = {&layout, GXB_GX_POS | GXB_GX_TEX(0), gpu_of(at(f.owner)) + (f.size / 4 & ~31u), 1, words, 7};
    if (!careless && (commands || r(2))) {
        const File& from = commands ? *commands : f;
        const uint8_t* const own = at(from.owner) + from.commands();
        m.words = (const uint32_t*)own, m.nwords = COMMANDS - 1, m.words_gpu = gpu_of(own);
    }
    wanted.push_back({f.owner});                                 /* before: the GPU may get there within the call */
    const uint32_t dropped = gx::gx_stats.dropped;
    gx::gx_draw_mesh(m);
    if (gx::gx_stats.dropped != dropped) fail("a draw was dropped");
}
void particles(int n) {                                          /* through the ring, joined */
    GXBegin(GX_QUADS, GX_VTXFMT0, (u16)(n * 4));
    for (int i = 0; i < n * 4; i++) GXPosition3f32((float)i, 1, 0), GXTexCoord2f32(0, 0);
}
void look(const rec::Nv& nv, const rec::DrawCall&) {
    const auto stamp = [](uint32_t gpu) {
        uint32_t v = 0;
        const uint32_t from = gpu_of(arena);
        if (gpu - from < ARENA) memcpy(&v, arena + (gpu - from), 4);
        return v;
    };
    const bool mesh = nv.at(0x1720) - gpu_of(arena) < ARENA;
    const uint32_t vertices = mesh ? stamp(nv.at(0x1720)) : 0, texels = stamp(nv.at(0x1B00));
    if (mesh) {
        if (wanted.empty()) fail("a draw nobody asked for");
        const uint32_t want = wanted.front().owner;
        wanted.pop_front();
        bad += vertices != want || texels != want;
    } else {
        bad += texels == 0xDDDDDDDDu;
    }
}

/* ---- a game ---- */
struct Counts { uint32_t scenes = 0, waits = 0, most_waits = 0, pictures = 0, files = 0, busy = 0; uint64_t longest = 0; };
uint32_t waits_now;

Counts play(uint32_t seed, int changes, double speed, bool finish_first) {
    rng.seed(seed);
    blocks.clear(), wanted.clear();
    bad = owners = waits_now = 0;
    chip::Chip c{256 * 1024 / 4, 256 * 1024};
    c.check_twice = false, c.speed = speed;
    static std::vector<uint8_t> pool(1740 * 1024);
    gx::gx_stats = gx::Stats{};
    nv2a::Config config = chip::config(c, pool.data(), (uint32_t)pool.size());
    static void (*end)(uint32_t*);
    end = config.gpu.end;
    /* an interrupt at any point of a draw */
    config.gpu.end = [](uint32_t* p) { end(p); if (running && !r(6)) look_around(); };
    config.gpu.relax = [] { sleep_ns(500000); };                 /* gxb_frame_rest */
    c.m.regions.push_back({gpu_of(arena), arena, ARENA});
    c.m.on_draw = look;
    nv2a::start(config);
    alignas(32) static uint8_t fifo[gx::kFifoUsed + 64];
    GXInit(fifo, sizeof fifo);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0), GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
    GXClearVtxDesc(), GXSetVtxDesc(GX_VA_POS, GX_DIRECT), GXSetVtxDesc(GX_VA_TEX0, GX_DIRECT);
    GXSetNumTevStages(1), GXSetNumTexGens(1), GXSetNumChans(0);
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR_NULL), GXSetTevOp(GX_TEVSTAGE0, GX_REPLACE);
    memset(&layout, 0, sizeof layout);
    memset(layout.nv_format, GXB_NV_OFF, sizeof layout.nv_format);
    layout.nv_format[GXB_SLOT_POS] = GXB_NV_F32X3, layout.nv_format[GXB_SLOT_TEX(0)] = GXB_NV_F32X2, layout.offset[GXB_SLOT_TEX(0)] = 12, layout.stride = 20;

    Counts n;
    enum { PLAYING, ENDING, LOADING };
    int state = LOADING;
    bool quit = false;
    std::vector<File> scene, stationed, spare;
    uint32_t scene_heap = 0;                                     /* one block that holds the scene's textures and copies */
    for (int i = 0; i < 6; i++) stationed.push_back(load(20000));
    const uint32_t before = (uint32_t)blocks.size();

    start(16, [&] {                                              /* main: always a picture, whatever the others do */
        int left = 8;
        while (!quit) {
            for (int i = 0; i < 4; i++) draw_file(stationed[(size_t)r(6)]);
            if (state == PLAYING && !r(2)) draw_file(stationed[1], &scene[(size_t)r((int)scene.size())]);
            if (state == PLAYING) {
                for (int i = 0; i < 30; i++) {
                    draw_file(scene[(size_t)r((int)scene.size())]);
                    if (!r(4)) particles(1 + r(3));
                }
                GXSetTexCopySrc(0, 0, 64, 64), GXSetTexCopyDst(64, 64, GX_TF_RGB565, GX_FALSE);
                GXCopyTex(at(scene_heap) + 64, GX_FALSE);
                draw_file(stationed[0]);
            }
            if (spare.size() && !r(2)) draw_file(spare.back());
            else if (spare.size() && !r(2)) draw_file(stationed[2], &spare.back());
            GXSetDrawDone();
            GXSetDispCopySrc(0, 0, 640, 456), GXSetDispCopyDst(640, 456), GXCopyDisp(fifo, GX_FALSE);
            n.pictures++;
            if (state == PLAYING && !--left) {
                if (finish_first) GXDrawDone();                  /* GameSystemSceneController::exeWaitDrawDoneScene */
                state = ENDING, left = 1 + r(5);
            }
            sleep_ns(1000000 + (uint64_t)r(8000000));
        }
    });
    start(17, [&] {                                              /* the worker of FunctionAsyncExecutor */
        for (int change = 0; change < changes; change++) {
            for (int i = 0, k = 6 + r(20); i < k; i++) scene.push_back(load(3000 + (uint32_t)r(250000)));
            scene_heap = take(100000 + (uint32_t)r(1500000));
            state = PLAYING;
            while (state != ENDING) sleep_ns(3000000);
            const uint32_t was = waits_now;
            const uint8_t* const image = at(scene_heap) + 64;
            while (!scene.empty()) {                             /* archives one by one, then the heap */
                const File f = scene.back();
                scene.pop_back();
                let_go(at(f.owner), (long)f.size);
                give(f.owner);
                look_around();
            }
            let_go(at(scene_heap), (long)blocks[of(scene_heap)].size);
            gx::TexQuery q = {};
            q.image = image;
            if (!careless && nv2a::copy_find(q)) fail("a copy into freed memory is still known");
            give(scene_heap);
            state = LOADING;
            n.waits += waits_now - was, n.most_waits = std::max(n.most_waits, waits_now - was), n.scenes++;
        }
        quit = true;
    });
    start(13, [&] {                                              /* a file loader, more important than main */
        while (!quit) {
            sleep_ns(2000000 + (uint64_t)r(30000000));
            spare.push_back(load(1000 + (uint32_t)r(60000)));
            sleep_ns(2000000 + (uint64_t)r(30000000));
            const File f = spare.back();
            spare.pop_back();
            let_go(at(f.owner), (long)f.size);
            if (threads[2]->priority != 13) fail("the priority wasn't given back", threads[2]->priority);
            give(f.owner), n.files++;
        }
    });
    run_threads();
    GXFlush(), c.finish();
    if (!careless && !gx::gx_stats.calls) fail("no commands were called where they lie");
    for (const std::string& line : c.log) if (line.find("tex_unknown") != std::string::npos) fail("a texture is missing");
    if (!careless && blocks.size() != before) fail("blocks are left over", (long)blocks.size(), (long)before);
    if (nv2a::most.copies_bytes > pool.size()) fail("the pool has grown");
    gx::gx_set_driver(nullptr);
    return n;
}

} /* namespace */

/* ---- what gpu_free.cpp calls ---- */
extern "C" {
struct OSThread;
OSThread* OSGetCurrentThread(void) { return (OSThread*)running; }
long OSGetThreadPriority(OSThread* t) { return ((Thread*)t)->priority; }
int OSSetThreadPriority(OSThread* t, long priority) {
    ((Thread*)t)->priority = (int)priority;
    look_around();
    return 1;
}
int OSDisableInterrupts(void) {
    look_around();
    const bool was = !running->irq_off;
    running->irq_off = true;
    return was;
}
int OSRestoreInterrupts(int on) {
    running->irq_off = !on;
    look_around();
    return 0;
}
void OSSleepTicks(long long ticks) { sleep_ns((uint64_t)ticks * 1000000000ull / 60750000ull); }
void gxb_log(const char* format, ...) {
    if (strstr(format, "until it was done")) waits_now++;
}
}

int main(int argc, char** argv) {
    const uint32_t seed = argc > 1 ? (uint32_t)atoi(argv[1]) : 1;
    /* Its low half has to look like the Xbox's. A sanitizer on Linux has most of the low addresses for itself */
    for (uint64_t high : {0x2000ull, 0x4ull, 0x3000ull, 0x5000ull}) {
        void* const want = (void*)(high << 32 | 0x81100000u);
        void* const got = mmap(want, ARENA, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (got == want) { arena = (uint8_t*)got; break; }
        if (got != MAP_FAILED) munmap(got, ARENA);
    }
    if (!arena) fail("no memory at such an address");
    /* as the game does it: main waits for the last picture of a scene, and nothing of the rest has to */
    Counts n = play(seed, 500, 4, true);
    printf("  %u scenes, %u pictures, %u single files: %u waits, at most %u for a scene; %u reads of freed memory\n", n.scenes, n.pictures, n.files, n.waits,
           n.most_waits, bad);
    CHECK(!bad && n.scenes == 500);
    /* without that wait, and GPUs from quick to hopeless */
    static const double speeds[] = {300, 20, 3, 1};
    for (int i = 0; i < 4; i++) {
        n = play(seed + 1 + (uint32_t)i, 60, speeds[i], false);
        printf("  a GPU with %g words in a microsecond: %u scenes, %u pictures, %u waits, at most %u for a scene; %u reads of freed memory\n", speeds[i], n.scenes,
               n.pictures, n.waits, n.most_waits, bad);
        CHECK(!bad);
    }
    careless = true;
    play(seed + 9, 30, 3, false);
    printf("  and without asking: %u reads of freed memory\n", bad);
    CHECK(bad > 20);
    return 0;
}

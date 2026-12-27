// SPDX-License-Identifier: GPL-3.0-or-later
//
// Effects while something uses them (M11). The game has over a thousand, a scene shows a few dozen at once. The Wii kept every one in
// memory with its objects and color tables; here the file stays packed, and an effect is made when the first emitter asks for it.
//
// Each JPAEmitterManager has a pool, from the heap of its scene, which goes when the scene goes. An effect without emitters stays until
// its place is needed; the one that had none for the longest time goes first. An effect with emitters never moves and never goes, as
// emitters point into it. If all of them have emitters, the pool gets another piece from the scene's heap, and the log says so. Only
// if that heap is full, the new effect is left out, as the game does without a free emitter. The pool of the list of stars lives in a heap that is
// closed to exactly what it holds after the start: it can't get more, and nothing here may wait for later to ask for memory. What the game does with an emitter is the same as before, in the same order.
#include <JSystem/JKernel/JKRHeap.hpp>
#include <JSystem/JParticle/JPABaseShape.hpp>
#include <JSystem/JParticle/JPAChildShape.hpp>
#include <JSystem/JParticle/JPADynamicsBlock.hpp>
#include <JSystem/JParticle/JPAEmitterManager.hpp>
#include <JSystem/JParticle/JPAExTexShape.hpp>
#include <JSystem/JParticle/JPAExtraShape.hpp>
#include <JSystem/JParticle/JPAFieldBlock.hpp>
#include <JSystem/JParticle/JPAKeyBlock.hpp>
#include <JSystem/JParticle/JPAResource.hpp>
#include <JSystem/JParticle/JPAResourceManager.hpp>

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/frame.h"
#include "gxb/log.h"
#include "sdk/dvd/archive.h"
#include "sdk/particle/packed.h"

namespace gxb::effects {

Room room;

bool Room::take(const u8* from, const u8* end) {
    if (group == from) return true;
    group = nullptr;
    const u32 packed = static_cast<u32>(end - from);
    if (packed < 16) return false;
    const u32 whole = static_cast<u32>(from[4]) << 24 | from[5] << 16 | from[6] << 8 | from[7];
    if (!whole || whole > kRoom || arc::unpack(from, packed, bytes, kRoom) != whole) return false;
    group = from, size = whole;
    return true;
}

}  // namespace gxb::effects

namespace {
using namespace gxb::effects;

constexpr u32 kAlign = sizeof(void*);  // 4, as the game's heaps give it. Tests run with 8
constexpr u32 up(u32 bytes) { return (bytes + kAlign - 1) & ~(kAlign - 1); }

// The game's constructors take a heap. This one hands out the place of one effect, from its start.
class Shelf final : public JKRHeap {
public:
    explicit Shelf(JKRHeap* parent) : JKRHeap(nullptr, 0, parent, false) {}
    u8 *at = nullptr, *end = nullptr;

    void* do_alloc(u32 size, int) override {
        u8* const p = at;
        if (up(size) > static_cast<u32>(end - at)) gxb_fatal("An effect needs more memory than was counted for it");
        at += up(size);
        return p;
    }
    u32 getHeapType() override { return 'GXFX'; }
    bool check() override { return true; }
    bool dump() override { return true; }
    void do_destroy() override {}
    void do_free(void*) override {}
    void do_freeAll() override {}
    void do_freeTail() override {}
    void do_fillFreeArea() override {}
    s32 do_resize(void*, u32) override { return -1; }
    s32 do_getSize(void*) override { return -1; }
    s32 do_getFreeSize() override { return 0; }
    void* do_getMaxFreeBlock() override { return nullptr; }
    s32 do_getTotalFreeSize() override { return 0; }
};

struct Piece {
    Piece* next;
    u8* end;
    JPAResource* first;  // the effects in it, by address
    u8* start() { return reinterpret_cast<u8*>(this) + up(sizeof(Piece)); }
};

struct Block {
    u32 magic, size;
};
struct Effect {
    u16 number, blocks;
    u8 forces, keys, ids, zero;
};

// The end of an effect in the file. check.cpp has been over all of them.
const u8* end_of(const u8* effect) {
    const u8* at = effect + sizeof(Effect);
    for (u32 i = reinterpret_cast<const Effect*>(effect)->blocks; i; --i) at += reinterpret_cast<const Block*>(at)->size;
    return at;
}

template <typename... T>
constexpr u32 largest() {
    u32 most = 0;
    ((most = sizeof(T) > most ? sizeof(T) : most), ...);
    return most;
}

// At most what the game's constructors ask for: JPAResourceLoader::load_jpc, JPABaseShape, JPAFieldBlock and JPAResource::init.
u32 most_bytes(const u8* effect, u32 raw) {
    const Effect& e = *reinterpret_cast<const Effect*>(effect);
    constexpr u32 kLists = 7, kFunctions = 4 + 2 + 12 + 4 + 8 + 4 + 5;
    constexpr u32 kObject = up(largest<JPAFieldGravity, JPAFieldAir, JPAFieldMagnet, JPAFieldNewton, JPAFieldVortex, JPAFieldRandom, JPAFieldDrag, JPAFieldConvection, JPAFieldSpin>());
    constexpr u32 kShapes = up(sizeof(JPADynamicsBlock)) + up(sizeof(JPABaseShape)) + up(sizeof(JPAExtraShape)) + up(sizeof(JPAChildShape)) + up(sizeof(JPAExTexShape));
    constexpr u32 kFixed = up(sizeof(JPAResource)) + kShapes + kFunctions * sizeof(void*) + kLists * (kAlign - 1);
    constexpr u32 kForce = up(sizeof(JPAFieldBlock)) + kObject + sizeof(void*), kKey = up(sizeof(JPAKeyBlock)) + sizeof(void*);
    // The PC tool's census adds up what all effects would take: bytes_in_use() in prep/core/src/conv/jpc.rs
    static_assert(kAlign != 4 || (up(kFixed) == 340 && kForce == 100 && kKey == 12));
    u32 bytes = up(up(raw) + kFixed + e.forces * kForce + e.keys * kKey);
    const u8* at = effect + sizeof(Effect);
    for (u32 i = 0; i < e.blocks; ++i) {
        if (reinterpret_cast<const Block*>(at)->magic == 'BSP1') {
            const JPABaseShapeData& shape = *reinterpret_cast<const JPABaseShapeData*>(at);
            const u32 table = up((shape.mClrAnmFrmMax + 1) * sizeof(GXColor));
            if (shape.mClrFlg & 2) bytes += table;
            if (shape.mClrFlg & 8) bytes += table;
        }
        at += reinterpret_cast<const Block*>(at)->size;
    }
    return bytes;
}

constexpr u32 kForEmitter = 384;    // the pool has so much for each emitter of its manager
constexpr u32 kMore = 16 * 1024;    // and gets so much more at a time
constexpr u32 kChains = 64;
constexpr u32 kReportPictures = 600;

}  // namespace

struct GxbEffects {
    // tests/console/census.cpp reads these two from outside
    u32 bytes;           // of all pieces
    u32 most_live_bytes; // for the log too
    Shelf shelf;
    JKRHeap* heap;
    Piece* pieces;
    JPAResource* chains[kChains];  // by the number's last digits
    u32 seen[128];                 // a bit for each effect that this scene had, for the log. The game has some 3,300
    u32 now;
    u32 held, held_bytes, live, live_bytes;
    // For the log
    u32 most_live, different, different_bytes;
    u32 emitters, made, made_ns;
    u32 picture, picture_made, picture_ns, most_made, most_ns, reported;
    bool started, full;  // full: the log has said that an effect was left out

    explicit GxbEffects(JKRHeap* from) : shelf(from), heap(from) {}
};

namespace {

bool add_piece(GxbEffects& e, u32 bytes) {
    // Asked first: without room the game's heap stops the game
    if (e.heap && e.heap->do_getFreeSize() < static_cast<s32>(bytes + 64)) return false;
    u8* const memory = new (e.heap, 8) u8[bytes];
    if (!memory) return false;
    Piece* const p = reinterpret_cast<Piece*>(memory);
    p->end = memory + bytes, p->first = nullptr, p->next = e.pieces;
    e.pieces = p, e.bytes += bytes;
    return true;
}

// Takes the effect away that has been without emitters for the longest time. False if each one has some.
bool evict(GxbEffects& e) {
    JPAResource** oldest = nullptr;
    for (Piece* p = e.pieces; p; p = p->next)
        for (JPAResource** link = &p->first; *link; link = &(*link)->gxbNext)
            if (!(*link)->gxbUsers && (!oldest || static_cast<s32>((*link)->gxbLast - (*oldest)->gxbLast) < 0)) oldest = link;
    if (!oldest) return false;
    JPAResource* const gone = *oldest;
    *oldest = gone->gxbNext;
    JPAResource** link = &e.chains[gone->mUsrIdx % kChains];
    while (*link != gone) link = &(*link)->gxbSame;
    *link = gone->gxbSame;
    --e.held, e.held_bytes -= static_cast<u32>(gone->gxbEnd - gone->gxbStart);
    return true;
}

struct Place {
    JPAResource** link;
    u8* at;
};

bool gap(GxbEffects& e, u32 bytes, Place& place) {
    for (Piece* p = e.pieces; p; p = p->next) {
        u8* at = p->start();
        for (JPAResource** link = &p->first;; link = &(*link)->gxbNext) {
            const u8* const end = *link ? (*link)->gxbStart : p->end;
            if (static_cast<u32>(end - at) >= bytes) {
                place.link = link, place.at = at;
                return true;
            }
            if (!*link) break;
            at = (*link)->gxbEnd;
        }
    }
    return false;
}

// False: there is no room anywhere.
bool find_place(GxbEffects& e, u32 bytes, Place& place) {
    while (!gap(e, bytes, place)) {
        if (evict(e)) continue;
        const u32 more = bytes + up(sizeof(Piece)) > kMore ? bytes + up(sizeof(Piece)) : kMore;
        if (!add_piece(e, more)) {
            if (!e.full) gxb_log("effects: all %lu in the pool have emitters, %lu bytes, and the heap is full: one is left out", static_cast<unsigned long>(e.held), static_cast<unsigned long>(e.live_bytes));
            e.full = true;
            return false;
        }
        gxb_log("effects: all %lu in the pool have emitters, %lu bytes. The scene's heap gives %lu more, now %lu", static_cast<unsigned long>(e.held),
                static_cast<unsigned long>(e.live_bytes), static_cast<unsigned long>(more), static_cast<unsigned long>(e.bytes));
    }
    return true;
}

void report(GxbEffects& e) {
    const auto kb = [](u32 bytes) { return static_cast<unsigned long>((bytes + 1023) / 1024); };
    gxb_log("effects: %s: %lu emitters, %lu unpacked in %lu us, at most %lu in a picture, %lu us; at once %lu, %lu KB of %lu; scene so far %lu, %lu KB",
            e.started ? "600 pictures" : "scene loaded", static_cast<unsigned long>(e.emitters), static_cast<unsigned long>(e.made),
            static_cast<unsigned long>(e.made_ns / 1000), static_cast<unsigned long>(e.most_made), static_cast<unsigned long>(e.most_ns / 1000),
            static_cast<unsigned long>(e.most_live), kb(e.most_live_bytes), kb(e.bytes), static_cast<unsigned long>(e.different), kb(e.different_bytes));
    e.emitters = e.made = e.made_ns = e.most_made = e.most_ns = 0;
    e.started = true, e.reported = e.picture;
}

JPAResource* make(GxbEffects& e, const u8* file, u16 number) {
    const Header& h = *reinterpret_cast<const Header*>(file);
    const u16* const numbers = reinterpret_cast<const u16*>(file + sizeof(Header));
    u32 index = 0;
    while (index < h.resources && numbers[index] != number) ++index;
    if (index == h.resources) return nullptr;
    const u64 from = gxb_time_ns();
    const Group* g = reinterpret_cast<const Group*>(file + groups_at(h.resources));
    while (g[1].first <= index) ++g;

    OSLockMutex(&room.mutex);
    if (!room.take(file + g[0].offset, file + g[1].offset)) gxb_fatal("Effect %u: its group at 0x%lx is damaged", number, static_cast<unsigned long>(g->offset));
    const u8* packed = room.bytes;
    for (u32 i = g->first; i < index; ++i) packed = end_of(packed);
    const u32 raw = static_cast<u32>(end_of(packed) - packed);
    const u32 most = most_bytes(packed, raw);
    Place place;
    if (!find_place(e, most, place)) {
        OSUnlockMutex(&room.mutex);
        return nullptr;
    }
    e.shelf.at = place.at, e.shelf.end = place.at + most;
    // The objects point into the file's bytes, so those come along
    void* const bytes = e.shelf.do_alloc(raw, 4);
    __builtin_memcpy(bytes, packed, raw);
    OSUnlockMutex(&room.mutex);
    JPAResource* const r = gxb_make_effect(static_cast<const u8*>(bytes), &e.shelf);

    r->gxbStart = place.at, r->gxbEnd = e.shelf.at;
    r->gxbNext = *place.link, *place.link = r;
    JPAResource*& chain = e.chains[number % kChains];
    r->gxbSame = chain, chain = r;
    r->gxbUsers = 0;
    const u32 size = static_cast<u32>(r->gxbEnd - r->gxbStart), took = static_cast<u32>(gxb_time_ns() - from);
    ++e.held, e.held_bytes += size;
    ++e.made, e.made_ns += took;
    if (index / 32 < sizeof e.seen / sizeof e.seen[0] && !(e.seen[index / 32] >> index % 32 & 1)) e.seen[index / 32] |= 1u << index % 32, ++e.different, e.different_bytes += size;
    ++e.picture_made, e.picture_ns += took;
    if (e.picture_made > e.most_made) e.most_made = e.picture_made;
    if (e.picture_ns > e.most_ns) e.most_ns = e.picture_ns;
    return r;
}

}  // namespace

static_assert(offsetof(GxbEffects, bytes) == 0 && offsetof(GxbEffects, most_live_bytes) == 4, "as tests/console/census.cpp has them");

GxbEffects* gxb_effects_open(JKRHeap* heap, u32 emitters) {
    // A new heap makes itself the current one if that was the first of all
    JKRHeap *const current = JKRHeap::getCurrentHeap(), *const system = JKRHeap::getSystemHeap();
    GxbEffects* const e = new (heap, 8) GxbEffects(heap);
    JKRHeap::setCurrentHeap(current), JKRHeap::setSystemHeap(system);
    e->pieces = nullptr;
    for (JPAResource*& chain : e->chains) chain = nullptr;
    for (u32& bits : e->seen) bits = 0;
    e->now = e->bytes = e->held = e->held_bytes = e->live = e->live_bytes = 0;
    e->most_live = e->most_live_bytes = e->different = e->different_bytes = 0;
    e->emitters = e->made = e->made_ns = e->picture_made = e->picture_ns = e->most_made = e->most_ns = 0;
    e->picture = e->reported = gxb_frame_pictures();
    e->started = e->full = false;
    if (!add_piece(*e, emitters * kForEmitter + up(sizeof(Piece)))) gxb_log("effects: the heap has no room for a pool");
    return e;
}

// Each step of the game, some times. Whatever is made before the first one is made while the scene loads.
void gxb_effects_step(GxbEffects* effects) {
    GxbEffects& e = *effects;
    const u32 picture = gxb_frame_pictures();
    if (e.started && picture == e.picture) return;
    e.picture = picture, e.picture_made = e.picture_ns = 0;
    if (!e.started || picture - e.reported >= kReportPictures) report(e);
}

JPAResource* gxb_effect_take(GxbEffects* effects, const JPAResourceManager* file, u16 number) {
    GxbEffects& e = *effects;
    if (!file || !file->gxbFile) return nullptr;
    JPAResource* r = e.chains[number % kChains];
    while (r && r->mUsrIdx != number) r = r->gxbSame;
    if (!r) r = make(e, file->gxbFile, number);
    if (!r) return nullptr;
    ++e.emitters;
    if (!r->gxbUsers++) {
        ++e.live, e.live_bytes += static_cast<u32>(r->gxbEnd - r->gxbStart);
        if (e.live > e.most_live) e.most_live = e.live;
        if (e.live_bytes > e.most_live_bytes) e.most_live_bytes = e.live_bytes;
    }
    return r;
}

void gxb_effect_leave(GxbEffects* effects, JPAResource* r) {
    r->gxbLast = ++effects->now;
    if (!--r->gxbUsers) --effects->live, effects->live_bytes -= static_cast<u32>(r->gxbEnd - r->gxbStart);
}

// For the tests: how many are held, how many have emitters, all bytes, how many were made since the last report, how many different
// ones there were
void gxb_effects_count(const GxbEffects* e, unsigned* counts) {
    const u32 all[] = {e->held, e->live, e->bytes, e->made, e->different};
    for (u32 n : all) *counts++ = static_cast<unsigned>(n);
}

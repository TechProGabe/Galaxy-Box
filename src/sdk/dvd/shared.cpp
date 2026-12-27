// SPDX-License-Identifier: GPL-3.0-only
#include "sdk/dvd/shared.h"

#include <JSystem/JKernel/JKRExpHeap.hpp>
#include <JSystem/JKernel/JKRSolidHeap.hpp>
#include <Game/Util/SingletonHolder.hpp>
#include <Game/System/HeapMemoryWatcher.hpp>
#include <Game/Util/MemoryUtil.hpp>

#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/gpu.h"

namespace gxb::dvd {
namespace {

using namespace gxb::arc;

constexpr u32 kChains = 256;
uint32_t chains[kChains];  // pictures that can be borrowed, by the first bits of their number
Pictures* lists;      // of all archives with pictures

class Alone {  // the game's threads can't come in between
    const BOOL level_ = OSDisableInterrupts();

public:
    ~Alone() { OSRestoreInterrupts(level_); }
};

Picture* at(u32 address) { return reinterpret_cast<Picture*>(at_address(address)); }

bool may(const Pictures& lender, const JKRHeap* heap, Life life) {
    return life != kOther && (lender.rt_life > life || lender.rt_life == kAlways || lender.rt_heap == address_of(heap));
}

// The list that a row is in lies before it.
const Pictures& list_of(const Picture* row) {
    const Pictures* p = lists;
    while (!(row >= rows(const_cast<Pictures*>(p)) && row < rows(const_cast<Pictures*>(p)) + p->count)) p = reinterpret_cast<const Pictures*>(at_address(p->rt_next));
    return *p;
}

int shared(uint32_t gpu) {
    const Alone alone;
    for (const Pictures* p = lists; p; p = reinterpret_cast<const Pictures*>(at_address(p->rt_next))) {
        for (const Picture *row = rows(const_cast<Pictures*>(p)), *end = row + p->count; row != end; ++row) {
            if ((row->id[0] | row->id[1]) && row->rt_at && gxb_gpu_address(at_address(row->rt_at)) == gpu) return 1;
        }
    }
    return 0;
}

const Picture* find(const Picture& like, const JKRHeap* heap, Life life) {
    if (!(like.id[0] | like.id[1])) return nullptr;
    for (const Picture* p = at(chains[like.id[0] % kChains]); p; p = at(p->rt_next)) {
        if (p->id[0] == like.id[0] && p->id[1] == like.id[1] && p->size == like.size && may(list_of(p), heap, life)) return p;
    }
    return nullptr;
}

#if GXB_DEVELOPER
u32 sum(const Picture& p) {
    const u32* word = reinterpret_cast<const u32*>(at_address(p.rt_at));
    u32 value = 0x811C9DC5u;
    for (u32 i = 0; i < p.size / 4; ++i) value = (value ^ word[i]) * 0x01000193u;
    return value;
}
#endif

}  // namespace

Life life_of(const JKRHeap* heap) {
    const HeapMemoryWatcher* const heaps = SingletonHolder<HeapMemoryWatcher>::get();
    if (!heaps || !heap) return kOther;
    if (heap == heaps->mStationedHeapNapa || heap == heaps->mStationedHeapGDDR) return kAlways;
    if (heap == heaps->mFileCacheHeap) return kFiles;
    return heap == heaps->mSceneHeapNapa || heap == heaps->mSceneHeapGDDR ? kScene : kOther;
}

void count_there(const Picture* row, u32 count, const JKRHeap* heap, There& there) {
    const HeapMemoryWatcher* const heaps = SingletonHolder<HeapMemoryWatcher>::get();
    // The heap can still change: what the scene's objects open goes to scene.files, and what doesn't fit there to the scene's own heap
    // (scene_files.cpp). So the first number is right for both of the first two.
    const bool scene = life_of(heap) != kAlways;
    const Alone alone;
    for (; count; --count, ++row) {
        if (row->same) continue;  // gpu_size doesn't count it
        const Picture* const files = scene ? find(*row, heaps->mFileCacheHeap, kFiles) : find(*row, heap, kAlways);
        if (files) there.for_files += row->size;
        if (files || (scene && find(*row, heaps->mSceneHeapGDDR, kScene))) there.for_scene += row->size;
    }
}

u32 borrow(Pictures* pictures, const JKRHeap* heap, u32& bytes) {
    const Life life = life_of(heap);
    if (life == kOther) return 0;
    u32 count = 0;
    const Alone alone;
    pictures->rt_heap = address_of(heap), pictures->rt_life = life;
    pictures->rt_next = address_of(lists), lists = pictures;
    for (Picture *row = rows(pictures), *end = row + pictures->count; row != end; ++row) {
        const Picture* const there = row->same ? nullptr : find(*row, heap, life);
        if (!there) continue;
        row->rt_at = there->rt_at;
        row->same = kBorrowed;
#if GXB_DEVELOPER
        row->rt_next = sum(*row);  // it lends nothing, so it is in no chain
#endif
        ++count, bytes += row->size;
    }
    return count;
}

void lend(Pictures* pictures, const JKRHeap* heap) {
    if (life_of(heap) == kOther) return;
    gxb_picture_shared = shared;
    const Alone alone;
    for (Picture *row = rows(pictures), *end = row + pictures->count; row != end; ++row) {
        if (row->same || !(row->id[0] | row->id[1])) continue;
        uint32_t& chain = chains[row->id[0] % kChains];
        row->rt_next = chain, chain = address_of(row);
    }
}

namespace {

struct Range {
    u32 from, bytes;
};

void forget(const Range* range, u32 ranges) {
    const auto goes = [&](u32 address) {
        for (u32 i = 0; i < ranges; ++i) {
            if (address - range[i].from < range[i].bytes) return true;
        }
        return false;
    };
    const Alone alone;
    bool any = false;
    for (Pictures* p = lists; p && !any; p = reinterpret_cast<Pictures*>(at_address(p->rt_next))) any = goes(address_of(p));
    if (!any) return;  // nearly always
    uint32_t* link = nullptr;
    for (uint32_t& chain : chains) {
        for (link = &chain; *link;) {
            if (goes(*link)) *link = at(*link)->rt_next;
            else link = &at(*link)->rt_next;
        }
    }
    u32 next = address_of(lists);
    lists = nullptr;
    while (Pictures* const p = reinterpret_cast<Pictures*>(at_address(next))) {
        next = p->rt_next;
        const bool stays = !goes(address_of(p));
        for (Picture *row = rows(p), *end = row + p->count; row != end; ++row) {
            if (row->same != kBorrowed) continue;
            if (stays && goes(row->rt_at)) gxb_fatal("A heap goes while an archive that stays uses a picture in it: %lu bytes at 0x%08lx", row->size, row->rt_at);
#if GXB_DEVELOPER
            if (row->id[1] & kRewritten) continue;  // draw.cpp makes them into offsets when they are first used, before or after this
            if ((!stays || goes(row->rt_at)) && sum(*row) != row->rt_next) {
                gxb_fatal("Somebody wrote to a picture that archives share: %lu bytes at 0x%08lx", row->size, row->rt_at);
            }
#endif
        }
        if (stays) p->rt_next = address_of(lists), lists = p;
    }
}

}  // namespace

void forget(const void* start, u32 bytes) {
    const Range range = {address_of(start), bytes};
    forget(&range, 1);
}

void forget_files(JKRHeap* heap) {
    const HeapMemoryWatcher* const heaps = SingletonHolder<HeapMemoryWatcher>::get();
    if (!heaps || !heap) return;
    Range range[5];
    u32 n = 0;
    JKRHeap* const all[] = {heaps->mStationedHeapNapa, heaps->mStationedHeapGDDR, heaps->mFileCacheHeap, heaps->mSceneHeapNapa, heaps->mSceneHeapGDDR};
    for (JKRHeap* one : all) {
        // As FileHolder::removeIfIsEqualHeap() picks them
        if (one && (one == heap || MR::getHeapNapa(one) == heap || MR::getHeapGDDR3(one) == heap)) range[n++] = {address_of(one->mStart), one->mSize};
    }
    forget(range, n);
}

}  // namespace gxb::dvd

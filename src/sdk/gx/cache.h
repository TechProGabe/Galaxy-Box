/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A cache of variable-sized entries in one fixed block: made programs, found by the state they were made from.
 *
 * Entries lie one after the other. When a new one doesn't fit, the least recently used go until it does and an
 * eighth of the block is free, and the rest move together, so the cost of moving is spread over many misses.
 * Only the CPU reads this memory: programs are copied into the push buffer, so nothing the GPU still has to do
 * can be lost here. A pointer to an entry holds until the next add() to the same cache. */
#ifndef GXB_GX_CACHE_H
#define GXB_GX_CACHE_H

#include "libc.h"

#include <stddef.h>
#include <stdint.h>

namespace gxb {
namespace gx {

struct Entry {
    uint32_t hash, size;      /* size: all of it, a multiple of 8 */
    uint32_t used;            /* the cache's clock when last found */
    uint32_t serial;          /* never given twice, so it can name what was uploaded */
    uint32_t count;           /* how often it was asked for */
    uint32_t next;            /* offset + 1 in the same bucket */
    const char* name;         /* of what was drawn when it was made */
    uint16_t key_size;
    uint8_t kind;
    uint8_t stage;            /* the last one it was found in: Cache::stage() */

    uint8_t* key() { return (uint8_t*)(this + 1); }
    uint8_t* data() { return key() + ((key_size + 7u) & ~7u); }
};
static_assert(sizeof(Entry) % 8 == 0, "entries are packed");

class Cache {
public:
    void init(uint8_t* mem, uint32_t size, void (*evicted)(Entry*));
    Entry* find(uint32_t hash, const void* key, uint32_t key_size, unsigned kind);
    /* The data is the caller's to fill. NULL: larger than the whole block. */
    Entry* add(uint32_t hash, const void* key, uint32_t key_size, unsigned kind, uint32_t data_size, const char* name);
    template <class F> void each(F f) {
        for (uint32_t at = 0; at < used_; at += entry(at)->size) f(entry(at));
    }
    void touch(Entry* e) { e->used = ++clock_, e->count++, e->stage = stage_; }     /* as find() does */
    /* What is found or added from here on is marked with this number */
    void stage(uint8_t number) { stage_ = number; }
    /* For programs made ahead of time: whether another one fits without those that were found or made since `clock` going again */
    bool room_since(uint32_t clock) const {
        if (used_ + size_ / 16 <= size_) return true;
        uint32_t young = 0;
        for (uint32_t at = 0; at < used_; at += entry(at)->size)
            if (clock_ - entry(at)->used < clock_ - clock) young += entry(at)->size;
        return young < size_ / 4 * 3;
    }
    uint32_t clock() const { return clock_; }
    /* Another number: entries may have moved or gone */
    uint32_t changes() const { return serial_; }
    bool ready() const { return mem_ != nullptr; }
    uint32_t used() const { return used_; }

private:
    enum { BUCKETS = 256 };
    Entry* entry(uint32_t at) const { return (Entry*)(mem_ + at); }
    void make_room(uint32_t need);
    uint8_t* mem_;
    uint32_t size_, used_, clock_, serial_;
    uint32_t bucket_[BUCKETS];
    uint8_t stage_;
    void (*evicted_)(Entry*);
};

} /* namespace gx */
} /* namespace gxb */
#endif

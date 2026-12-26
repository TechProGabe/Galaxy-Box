/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "cache.h"

namespace gxb {
namespace gx {

void Cache::init(uint8_t* mem, uint32_t size, void (*evicted)(Entry*)) {
    mem_ = mem;
    size_ = size & ~7u;
    used_ = 0;
    evicted_ = evicted;
    memset(bucket_, 0, sizeof bucket_);
}

Entry* Cache::find(uint32_t hash, const void* key, uint32_t key_size, unsigned kind) {
    clock_++;
    for (uint32_t at = bucket_[hash % BUCKETS]; at; at = entry(at - 1)->next) {
        Entry* const e = entry(at - 1);
        if (e->hash != hash || e->kind != kind || e->key_size != key_size || memcmp(e->key(), key, key_size)) continue;
        e->used = clock_;
        e->count++;
        e->stage = stage_;
        return e;
    }
    return nullptr;
}

void Cache::make_room(uint32_t need) {
    uint32_t want = need + size_ / 8;
    if (want > size_) want = size_;
    /* Drop everything older than an age, and halve the age until enough is gone. It ends: at age 0 only entries
     * used at this very moment are left, and there is at most one. */
    uint32_t oldest = 0;
    each([&](Entry* e) { if (clock_ - e->used > oldest) oldest = clock_ - e->used; });
    uint32_t keep = oldest;
    for (;;) {
        uint32_t left = 0;
        each([&](Entry* e) { if (clock_ - e->used < keep) left += e->size; });
        if (left + want <= size_ || !keep) break;
        keep -= keep < 8 ? 1 : keep / 8;
    }
    uint32_t to = 0;
    memset(bucket_, 0, sizeof bucket_);
    for (uint32_t at = 0; at < used_;) {
        Entry* e = entry(at);
        const uint32_t size = e->size;
        if (clock_ - e->used < keep) {
            if (to != at) memmove(mem_ + to, e, size);
            e = entry(to);
            e->next = bucket_[e->hash % BUCKETS];
            bucket_[e->hash % BUCKETS] = to + 1;
            to += size;
        } else if (evicted_) {
            evicted_(e);
        }
        at += size;
    }
    used_ = to;
}

Entry* Cache::add(uint32_t hash, const void* key, uint32_t key_size, unsigned kind, uint32_t data_size, const char* name) {
    const uint32_t size = (uint32_t)sizeof(Entry) + ((key_size + 7) & ~7u) + ((data_size + 7) & ~7u);
    if (size > size_) return nullptr;
    if (used_ + size > size_) make_room(size);
    Entry* const e = entry(used_);
    e->hash = hash;
    e->size = size;
    e->used = clock_;
    e->serial = ++serial_;
    e->count = 1;
    e->name = name;
    e->key_size = (uint16_t)key_size;
    e->kind = (uint8_t)kind;
    e->stage = stage_;
    memcpy(e->key(), key, key_size);
    e->next = bucket_[hash % BUCKETS];
    bucket_[hash % BUCKETS] = used_ + 1;
    used_ += size;
    return e;
}

} /* namespace gx */
} /* namespace gxb */

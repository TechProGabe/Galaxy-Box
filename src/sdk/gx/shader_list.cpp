/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "shader_list.h"

namespace gxb {
namespace gx {

namespace {
uint32_t crc32(uint32_t crc, const uint8_t* p, uint32_t bytes) {
    static const uint32_t table[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
                                       0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
    while (bytes--) {
        crc ^= *p++;
        crc = crc >> 4 ^ table[crc & 15];
        crc = crc >> 4 ^ table[crc & 15];
    }
    return crc;
}
}

void ShaderList::init(uint8_t* mem, uint32_t size) {
    head_ = (Head*)mem;
    size_ = size & ~3u;
    memset(head_, 0, sizeof *head_);
    head_->magic = LIST_MAGIC, head_->version = LIST_VERSION, head_->size = size_;
    now_ = STAGES;
}

uint32_t ShaderList::sum() const {
    return ~crc32(crc32(~0u, (const uint8_t*)head_, offsetof(Head, sum)), records(), head_->used);
}

bool ShaderList::whole() const {
    const Head& h = *head_;
    if (h.magic != LIST_MAGIC || h.version != LIST_VERSION || h.size != size_ || h.used > room() || h.used & 3 || !h.number || h.sum != sum()) return false;
    /* the sum is right, so this was written by us. A mistake in it still must not lead out of the block */
    for (uint32_t at = 0; at < h.used;) {
        const Record& r = *(const Record*)(records() + at);
        if (h.used - at < sizeof r || r.key_size & 3 || h.used - at < r.size()) return false;
        at += r.size();
    }
    return true;
}

uint32_t ShaderList::taken() {
    now_ = STAGES;
    if (whole()) return head_->number;
    init((uint8_t*)head_, size_);
    return 0;
}

void ShaderList::seal() {
    if (!++head_->number) head_->number = 1;
    head_->sum = sum();
}

void ShaderList::forget(unsigned stage) {
    head_->stages[stage] = Stage{};
    uint32_t to = 0, place = at_;
    for (uint32_t at = 0; at < head_->used;) {
        Record& r = *(Record*)(records() + at);
        const uint32_t size = r.size();
        r.stages[stage / 32] &= ~(1u << stage % 32);
        uint32_t any = 0;
        for (uint32_t w : r.stages) any |= w;
        if (any) {
            if (to != at) memmove(records() + to, &r, size);
            to += size;
        } else if (at < at_) {
            place -= size;
        }
        at += size;
    }
    head_->used = to;
    at_ = place;
}

void ShaderList::stage(uint32_t name) {
    if (!name) name = 1;                        /* 0 is an empty place */
    unsigned found = STAGES, oldest = 0;
    for (unsigned i = 0; i < STAGES; i++) {
        if (head_->stages[i].name == name) found = i;
        if (head_->stages[i].visited < head_->stages[oldest].visited) oldest = i;
    }
    if (found == STAGES) {
        if (head_->stages[oldest].name) forget(oldest);
        found = oldest;
    }
    head_->stages[found] = Stage{name, ++head_->clock};
    now_ = found, at_ = 0;
}

bool ShaderList::mark(uint32_t hash, unsigned kind, const void* key, uint32_t key_size) {
    const uint32_t need = (uint32_t)sizeof(Record) + key_size;
    if (now_ == STAGES || key_size & 3 || key_size > 0xFFFF || need > room()) return false;
    const uint32_t bit = 1u << now_ % 32;
    for (uint32_t at = 0; at < head_->used;) {
        Record& r = *(Record*)(records() + at);
        at += r.size();
        if (r.hash != hash || r.kind != kind || r.key_size != key_size || memcmp(r.key(), key, key_size)) continue;
        const bool news = !(r.stages[now_ / 32] & bit);
        r.stages[now_ / 32] |= bit;
        return news;
    }
    while (head_->used + need > room()) {
        unsigned oldest = STAGES;
        for (unsigned i = 0; i < STAGES; i++)
            if (i != now_ && head_->stages[i].name && (oldest == STAGES || head_->stages[i].visited < head_->stages[oldest].visited)) oldest = i;
        if (oldest == STAGES) return false;     /* this stage alone fills it */
        forget(oldest);
    }
    Record& r = *(Record*)(records() + head_->used);
    memset(&r, 0, sizeof r);
    r.hash = hash, r.key_size = (uint16_t)key_size, r.kind = (uint8_t)kind;
    r.stages[now_ / 32] = bit;
    memcpy(&r + 1, key, key_size);
    head_->used += need;
    return true;
}

const ShaderList::Record* ShaderList::next() {
    if (now_ == STAGES) return nullptr;
    while (at_ < head_->used) {
        const Record& r = *(const Record*)(records() + at_);
        at_ += r.size();
        if (r.stages[now_ / 32] >> now_ % 32 & 1) return &r;
    }
    return nullptr;
}

} /* namespace gx */
} /* namespace gxb */

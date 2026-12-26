/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Which programs each stage needed, so that they can be made while it loads the next time (G16).
 *
 * One block of memory, which is also what the file holds: a head with the stages, then records that lie one after the other. A
 * record is what a program was made from, never the program: a list from an older build can't put a wrong one on the GPU. The
 * file is read and written by src/port/shaders.cpp. Only one side may use the block at a time. */
#ifndef GXB_GX_SHADER_LIST_H
#define GXB_GX_SHADER_LIST_H

#include "libc.h"

#include <stddef.h>
#include <stdint.h>

namespace gxb {
namespace gx {

class ShaderList {
public:
    enum : uint32_t { STAGES = 96, LIST_MAGIC = 0x4C535847 /* GXSL */, LIST_VERSION = 1 };
    struct Record {
        uint32_t hash;
        uint16_t key_size;                      /* a multiple of 4 */
        uint8_t kind, pad;
        uint32_t stages[STAGES / 32];           /* bit n: stage n needed it */
        const uint8_t* key() const { return (const uint8_t*)(this + 1); }
        uint32_t size() const { return (uint32_t)sizeof *this + key_size; }
    };

    void init(uint8_t* mem, uint32_t size);     /* empty */
    void* block() const { return head_; }       /* null before init() */
    uint32_t size() const { return size_; }
    uint32_t used() const { return head_->used; }

    /* The block holds what was read from a file. Its number, higher for a later save; 0: not a whole list, and it is empty now */
    uint32_t taken();
    void seal();                                /* before it is written: the next number, and the sum */

    void stage(uint32_t name);                  /* a hash. From here on mark() and next() are about this stage */
    /* The stage needed this. True if that is news. When the block is full, what only the longest unvisited stages needed goes */
    bool mark(uint32_t hash, unsigned kind, const void* key, uint32_t key_size);
    /* The stage's records one by one, null after the last. stage() starts again, mark() may move them */
    const Record* next();

private:
    struct Stage { uint32_t name, visited; };
    struct Head {
        uint32_t magic, version, size, used, number, clock;
        Stage stages[STAGES];
        uint32_t sum;
    };
    uint32_t sum() const;
    uint8_t* records() const { return (uint8_t*)(head_ + 1); }
    uint32_t room() const { return size_ - (uint32_t)sizeof(Head); }
    void forget(unsigned stage);                /* and the records that only it needed */
    bool whole() const;
    Head* head_ = nullptr;
    uint32_t size_ = 0;
    uint32_t at_ = 0;                               /* next()'s place */
    unsigned now_ = STAGES;                     /* STAGES: none yet */
};

} /* namespace gx */
} /* namespace gxb */
#endif

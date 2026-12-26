// SPDX-License-Identifier: GPL-3.0-or-later
//
// Whether every offset, count and index of a particle file stays inside it and inside its own tables. Follows the same path as
// JPAResourceLoader and JPAResource::init, so what the game will read has been looked at here. Works on converted files
// (docs/prep-tool.md), little-endian.
//
// What the Wii only survived by luck is refused (a texture number behind the list, a kind of particle that doesn't exist). What it
// did survive, such as an animation of no frames, is left to the code (JPAMath.hpp).
#include <JSystem/JKernel/JKRFileLoader.hpp>
#include <JSystem/JParticle/JPABaseShape.hpp>
#include <JSystem/JParticle/JPAChildShape.hpp>
#include <JSystem/JParticle/JPADynamicsBlock.hpp>
#include <JSystem/JParticle/JPAExTexShape.hpp>
#include <JSystem/JParticle/JPAExtraShape.hpp>
#include <JSystem/JParticle/JPAFieldBlock.hpp>
#include <JSystem/JParticle/JPAResource.hpp>
#include <JSystem/JParticle/JPATexture.hpp>

#include "gxb/crash.h"
#include "sdk/layout/record.h"
#include "sdk/particle/check.h"

namespace {
typedef __UINT64_TYPE__ Offset;

// The first fault stays; after it every read gives the zeros of `nothing`, so nobody has to ask after each step.
class File {
public:
    File(const void* file, u32 size) : base_(static_cast<const u8*>(file)), size_(size) {}
    void need(bool good, const char* what, Offset where) {
        if (!good && !fault_) fault_ = what, where_ = static_cast<unsigned>(where);
    }
    bool good() const { return !fault_; }
    const char* fault(unsigned* where) const {
        if (where) *where = where_;
        return fault_;
    }
    template <typename T>
    const T* at(Offset offset, u32 count = 1) {
        need(offset <= size_ && Offset{count} * sizeof(T) <= size_ - offset, "an offset or a count leads out of the file", offset);
        static const Offset nothing[32] = {};
        static_assert(sizeof(T) <= sizeof(nothing));
        return good() ? reinterpret_cast<const T*>(base_ + offset) : reinterpret_cast<const T*>(nothing);
    }

private:
    const u8* base_;
    u32 size_, where_ = 0;
    const char* fault_ = nullptr;
};

struct Header {
    char magic[4];
    u32 version;
    u16 resources, textures;
    u32 texture_offset;
};
struct Resource {
    u16 number, blocks;
    u8 fields, keys, ids, pad;
};
struct Block {
    u32 magic, size;
};
struct KeyBlock {
    Block block;
    u8 id, keys, pad, loops;
};
static_assert(sizeof(Header) == 16 && sizeof(Resource) == 8 && sizeof(KeyBlock) == 12);

// The parts of one effect: where they are, 0 for none
struct Parts {
    u32 base = 0, extra = 0, child = 0, textures = 0, dynamics = 0, ids = 0;
};

bool points(u32 type) { return type >= 3 && type <= 9 && type != 7 && type != 8; }  // where a particle flies or lies decides how it is drawn
bool turns(u32 type) { return type == 3 || type == 4 || type == 7 || type == 8; }

void check_shape(File& f, u32 at, u32 type, u32 direction, u32 rotation) {
    f.need(type <= 10, "a kind of particle that doesn't exist", at);
    f.need(!points(type) || direction <= 4, "a direction that doesn't exist", at);
    f.need(!turns(type) || rotation <= 4, "an axis that doesn't exist", at);
}
void check_colors(File& f, u32 at, u32 size, s32 offset, u32 keys) {
    f.need(keys != 0, "a color animation without colors", at);
    f.need(offset >= static_cast<s32>(sizeof(JPABaseShapeData)) && offset + keys * sizeof(JPAClrAnmKeyData) <= size, "colors outside their block", at);
}

void check_parts(File& f, const Parts& p, u32 ids) {
    const auto id = [&](u32 number, u32 where) { f.need(number < ids, "a texture that the effect doesn't have", where); };
    const auto& b = *f.at<JPABaseShapeData>(p.base);
    const u32 size = f.at<Block>(p.base)->size;
    const bool drawn = !(b.mFlags >> 27 & 1), child_drawn = !(b.mFlags >> 28 & 1);
    if (drawn) check_shape(f, p.base, b.mFlags & 15, b.mFlags >> 4 & 7, b.mFlags >> 7 & 7);
    f.need((b.mFlags >> 15 & 7) <= 5, "a way to color that doesn't exist", p.base);
    f.need((b.mBlendModeCfg & 3) <= 2 && (b.mBlendModeCfg >> 2 & 15) <= 9 && (b.mBlendModeCfg >> 6 & 15) <= 9, "a way to blend that doesn't exist", p.base);
    u32 table = sizeof(JPABaseShapeData);
    if (b.mFlags & 0x01000000) {
        table += 0x28;
        f.need(table <= size, "a moving texture without its numbers", p.base);
    }
    if (b.mTexFlg & 1) {
        const u32 type = b.mTexFlg >> 2 & 7;
        f.need(type <= 4, "a texture animation that doesn't exist", p.base);
        f.need(b.mTexAnmNum != 0, "a texture animation without textures", p.base);
        f.need(table + b.mTexAnmNum <= size, "textures outside their block", p.base);
        const u8* const frames = f.at<u8>(p.base + table, b.mTexAnmNum);
        for (u32 i = 0; drawn && f.good() && i < b.mTexAnmNum; ++i) id(frames[i], p.base + table + i);
        if (drawn) id(0, p.base);  // before the first step
        if (drawn && b.mFlags & 0x4000 && type >= 3) id(b.mTexIdx, p.base);
    } else if (drawn) {
        id(b.mTexIdx, p.base);
    }
    if (b.mClrFlg & 2) check_colors(f, p.base, size, b.mClrPrmAnmOffset, b.mClrPrmKeyNum);
    if (b.mClrFlg & 8) check_colors(f, p.base, size, b.mClrEnvAnmOffset, b.mClrEnvKeyNum);
    if (b.mClrFlg & 10) {
        f.need((b.mClrFlg >> 4 & 7) <= 4, "a color animation that doesn't exist", p.base);
        f.need(b.mClrAnmFrmMax >= 0, "a color animation that ends before it starts", p.base);
    }
    if (p.extra) {
        const u32 flags = f.at<JPAExtraShapeData>(p.extra)->mFlags;
        f.need(!(flags & 1) || ((flags >> 8 & 3) <= 2 && (flags >> 10 & 3) <= 2), "a size animation that doesn't exist", p.extra);
    }
    if (p.child) {
        const auto& c = *f.at<JPAChildShapeData>(p.child);
        if (child_drawn) check_shape(f, p.child, c.mFlags & 15, c.mFlags >> 4 & 7, c.mFlags >> 7 & 7), id(c.mTexIdx, p.child);
    }
    if (p.textures && drawn) {
        const auto& t = *f.at<JPAExTexShapeData>(p.textures);
        if (t.mFlags & 1) id(static_cast<u8>(t.mIndTexIdx), p.textures);
        if (t.mFlags & 0x100) id(static_cast<u8>(t.mSecTexIdx), p.textures);
    }
    f.need((f.at<JPADynamicsBlockData>(p.dynamics)->mFlags >> 8 & 7) <= 6, "a source of particles that doesn't exist", p.dynamics);
}

u32 check_resource(File& f, u32 at, u32 textures) {
    const Resource& r = *f.at<Resource>(at);
    Parts p;
    u32 fields = 0, keys = 0;
    at += sizeof(Resource);
    for (u32 i = 0; f.good() && i < r.blocks; ++i) {
        const Block b = *f.at<Block>(at);
        f.need(b.size >= sizeof(Block), "a block without a size", at);
        f.at<u8>(at, b.size);
        const auto holds = [&](u32 least) { f.need(b.size >= least, "a block that is too short", at); };
        const auto once = [&](u32& part, u32 least) {
            holds(least);
            f.need(!part, "two blocks of a kind that an effect has once", at);
            part = at;
        };
        switch (b.magic) {
        case 'FLD1':
            holds(sizeof(JPAFieldBlockData));
            f.need(f.at<JPAFieldBlockData>(at)->mFlags % 16 <= 8, "a force that doesn't exist", at);
            f.need(++fields <= r.fields, "more forces than the effect says", at);
            break;
        case 'KFA1': {
            const u32 count = f.at<KeyBlock>(at)->keys;
            f.need(count != 0, "an animation without keys", at);
            holds(sizeof(KeyBlock) + count * 16);
            f.need(++keys <= r.keys, "more animations than the effect says", at);
            break;
        }
        case 'BEM1': once(p.dynamics, sizeof(JPADynamicsBlockData)); break;
        case 'BSP1': once(p.base, sizeof(JPABaseShapeData)); break;
        case 'ESP1': once(p.extra, sizeof(JPAExtraShapeData)); break;
        case 'SSP1': once(p.child, sizeof(JPAChildShapeData)); break;
        case 'ETX1': once(p.textures, sizeof(JPAExTexShapeData)); break;
        case 'TDB1':
            once(p.ids, sizeof(Block) + r.ids * 2);
            for (u32 k = 0; f.good() && k < r.ids; ++k)
                f.need(*f.at<u16>(at + sizeof(Block) + k * 2) < textures, "a texture that the file doesn't have", at + sizeof(Block) + k * 2);
            break;
        default: break;  // the game skips it too
        }
        at += b.size;
    }
    f.need(fields == r.fields && keys == r.keys, "fewer forces or animations than the effect says", at);
    f.need(p.base && p.dynamics && p.ids, "an effect without its BSP1, BEM1 or TDB1", at);
    if (f.good()) check_parts(f, p, r.ids);
    return at;
}
}  // namespace

const char* gxb_particles_fault(const void* jpc, unsigned size, unsigned* where) {
    File f(jpc, size);
    const Header h = *f.at<Header>(0);
    // Only the version is a number to the game's loader, so only that is stored as one: the file begins with "JPAC01-2"
    f.need(!__builtin_memcmp(h.magic, "JPAC", 4) && h.version == '2-10', "not a particle file", 0);
    u32 at = sizeof(Header);
    for (u32 i = 0; f.good() && i < h.resources; ++i) at = check_resource(f, at, h.textures);
    at = h.texture_offset;
    for (u32 i = 0; f.good() && i < h.textures; ++i) {
        const Block b = *f.at<Block>(at);
        f.need(b.magic == 'TEX1' && b.size >= sizeof(JPATextureData), "a texture that isn't one", at);
        const u8* const name = f.at<u8>(at + 0xC, 0x14);
        f.need(name[0x13] == 0, "a texture's name without an end", at);
        const ResTIMG& image = f.at<JPATextureData>(at)->mResTIMG;
        f.need(!image.mPaletteNum, "a palette, which converted textures don't have", at);
        const Offset record = Offset{at} + 0x20 + image.mImageDataOffset;
        f.need(image.mImageDataOffset && !(record & 3), "a texture without a place", at);
        const u8* const texture = f.at<u8>(record, gxb::kTextureRecord);
        f.need(f.good() && gxb::is_texture_record(texture), "a texture without its record", record);
        at += b.size;
    }
    return f.fault(where);
}

void gxb_check_particles(const void* jpc) {
    // The file doesn't say how long it is, but the archive it came from does
    u32 size = 0x80000000u;
    OSLockMutex(&JKRFileLoader::sVolumeListMutex);
    for (JSULink<JKRFileLoader>* link = JKRFileLoader::sVolumeList.getFirst(); link; link = link->getNext()) {
        const s32 found = link->getObject()->getResSize(jpc);
        if (found >= 0) size = found;  // -1: not from this one
    }
    OSUnlockMutex(&JKRFileLoader::sVolumeListMutex);
    unsigned where = 0;
    if (const char* fault = gxb_particles_fault(jpc, size, &where)) gxb_fatal("Particle file at %p, byte 0x%x: %s", jpc, where, fault);
}

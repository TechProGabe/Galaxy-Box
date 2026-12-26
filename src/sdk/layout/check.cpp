// gxb/layout2d.h: whether every offset, count and index in a layout, an animation or a font stays inside its file.
//
// Follows the same path as Layout::Build, AnimResource::Set, AnimTransformBasic and ResFont::Rebuild, so what they will read has
// been looked at here. Works on converted files (docs/prep-tool.md), little-endian.
#include <nw4r/lyt/common.h>
#include <nw4r/lyt/resources.h>
#include <nw4r/ut/binaryFileFormat.h>
#include <nw4r/ut/fontResourceFormat.h>
#include <stdint.h>

#include "gxb/crash.h"
#include "gxb/layout2d.h"
#include "record.h"

namespace {
namespace lyt = nw4r::lyt;
namespace res = nw4r::lyt::res;
namespace ut = nw4r::ut;

constexpr u32 kMaxDepth = 128;  // of panes in panes: drawing them calls itself. Far more than a menu needs

// The first fault stays; after it every read gives the zeros of `nothing`, so nobody has to ask after each step.
class File {
public:
    File(const void* file, uint32_t header) : base_(static_cast<const uint8_t*>(file)), size_(header) {}
    void size(uint32_t bytes) { size_ = bytes; }

    void fail(const char* what, uint64_t where) {
        if (!fault_) fault_ = what, where_ = static_cast<unsigned>(where);
    }
    void need(bool good, const char* what, uint64_t where) {
        if (!good) fail(what, where);
    }
    bool good() const { return !fault_; }
    const char* fault(unsigned* where) const {
        if (where) *where = where_;
        return fault_;
    }

    template <typename T>
    const T* at(uint64_t offset, uint32_t count = 1) {
        if (offset > size_ || uint64_t{count} * sizeof(T) > size_ - offset) fail("an offset or a count leads out of the file", offset);
        static const uint64_t nothing[32] = {};
        static_assert(sizeof(T) <= sizeof(nothing));
        return good() ? reinterpret_cast<const T*>(base_ + offset) : reinterpret_cast<const T*>(nothing);
    }
    void text(uint64_t offset) {
        for (uint64_t i = offset; *at<char>(i); ++i) {}
    }

private:
    const uint8_t* base_;
    uint32_t size_, where_ = 0;
    const char* fault_ = nullptr;
};

// The game's sine brings an angle into range by taking whole turns off one at a time, so it never comes back from an infinite
// one. A million is far more than files use, and quick enough.
bool small(f32 v) { return v > -1e6f && v < 1e6f; }
constexpr u32 kRotate = __builtin_offsetof(lyt::TexSRT, rotate) / sizeof(f32);

// The header that layouts, animations and fonts share. Gives the place of the first block.
uint32_t open(File& f, uint32_t signature) {
    const ut::BinaryFileHeader& h = *f.at<ut::BinaryFileHeader>(0);
    f.need(h.signature == signature, "not this kind of file", 0);
    f.need(h.byteOrder == 0xFEFF, "the byte order is wrong", 4);
    f.need(h.fileSize >= sizeof(h) && h.headerSize >= sizeof(h), "a header without its sizes", 8);
    f.size(h.fileSize);
    return h.headerSize;
}

struct Block {
    uint32_t kind, at, size;
};
// `f` must be good. Nothing in a block of a layout may lie outside the block, but tables may point anywhere in the file.
bool next(File& f, Block& b, bool first, uint32_t start) {
    b.at = first ? start : b.at + b.size;
    const ut::BinaryBlockHeader& h = *f.at<ut::BinaryBlockHeader>(b.at);
    b.kind = h.kind, b.size = h.size;
    if (f.good() && b.size < sizeof(h)) f.fail("a block without a size", b.at);
    if (f.good()) f.at<uint8_t>(b.at, b.size);
    return f.good();
}

// --- layouts ---

struct Layout {
    File& f;
    uint32_t textures = 0, fonts = 0, materials = 0;  // where the lists are; 0: not seen yet

    // The entry's name, in a list of {offset, type}
    template <typename List>
    void name(uint32_t list, uint32_t index, uint32_t count, const char* missing) {
        f.need(list && index < count, missing, list);
        const uint64_t entries = uint64_t{list} + sizeof(List);
        f.text(entries + f.at<res::Texture>(entries + index * sizeof(res::Texture))->nameStrOffset);
    }

    void turns(uint64_t at, uint32_t count) {
        for (uint32_t i = 0; i < count && f.good(); ++i) f.need(small(f.at<lyt::TexSRT>(at, count)[i].rotate), "a texture turned without end", at);
    }

    void material(uint32_t index) {
        const res::MaterialList& list = *f.at<res::MaterialList>(materials);
        f.need(materials && index < list.materialNum, "a pane with a material that isn't there", materials);
        const uint64_t at = uint64_t{materials} + *f.at<u32>(uint64_t{materials} + sizeof(list) + index * sizeof(u32));
        const res::MaterialResourceNum n = f.at<res::Material>(at)->resNum;
        const uint32_t maps = n.GetTexMapNum();
        // The counts have room for more than the GPU has. Material::SetupGX goes by them.
        f.need(maps <= GX_MAX_TEXMAP && n.GetTexSRTNum() <= 10 && n.GetTexCoordGenNum() <= GX_MAX_TEXCOORD &&
                   n.GetTevStageNum() <= GX_MAX_TEVSTAGE && n.GetIndTexStageNum() <= 4 && n.GetIndTexSRTNum() <= 3,
               "a material with more parts than the GPU has", at);
        const uint32_t bytes =
            maps * sizeof(res::TexMap) + n.GetTexSRTNum() * sizeof(lyt::TexSRT) + n.GetTexCoordGenNum() * sizeof(lyt::TexCoordGen) +
            n.GetChanCtrlNum() * sizeof(lyt::ChanCtrl) + n.GetMatColNum() * sizeof(GXColor) +
            n.HasTevSwapTable() * sizeof(lyt::TevSwapMode) * GX_MAX_TEVSWAP + n.GetIndTexSRTNum() * sizeof(lyt::TexSRT) +
            n.GetIndTexStageNum() * sizeof(lyt::IndirectStage) + n.GetTevStageNum() * sizeof(lyt::TevStage) +
            n.HasAlphaCompare() * sizeof(lyt::AlphaCompare) + n.HasBlendMode() * sizeof(lyt::BlendMode);
        f.at<uint8_t>(at + sizeof(res::Material), bytes);
        const uint64_t moves = at + sizeof(res::Material) + maps * sizeof(res::TexMap);
        const uint64_t coordinates = moves + n.GetTexSRTNum() * sizeof(lyt::TexSRT);
        const uint64_t bends = at + sizeof(res::Material) + bytes - n.HasBlendMode() * sizeof(lyt::BlendMode) -
                               n.HasAlphaCompare() * sizeof(lyt::AlphaCompare) - n.GetTevStageNum() * sizeof(lyt::TevStage) -
                               n.GetIndTexStageNum() * sizeof(lyt::IndirectStage) - n.GetIndTexSRTNum() * sizeof(lyt::TexSRT);
        turns(moves, n.GetTexSRTNum());
        turns(bends, n.GetIndTexSRTNum());
        for (uint32_t i = 0; i < n.GetTexCoordGenNum() && f.good(); ++i) {
            const lyt::TexCoordGen& c = *f.at<lyt::TexCoordGen>(coordinates + i * sizeof(lyt::TexCoordGen));
            // Material::SetupGX notes which of ten matrices it needs.
            f.need(c.texGenType != GX_TG_MTX2x4 || (c.texMtx >= GX_TEXMTX0 && c.texMtx <= GX_IDENTITY), "a texture matrix that GX doesn't have",
                   coordinates);
        }
        for (uint32_t i = 0; i < maps && f.good(); ++i) {
            const uint32_t texture = f.at<res::TexMap>(at + sizeof(res::Material), maps)[i].texIdx;
            name<res::TextureList>(textures, texture, f.at<res::TextureList>(textures)->texNum, "a material with a texture that isn't there");
        }
    }

    void picture(const Block& b) {
        const res::Picture& p = *f.at<res::Picture>(b.at);
        f.at<nw4r::math::VEC2>(uint64_t{b.at} + sizeof(p), p.texCoordNum * 4u);
        material(p.materialIdx);
    }
    void text_box(const Block& b) {
        const res::TextBox& p = *f.at<res::TextBox>(b.at);
        f.at<uint8_t>(uint64_t{b.at} + p.textStrOffset, p.textStrBytes);
        name<res::FontList>(fonts, p.fontIdx, f.at<res::FontList>(fonts)->fontNum, "a text with a font that isn't there");
        material(p.materialIdx);
    }
    void window(const Block& b) {
        const res::Window& p = *f.at<res::Window>(b.at);
        const uint64_t content = uint64_t{b.at} + p.contentOffset;
        const res::WindowContent& c = *f.at<res::WindowContent>(content);
        f.at<nw4r::math::VEC2>(content + sizeof(c), c.texCoordNum * 4u);
        material(c.materialIdx);
        const uint32_t frames = p.frameNum;
        for (uint32_t i = 0; i < frames && f.good(); ++i) {
            const u32 offset = *f.at<u32>(uint64_t{b.at} + p.frameOffsetTableOffset + i * sizeof(u32));
            const res::WindowFrame& frame = *f.at<res::WindowFrame>(uint64_t{b.at} + offset);
            f.need(frame.textureFlip < 6, "a frame turned in a way the game doesn't know", b.at);
            material(frame.materialIdx);
        }
    }
};

void check_layout(File& f) {
    const uint32_t start = open(f, 'RLYT');
    const res::BinaryFileHeader& h = *f.at<res::BinaryFileHeader>(0);
    f.need(lyt::detail::TestFileVersion(h), "a version the game doesn't read", 6);
    Layout l{f};
    // How deep the newest pane and the one that gets the next panes are: 0 is none. The same steps as in Layout::Build.
    uint32_t last = 0, parent = 0;
    bool any = false;
    Block b = {};
    for (uint32_t i = 0; i < h.dataBlocks && f.good() && next(f, b, i == 0, start); ++i) {
        switch (b.kind) {
        case 'lyt1': f.at<res::Layout>(b.at); break;
        case 'txl1': f.at<res::TextureList>(l.textures = b.at); break;
        case 'fnl1': f.at<res::FontList>(l.fonts = b.at); break;
        case 'mat1': f.at<res::MaterialList>(l.materials = b.at); break;
        case 'pan1':
        case 'pic1':
        case 'txt1':
        case 'wnd1':
        case 'bnd1':
            f.at<res::Pane>(b.at);
            if (b.kind == 'pic1') l.picture(b);
            if (b.kind == 'txt1') l.text_box(b);
            if (b.kind == 'wnd1') l.window(b);
            any = true, last = parent + 1;
            f.need(last <= kMaxDepth, "too many panes inside each other", b.at);
            break;
        case 'pas1':
            f.need(last, "children without a pane", b.at);
            parent = last;
            break;
        case 'pae1':
            f.need(parent, "more ends of children than beginnings", b.at);
            last = parent--;
            break;
        case 'grp1': {
            const res::Group& g = *f.at<res::Group>(b.at);
            f.at<char[16]>(uint64_t{b.at} + sizeof(g), g.paneNum);
            f.need(any, "a group before the first pane", b.at);
            break;
        }
        }
    }
    f.need(any, "a layout without panes", 0);
}

// --- animations ---

void check_target(File& f, uint64_t at, uint32_t kind, uint32_t files) {
    const res::AnimationTarget& t = *f.at<res::AnimationTarget>(at);
    const uint64_t keys = at + t.keysOffset;
    f.need(t.keyNum, "a curve without keys", at);
    uint32_t targets = 256;  // the color tracks look for themselves
    switch (kind) {
    case 'RLPA': targets = 10; break;  // Pane::SetSRTElement: ten numbers from mTranslate on
    case 'RLVC': targets = 17; break;  // four corners' colors and the alpha
    case 'RLTS':
    case 'RLIM': targets = sizeof(lyt::TexSRT) / sizeof(f32); break;
    }
    f.need(t.target < targets, "a curve for something that isn't there", at);
    if (kind == 'RLTP') {
        const res::StepKey* const key = f.at<res::StepKey>(keys, t.keyNum);
        for (uint32_t i = 0; i < t.keyNum && f.good(); ++i) f.need(key[i].value < files, "a texture change to a texture that isn't there", keys);
    } else if (kind == 'RLVI') {
        f.at<res::StepKey>(keys, t.keyNum);
    } else {
        const res::HermiteKey* const key = f.at<res::HermiteKey>(keys, t.keyNum);
        if ((kind != 'RLTS' && kind != 'RLIM') || t.target != kRotate) return;
        for (uint32_t i = 0; i < t.keyNum && f.good(); ++i) {
            f.need(small(key[i].value) && small(key[i].slope) && small(key[i].frame), "a texture turned without end", keys);
            // Two keys may share a frame: that is a jump. The game divides by any other distance.
            f.need(!i || key[i].frame == key[i - 1].frame || key[i].frame - key[i - 1].frame > 1e-3f, "keys out of order", keys);
        }
    }
}

void check_animation(File& f) {
    const uint32_t start = open(f, 'RLAN');
    const res::BinaryFileHeader& h = *f.at<res::BinaryFileHeader>(0);
    f.need(lyt::detail::TestFileVersion(h), "a version the game doesn't read", 6);
    bool any = false;
    Block b = {};
    for (uint32_t i = 0; i < h.dataBlocks && f.good() && next(f, b, i == 0, start); ++i) {
        if (b.kind != 'pai1') continue;
        any = true;
        const res::AnimationBlock& a = *f.at<res::AnimationBlock>(b.at);
        const uint64_t names = uint64_t{b.at} + sizeof(a), contents = uint64_t{b.at} + a.animContOffsetsOffset;
        for (uint32_t n = 0; n < a.fileNum && f.good(); ++n) f.text(names + f.at<u32>(names, a.fileNum)[n]);
        for (uint32_t c = 0; c < a.animContNum && f.good(); ++c) {
            const uint64_t content = b.at + uint64_t{f.at<u32>(contents, a.animContNum)[c]};
            const uint32_t infos = f.at<res::AnimationContent>(content)->num;
            const u32* const info_at = f.at<u32>(content + sizeof(res::AnimationContent), infos);
            for (uint32_t n = 0; n < infos && f.good(); ++n) {
                const uint64_t info = content + info_at[n];
                const res::AnimationInfo& track = *f.at<res::AnimationInfo>(info);
                const u32* const target_at = f.at<u32>(info + sizeof(track), track.num);
                for (uint32_t t = 0; t < track.num && f.good(); ++t) check_target(f, info + target_at[t], track.kind, a.fileNum);
            }
        }
    }
    f.need(any, "an animation without curves", 0);
}

// --- fonts ---

uint32_t offset(const void* pointer) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(pointer)); }

// Rebuild() makes pointers of the offsets in a block by the block's kind, so what the lists name must be such a block.
void is_block(File& f, uint32_t body, uint32_t kind) {
    const ut::BinaryFileHeader& h = *f.at<ut::BinaryFileHeader>(0);
    Block b = {};
    for (uint32_t i = 0; i < h.dataBlocks && f.good() && next(f, b, i == 0, h.headerSize); ++i)
        if (b.kind == kind && b.at + sizeof(ut::BinaryBlockHeader) == body) return;
    f.fail("an offset to a part that isn't one", body);
}

void check_font(File& f) {
    const uint32_t start = open(f, 'RFNT');
    const ut::BinaryFileHeader& h = *f.at<ut::BinaryFileHeader>(0);
    f.need(h.version == 0x102 || h.version == 0x104, "a version the game doesn't read", 6);
    f.need(h.dataBlocks >= 2, "a font without its parts", 14);
    uint32_t info_at = 0;
    Block b = {};
    for (uint32_t i = 0; i < h.dataBlocks && f.good() && next(f, b, i == 0, start); ++i) {
        const uint32_t body = b.at + sizeof(ut::BinaryBlockHeader);
        switch (b.kind) {
        case 'FINF': f.at<ut::FontInformation>(info_at = body); break;
        case 'TGLP': f.at<ut::FontTextureGlyph>(body); break;
        case 'CWDH': f.at<ut::FontWidth>(body); break;
        case 'CMAP': f.at<ut::FontCodeMap>(body); break;
        case 'GLGR': break;
        default: f.fail("a block that fonts don't have", b.at);
        }
    }
    f.need(info_at, "a font without its description", 0);
    const ut::FontInformation& info = *f.at<ut::FontInformation>(info_at);

    const uint32_t glyphs_at = offset(info.pGlyph);
    is_block(f, glyphs_at, 'TGLP');
    const ut::FontTextureGlyph& g = *f.at<ut::FontTextureGlyph>(glyphs_at);
    f.need(g.sheetNum && g.sheetRow && g.sheetLine && g.sheetWidth && g.sheetHeight, "sheets without a size", glyphs_at);
    f.need(g.sheetSize == gxb::kTextureRecord, "sheets that were not converted", glyphs_at);
    for (uint32_t i = 0; i < g.sheetNum && f.good(); ++i) {
        const uint64_t record = uint64_t{offset(g.sheetImage)} + i * gxb::kTextureRecord;
        f.need(gxb::is_texture_record(f.at<uint8_t[gxb::kTextureRecord]>(record)), "a sheet without a texture record", record);
    }
    const uint32_t glyphs = uint32_t{g.sheetRow} * g.sheetLine * g.sheetNum;
    f.need(info.alterCharIndex < glyphs, "the glyph for unknown characters isn't there", info_at);

    // The lists can't be longer than the file has blocks, or they go in circles.
    uint32_t left = h.dataBlocks;
    for (uint32_t at = offset(info.pWidth); at && f.good(); --left) {
        is_block(f, at, 'CWDH');
        const ut::FontWidth& w = *f.at<ut::FontWidth>(at);
        f.need(left, "a list without an end", at);
        f.need(w.indexBegin <= w.indexEnd, "a range that ends before it begins", at);
        f.at<ut::CharWidths>(uint64_t{at} + __builtin_offsetof(ut::FontWidth, widthTable), f.good() ? w.indexEnd - w.indexBegin + 1u : 0);
        at = offset(w.pNext);
    }
    left = h.dataBlocks;
    for (uint32_t at = offset(info.pMap); at && f.good(); --left) {
        is_block(f, at, 'CMAP');
        const ut::FontCodeMap& m = *f.at<ut::FontCodeMap>(at);
        f.need(left, "a list without an end", at);
        f.need(m.ccodeBegin <= m.ccodeEnd, "a range that ends before it begins", at);
        const uint64_t table = uint64_t{at} + __builtin_offsetof(ut::FontCodeMap, mapInfo);
        const uint32_t codes = f.good() ? m.ccodeEnd - m.ccodeBegin + 1u : 0;
        const u16* index = f.at<u16>(table);
        uint32_t count = 0, step = 1;
        switch (m.mappingMethod) {
        case 0: f.need(*index + codes <= glyphs, "a character without a glyph", at); break;
        case 1: count = codes; break;
        case 2: count = *index, step = 2, index = f.at<u16>(table + 2 * sizeof(u16)); break;  // {code, glyph}, sorted
        default: f.fail("characters listed in a way the game doesn't know", at);
        }
        if (count) f.at<uint8_t>(table, (count * step + step - 1) * sizeof(u16));
        for (uint32_t i = 0; i < count && f.good(); ++i)
            f.need(index[i * step] < glyphs || index[i * step] == 0xFFFF, "a character without a glyph", at);
        at = offset(m.pNext);
    }
}

template <void check(File&)>
const char* fault(const void* file, unsigned* where) {
    if (!file) return "the file is missing";
    File f(file, sizeof(ut::BinaryFileHeader));
    check(f);
    return f.fault(where);
}
}  // namespace

extern "C" {

const char* gxb_layout_fault(const void* file, unsigned* where) { return fault<check_layout>(file, where); }
const char* gxb_animation_fault(const void* file, unsigned* where) { return fault<check_animation>(file, where); }
const char* gxb_font_fault(const void* file, unsigned* where) { return fault<check_font>(file, where); }

void gxb_check_layout(const void* file) {
    unsigned where = 0;
    if (const char* what = gxb_layout_fault(file, &where)) gxb_fatal("layout %p, byte %u: %s", file, where, what);
}
void gxb_check_animation(const void* file) {
    unsigned where = 0;
    if (const char* what = gxb_animation_fault(file, &where)) gxb_fatal("layout animation %p, byte %u: %s", file, where, what);
}
void gxb_check_font(const void* file) {
    // Rebuild() has been here and left its mark.
    if (file && static_cast<const ut::BinaryFileHeader*>(file)->signature == 'RFNU') return;
    unsigned where = 0;
    if (const char* what = gxb_font_fault(file, &where)) gxb_fatal("font %p, byte %u: %s", file, where, what);
}

}  // extern "C"

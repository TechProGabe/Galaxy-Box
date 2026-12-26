// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reads the chip's tile registers back. Direct3D sets them when it makes the device and says nothing if it couldn't:
// it runs out of compression tags silently, for one. Register layout: xemu's nv2a_regs.h and RXDK's Direct3D source.
// Drawing engine's copy: Prime-X found the two can differ on a console.
#include "nv2a/nv2a.h"

namespace gxb {
namespace nv2a {

namespace {

// The memory controller's eight tiles, and PGRAPH's copy of them, which is what drawing uses.
constexpr uint32_t kMemory = 0x100240, kMemoryZ = 0x100300, kDrawing = 0x400900, kDrawingZ = 0x400980;
constexpr uint32_t kPage = 0x3FFF;   // tiles start and end on 16 KB; the limit's low bits don't always read back as ones

struct Words {
    uint32_t start, limit, pitch, z;
};
Words words_of(uint32_t (*reg)(uint32_t), uint32_t base, uint32_t z, uint32_t i) {
    return {reg(base + i * 16), reg(base + i * 16 + 4) | kPage, reg(base + i * 16 + 8) & 0xFFFF, reg(z + i * 4)};
}

}  // namespace

Tile read_tile(uint32_t (*reg)(uint32_t), uint32_t address, uint32_t bytes, uint32_t pitch) {
    Tile t = {};
    for (uint32_t i = 0; i < 8; i++) {
        const Words m = words_of(reg, kMemory, kMemoryZ, i);
        const uint32_t start = m.start & ~kPage;
        if (!(m.start & 1) || address < start || address > m.limit) continue;
        const Words d = words_of(reg, kDrawing, kDrawingZ, i);
        t.valid = true;
        t.whole = address + bytes - 1 <= m.limit && m.pitch == pitch;
        t.depth = m.start >> 1 & 1;
        t.compressed = m.z >> 31;
        t.drawing_agrees = d.start == m.start && d.limit == m.limit && d.pitch == m.pitch && d.z == m.z;
        t.index = static_cast<uint8_t>(i);
        break;
    }
    return t;
}

bool check_tiles(uint32_t (*reg)(uint32_t), const Surfaces& s) {
    bool good = true;
    const auto look = [&](const char* name, uint32_t address, uint32_t pitch, bool depth) {
        const Tile t = read_tile(reg, address, pitch * s.height, pitch);
        const bool ok = t.valid && t.whole && t.depth == depth && t.drawing_agrees && (!depth || t.compressed);
        if (t.valid)
            log_line("gpu: %s at %08x, pitch %u: tile %u%s%s%s%s", name, static_cast<unsigned>(address), static_cast<unsigned>(pitch), t.index,
                     t.whole ? "" : ", WRONG SIZE OR PITCH", t.depth == depth ? "" : ", WRONG KIND",
                     t.compressed ? ", compressed" : depth ? ", NOT COMPRESSED" : ", not compressed",
                     t.drawing_agrees ? "" : ", PGRAPH DISAGREES");
        else
            log_line("gpu: %s at %08x, pitch %u: NOT TILED", name, static_cast<unsigned>(address), static_cast<unsigned>(pitch));
        good = good && ok;
    };
    look("color", s.color, s.color_pitch, false);
    look("depth", s.depth, s.depth_pitch, true);
    return good;
}

}  // namespace nv2a
}  // namespace gxb

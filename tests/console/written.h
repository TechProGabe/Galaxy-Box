// SPDX-License-Identifier: GPL-3.0-or-later
//
// The console's graphics chip doesn't seem to see the processor's cache (docs/renderer.md, "Buffers and waits"): what the processor wrote has to
// be written back before the chip reads it. The made-up console has one memory for both, so it looks right here all the same. This looks at every
// texture, vertex and word that the chip reads, and notes what is still in the cache, with the function that wrote it. Textures and vertices only
// in pictures that are drawn. A write-back that comes after the words were pushed, but before the made-up chip runs them, isn't noticed.
#pragma once

#include <string>

#include "console.h"
#include "painter.h"

inline void look_for_unwritten(Console& k, painter::Painter& painter) {
    const auto look = [&k, &painter](u32 at, u32 bytes, const char* what) {
        const u32 who = k.cache.find(at, bytes);
        if (!who) return;
        const std::string name = k.name_of(who);
        ++painter.notes[std::string("the graphics chip reads ") + what + " still in the processor's cache, from " + name.substr(0, name.rfind('+'))];
    };
    Cpu::cache = &k.cache;
    painter.reads = look;
    k.gpu->reads = look;
}

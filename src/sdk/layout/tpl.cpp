// The Wii SDK's texture palettes (revolution/tpl.h). In converted data each header's `data` leads to a texture record
// (docs/texture-format.md), not to texels, and there are no color tables.
#include "sdk/gx/libc.h"  // first: Petari's stdint.h and size_t

#include <revolution/tpl.h>

#include "gxb/crash.h"
#include "gxb/texture.h"
#include "record.h"

namespace {
constexpr u32 kVersion = 2142000;

// An offset from the start of the file becomes a pointer.
template <typename T>
void bind(T*& pointer, void* base) {
    pointer = reinterpret_cast<T*>(static_cast<char*>(base) + reinterpret_cast<uintptr_t>(pointer));
}
}  // namespace

static_assert(gxb::kTextureRecord == sizeof(GxbTexture));
bool gxb::is_texture_record(const void* record) { return static_cast<const GxbTexture*>(record)->magic == GXB_TEX_MAGIC; }

extern "C" {

// TexMap::ReplaceImage calls this each time, so a file that has its pointers already is left alone.
void TPLBind(TPLPalettePtr file) {
    if (!file) gxb_fatal("tpl: a layout's texture is missing");
    if (file->descriptorArray == reinterpret_cast<TPLDescriptorPtr>(file + 1)) return;
    if (file->versionNumber != kVersion || !file->numDescriptors ||
        reinterpret_cast<uintptr_t>(file->descriptorArray) != sizeof(TPLPalette)) {
        gxb_fatal("tpl: not a texture file (%08x, %u textures)", static_cast<unsigned>(file->versionNumber),
                  static_cast<unsigned>(file->numDescriptors));
    }
    bind(file->descriptorArray, file);
    for (u32 i = 0; i < file->numDescriptors; ++i) {
        TPLDescriptor& entry = file->descriptorArray[i];
        if (entry.textureHeader) {
            bind(entry.textureHeader, file);
            // Several entries may share a header.
            if (!entry.textureHeader->unpacked) {
                bind(entry.textureHeader->data, file);
                entry.textureHeader->unpacked = 1;
                if (!gxb::is_texture_record(entry.textureHeader->data)) {
                    gxb_fatal("tpl: texture %u has no texture record", static_cast<unsigned>(i));
                }
            }
        }
        if (entry.CLUTHeader) {
            bind(entry.CLUTHeader, file);
            if (!entry.CLUTHeader->unpacked) {
                bind(entry.CLUTHeader->data, file);
                entry.CLUTHeader->unpacked = 1;
            }
        }
    }
}

TPLDescriptorPtr TPLGet(TPLPalettePtr file, u32 id) { return &file->descriptorArray[id % file->numDescriptors]; }

}  // extern "C"

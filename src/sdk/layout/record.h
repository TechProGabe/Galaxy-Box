// Between tpl.cpp and check.cpp, because Petari's nw4r headers and stddef.h (which gxb/texture.h needs) don't fit in one file.
#pragma once

namespace gxb {
constexpr unsigned kTextureRecord = 64;         // sizeof(GxbTexture)
bool is_texture_record(const void* record);
}  // namespace gxb

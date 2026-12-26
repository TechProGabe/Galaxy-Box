// What the patched nw4r classes call for the 2D menus: checks of their files, and glyphs gathered into large draws.
// src/sdk/layout/. docs/renderer.md, "2D".
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// --- check.cpp ---
// The game's code follows the offsets in a file without looking. These look first: they return only if the file is good, and
// otherwise end in a crash report that says what is wrong. Once, when a file is opened.
// A file's real length isn't known here, only the one it states. A file cut short is found earlier, by the pack's hashes.
void gxb_check_layout(const void* brlyt);
void gxb_check_animation(const void* brlan);
void gxb_check_font(const void* brfnt);       // one that was opened before is not checked again

// For the tests: NULL, or what is wrong. `where` gets the place in the file.
const char* gxb_layout_fault(const void* brlyt, unsigned* where);
const char* gxb_animation_fault(const void* brlan, unsigned* where);
const char* gxb_font_fault(const void* brfnt, unsigned* where);

// --- glyphs.cpp ---
// Characters wait here until something about the next one differs, so a line of text is one GXBegin and not one for each.
// Whoever changes GX state between two characters flushes first. TextWriterBase::Print ends with a flush, so nothing is ever
// left over for other code to trip on. `colors` is RGBA for the corners: left top, right top, left bottom, right bottom.
void gxb_glyph(float left, float top, float right, float bottom, float z, float s0, float t0, float s1, float t1, const void* colors);
void gxb_glyphs_flush(void);

#ifdef __cplusplus
}
#endif

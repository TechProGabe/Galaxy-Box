// SPDX-License-Identifier: GPL-3.0-or-later
//
// Opens and draws layouts through the game's own nw4r and J2D classes, as LayoutManager and ScreenPreserver do, and stands in
// for the few functions those call that need the rest of the game. Compiled with the game's flags.
#include <Game/Screen/CustomTagProcessor.hpp>
#include <Game/Screen/ReplaceTagProcessor.hpp>
#include <Game/System/Language.hpp>
#include <Game/Util/MemoryUtil.hpp>
#include <Game/Util/MessageUtil.hpp>
#include <Game/Util/SoundUtil.hpp>
#include <Game/Util/StringUtil.hpp>
#include <Game/Util/SystemUtil.hpp>
#include <JSystem/J2DGraph/J2DManage.hpp>
#include <JSystem/J2DGraph/J2DOrthoGraph.hpp>
#include <JSystem/J2DGraph/J2DPicture.hpp>
#include <JSystem/JKernel/JKRFileLoader.hpp>
#include <JSystem/JUtility/JUTPalette.hpp>
#include <nw4r/lyt/animation.h>
#include <nw4r/lyt/drawInfo.h>
#include <nw4r/lyt/layout.h>
#include <nw4r/lyt/material.h>
#include <nw4r/lyt/resourceAccessor.h>
#include <nw4r/lyt/textBox.h>
#include <nw4r/ut/ResFont.h>
#include <revolution/gx.h>
#include <revolution/mem.h>

#include "bridge.h"

extern "C" {
void* malloc(__SIZE_TYPE__);
void free(void*);
int vsnprintf(char*, __SIZE_TYPE__, const char*, __builtin_va_list);
void (*b_stop)(const char* message);

__attribute__((noreturn)) void gxb_fatal(const char* format, ...) {
    static char text[512];
    __builtin_va_list args;
    __builtin_va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    __builtin_va_end(args);
    b_stop(text);
    __builtin_trap();
}
}

namespace {
namespace lyt = nw4r::lyt;

const BridgeFile* files;
int file_count;
nw4r::ut::ResFont picture_font;

struct Archive : lyt::ResourceAccessor {
    virtual void* GetResource(lyt::ResType kind, const char* name, u32*) {
        for (int i = 0; i < file_count; ++i)
            if (files[i].kind == kind && !strcmp(files[i].name, name)) return files[i].data;
        return nullptr;
    }
};

struct Layout {
    Archive archive;
    lyt::Layout layout;
    lyt::DrawInfo info;
};
Layout& of(void* layout) { return *static_cast<Layout*>(layout); }
lyt::TextBox* text_box(void* layout, const char* pane) {
    return static_cast<lyt::TextBox*>(of(layout).layout.mpRootPane->FindPaneByName(pane, true));
}

// --- memory: each block with its size in front ---
unsigned blocks, bytes;
struct Head { u64 size, pad; };
MEMAllocator allocator;

}  // namespace

extern "C" {

void* MEMAllocFromAllocator(MEMAllocator*, u32 size) {
    Head* const h = static_cast<Head*>(malloc(sizeof(Head) + size));
    h->size = size;
    ++blocks, bytes += size;
    __builtin_memset(h + 1, 0xCD, size);  // what the game's heap leaves there
    return h + 1;
}
void MEMFreeToAllocator(MEMAllocator*, void* memory) {
    Head* const h = static_cast<Head*>(memory) - 1;
    --blocks, bytes -= static_cast<unsigned>(h->size);
    free(h);
}
unsigned b_blocks() { return blocks; }
unsigned b_bytes() { return bytes; }

void b_archive(const BridgeFile* list, int count) { files = list, file_count = count; }

void* b_layout(const void* brlyt) {
    lyt::Layout::mspAllocator = &allocator;
    Layout* const l = new (malloc(sizeof(Layout))) Layout;
    l->layout.Build(brlyt, &l->archive);
    // LayoutManager::initDrawInfo
    nw4r::math::MTX34 same;
    PSMTXIdentity(same);
    l->info.mViewMtx = same;
    l->info.SetMultipleViewMtxOnDraw(true);
    l->info.mViewRect = l->layout.GetLayoutRect();
    l->info.SetLocationAdjust(true);
    return l;
}
void b_free(void* layout) {
    of(layout).~Layout();
    free(layout);
}
void* b_animation(void* layout, const void* brlan) {
    lyt::AnimTransform* const a = of(layout).layout.CreateAnimTransform(brlan, &of(layout).archive);
    of(layout).layout.BindAnimation(a);
    return a;
}
void b_frame(void* animation, float frame) { static_cast<lyt::AnimTransform*>(animation)->mFrame = frame; }

void b_calculate(void* layout, int wide) {  // LayoutManager::calcAnim
    nw4r::math::VEC2 scale;
    scale.x = wide ? 0.75f : 1.0f;
    scale.y = 1.0f;
    of(layout).info.SetLocationAdjustScale(scale);
    of(layout).layout.Animate(0);
    of(layout).layout.CalculateMtx(of(layout).info);
}
void b_draw(void* layout, int height) {  // LayoutManager::draw, with MR::setupDrawForNW4RLayout
    Mtx44 projection;
    C_MTXOrtho(projection, height * 0.5f, height * -0.5f, -304.0f, 304.0f, -1000.0f, 1000.0f);
    GXSetProjection(projection, GX_ORTHOGRAPHIC);
    GXSetCullMode(GX_CULL_NONE);
    GXSetZMode(GX_FALSE, GX_NEVER, GX_FALSE);
    of(layout).layout.Draw(of(layout).info);
}

int b_find(void* layout, const char* pane) { return of(layout).layout.mpRootPane->FindPaneByName(pane, true) != nullptr; }
int b_text(void* layout, const char* pane, const unsigned short* text, int length) {
    return text_box(layout, pane)->SetString(reinterpret_cast<const wchar_t*>(text), 0, static_cast<u16>(length));
}
void b_tags(void* layout, const char* pane, int index, int number) {
    lyt::TextBox* const box = text_box(layout, pane);
    CustomTagProcessor* const tags = new (malloc(sizeof(CustomTagProcessor))) CustomTagProcessor(box);
    tags->setArgNumber(number, index);
    box->SetTagProcessor(tags);
}
void b_picture_font(void* brfnt) {
    if (brfnt) picture_font.SetResource(brfnt);
    else picture_font.RemoveResource();
}
void b_alternate(const char* name, int code) {
    for (int i = 0; i < file_count; ++i) {
        if (files[i].kind != 'font' || strcmp(files[i].name, name)) continue;
        nw4r::ut::ResFont font;
        font.SetResource(files[i].data);
        font.SetAlternateChar(static_cast<u16>(code));
        font.RemoveResource();
    }
}

static void simple(J2DOrthoGraph& graph, float width, float height) {  // J2DOrthoGraphSimple
    graph.setOrtho(0.0f, 0.0f, width, height, -30000.0f, 30000.0f);
    graph.setPort();
}
void b_fill(float x, float y, float w, float h, const unsigned c[4], float width, float height) {
    J2DOrthoGraph graph(0.0f, 0.0f, 640.0f, height, -30000.0f, 30000.0f);
    simple(graph, width, height);
    graph.setColor(JUtility::TColor(c[0]), JUtility::TColor(c[1]), JUtility::TColor(c[2]), JUtility::TColor(c[3]));
    graph.fillBox(x, y, w, h);
}
void b_picture(const void* timg, float x, float y, float w, float h, unsigned char alpha, float width, float height) {
    J2DOrthoGraph graph(0.0f, 0.0f, 640.0f, height, -30000.0f, 30000.0f);
    simple(graph, width, height);
    JUTTexture texture(static_cast<const ResTIMG*>(timg), static_cast<u8>(0));
    J2DPicture picture(&texture);
    picture.setAlpha(alpha);
    picture.draw(x, y, w, h, false, false, false);
}

#define SIZE(name) {#name, sizeof(name)}
const BridgeSize b_sizes[] = {
    SIZE(lyt::res::Pane), SIZE(lyt::res::Picture), SIZE(lyt::res::TextBox), SIZE(lyt::res::Window), SIZE(lyt::res::Material),
    SIZE(nw4r::ut::FontInformation), SIZE(nw4r::ut::FontTextureGlyph), SIZE(TPLHeader), SIZE(TPLPalette), {nullptr, 0}};

// --- stand-ins ---

void DCFlushRange(void*, u32) {}
void OSRegisterVersion(const char*) {}
void PSMTXRotRad(Mtx m, char axis, f32 radians) { PSMTXRotTrig(m, axis, __builtin_sinf(radians), __builtin_cosf(radians)); }  // Overwrite.cpp
int gxb_swprintf(wchar_t* out, size_t, const wchar_t* format, ...) {
    // Only what CustomTagProcessor::exeNumberGroup ends with: %d.
    (void)format;
    __builtin_va_list args;
    __builtin_va_start(args, format);
    int number = __builtin_va_arg(args, int), length = 0;
    __builtin_va_end(args);
    wchar_t digits[12];
    do digits[length++] = static_cast<wchar_t>('0' + number % 10); while (number /= 10);
    for (int i = 0; i < length; ++i) out[i] = digits[length - 1 - i];
    out[length] = 0;
    return length;
}
size_t wcslen(const wchar_t* text) {
    size_t n = 0;
    while (text[n]) ++n;
    return n;
}
}  // extern "C"

// lyt_pane.cpp and lyt_resourceAccessor.cpp are the game's; these are the rest of JSystem and Game.
void* operator new(__SIZE_TYPE__ size) { return malloc(size); }
void* operator new[](__SIZE_TYPE__ size) { return malloc(size); }
void* operator new[](__SIZE_TYPE__ size, int) { return malloc(size); }
void operator delete(void* memory) noexcept { free(memory); }
void operator delete[](void* memory) noexcept { free(memory); }

void JUTPalette::storeTLUT(_GXTlut, ResTLUT*) {}
void JUTPalette::storeTLUT(_GXTlut, _GXTlutFmt, JUTTransparency, u16, void*) {}
bool JUTPalette::load() { return false; }
void* J2DDataManage::get(const char*) { return nullptr; }
void* JKRFileLoader::getGlbResource(const char*, JKRFileLoader*) { return nullptr; }

namespace nw4r { namespace lyt { Pane::Pane() {} } }  // nobody makes a pane without a file
JUtility::TColor& JUtility::TColor::operator=(const TColor& other) { __builtin_memcpy(this, &other, sizeof other); return *this; }

namespace {
// Without tags, or up to the end with the tags' own words. A tag is 0x1A and then a byte with the size of all of it.
s32 text_length(const wchar_t* text, bool with_tags) {
    s32 n = 0;
    const wchar_t* at = text;
    while (*at) {
        if (*at == 0x1A) at += *reinterpret_cast<const u8*>(at + 1) / 2;
        else ++at, ++n;
    }
    return with_tags ? static_cast<s32>(at - text) : n;
}
}  // namespace

namespace MR {
void copyMemory(void* to, const void* from, u32 size) { __builtin_memcpy(to, from, size); }
void copyString(wchar_t* to, const wchar_t* from, u32) { __builtin_memcpy(to, from, (wcslen(from) + 1) * sizeof(wchar_t)); }
u32 getLanguage() { return LANGUAGE_USENGLISH; }
bool isPlayerLuigi() { return false; }
nw4r::ut::Font* getNumberFontNW4R() { return &picture_font; }
nw4r::ut::Font* getPictureFontNW4R() { return &picture_font; }
const wchar_t* getGameMessageDirect(const char*) { return L""; }
int convertUTF16ToASCII(char* to, const wchar_t*, s32) { return *to = 0; }
void makeRaceBestTimeString(wchar_t* to, int) { *to = 0; }
void makeRaceCurrentTimeString(wchar_t* to) { *to = 0; }
JAISoundHandle* startSystemSE(const char*, s32, s32) { return nullptr; }
bool isMessageEditorNextTag(const wchar_t*) { return false; }
int getStringLengthWithMessageTag(const wchar_t* text) { return text_length(text, true); }
s32 countMessageChar(const wchar_t* text) { return text_length(text, false); }
}  // namespace MR

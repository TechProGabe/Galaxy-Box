// SPDX-License-Identifier: GPL-3.0-only
//
// The options with the game's window, button, letters and sounds, and the row in the pause menu (gxb/skin.h). Built with the game's
// headers.
//
// The game has two question windows ("yes" and "no") that lie idle while a screen of ours can be open: the one that asks about saving,
// loaded with the system files and never gone, and in the pause menu the one that asks whether to leave. The options are drawn with the
// first, the pause menu's row with a button of the second. Both start the window's own animations, so it comes and goes as always.
//
// What a window looks like for us is set for one drawing and put back: sizes, words, places. What its animations have changed is set
// anew by SysInfoWindow::appear(), which starts them from the beginning. So the game's next question looks as it should.
//
// Panes are found by the names that the game's code asks for, and below them by what they are, not by their names.
#ifndef GXB_HOST
#include "Game/AudioLib/AudWrap.hpp"
#include "Game/Screen/ButtonPaneController.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/PauseMenu.hpp"
#include "Game/Screen/SysInfoWindow.hpp"
#include "Game/System/GameSequenceDirector.hpp"
#include "Game/System/GameSequenceFunction.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemObjHolder.hpp"
#include "Game/System/SaveDataHandleSequence.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include <JSystem/JKernel/JKRHeap.hpp>
#include <cstdio>
#include <cstring>
#include <nw4r/lyt/layout.h>
#include <nw4r/lyt/pane.h>
#include <nw4r/lyt/picture.h>
#include <nw4r/lyt/textBox.h>
#include <nw4r/lyt/window.h>
#include <nw4r/ut/TextWriterBase.h>

#include "gxb/frame.h"
#include "gxb/language.h"
#include "gxb/log.h"
#include "gxb/options.h"
#include "gxb/prompts.h"
#include "gxb/skin.h"
#include "gxb/skip.h"

namespace {

using nw4r::lyt::Pane;
using nw4r::lyt::PaneList;
using nw4r::lyt::TextBox;
using nw4r::lyt::Window;

const char kFrame[] = "WinInfoWindow", kInside[] = "InfoWindow", kButton[] = "Left", kButtonBox[] = "BoxLeft";

template <typename F>
void each(Pane* pane, const F& f) {
    f(pane);
    PaneList& children = pane->GetChildList();
    for (PaneList::Iterator it = children.GetBeginIter(); it != children.GetEndIter(); ++it) each(&*it, f);
}

template <typename T>
T* last_of(Pane* pane) {
    T* found = nullptr;
    each(pane, [&](Pane* p) {
        if (T* const as = nw4r::ut::DynamicCast<T*>(p)) found = as;
    });
    return found;
}

// Where a pane has ended up: x' = xx * x + x0, y' = yy * y + y0. The game's windows are never turned.
struct Place {
    f32 xx, x0, yy, y0;
};
f32 (*matrix(Pane* pane))[4] { return reinterpret_cast<f32(*)[4]>(&pane->mGlbMtx._00); }
Place place_of(Pane* pane) {
    const f32(*const m)[4] = matrix(pane);
    return {m[0][0], m[0][3], m[1][1], m[1][3]};
}
bool stands(const Place& p) { return p.xx > 0.01f && p.yy > 0.01f; }
Place centered(const Place& p) { return {p.xx, 0.0f, p.yy, 0.0f}; }
void put(Pane* pane, const Place& p) {
    f32(*const m)[4] = matrix(pane);
    m[0][0] = p.xx, m[0][1] = 0.0f, m[0][3] = p.x0;
    m[1][0] = 0.0f, m[1][1] = p.yy, m[1][3] = p.y0;
}
// Scaled first, moved then
void move(Pane* tree, f32 sx, f32 sy, f32 dx, f32 dy) {
    each(tree, [&](Pane* pane) {
        f32(*const m)[4] = matrix(pane);
        for (int i = 0; i < 4; ++i) m[0][i] *= sx, m[1][i] *= sy;
        m[0][3] += dx, m[1][3] += dy;
    });
}

// Returns how many. The last place of `to` is for the 0
u16 letters_of(wchar_t* to, int room, const char* words, int bytes) {
    int n = 0;
    for (const char* const end = words + bytes; words < end && n + 1 < room && *words; ++n) {
        const unsigned char letter = gxb::options_letter(words);
        to[n] = letter == 0xA0 ? L' ' : letter;  // the one at which no line breaks, which the game's font need not have
    }
    to[n] = 0;
    return static_cast<u16>(n);
}

// Our words in one of the game's text panes, which gets its own back at the end.
class Words {
public:
    explicit Words(TextBox* box)
        : box_(box), text_(box->mTextBuf), length_(box->mTextLen), letters_(box->mFontSize), size_(box->mSize), color_{box->mTextColors[0], box->mTextColors[1]},
          at_(box->mTextPosition), gap_(box->mCharSpace), alignment_(box->mBitsu8) {}
    ~Words() {
        box_->mTextBuf = text_, box_->mTextLen = length_, box_->mFontSize = letters_, box_->mSize = size_;
        box_->mTextColors[0] = color_[0], box_->mTextColors[1] = color_[1];
        box_->mTextPosition = at_, box_->mCharSpace = gap_, box_->mBitsu8 = alignment_;
    }
    // `length` in bytes of UTF-8
    void set(const char* words, int length) {
        box_->mTextLen = letters_of(buffer_, kMost, words, length);
        box_->mTextBuf = buffer_;
    }

protected:
    static constexpr int kMost = 96;
    TextBox* const box_;

private:
    wchar_t* const text_;
    const u16 length_;
    const nw4r::lyt::Size letters_, size_;
    const nw4r::ut::Color color_[2];
    const u8 at_;
    const f32 gap_;
    const u8 alignment_;
    wchar_t buffer_[kMost];
};

// All of a window's button, made `wide` and `high` units, with its middle at x, y of `window`. `rest` and `window_rest` are where the
// button's box and that window stand when nothing moves: sizes come from there, so what an animation does to either stays to be seen.
// The caller draws, then gives the sizes back. The box, where the button feels the pointer, gets as wide by its matrix: that is made anew
// for each picture anyway.
void stretch(Pane* button, Pane* box, const Place& rest, const Place& window, const Place& window_rest, f32 x, f32 y, f32 wide, f32 high) {
    const f32 scale = high * window_rest.yy / (box->mSize.height * rest.yy);
    // How many of the box's own units are missing. The middle piece takes them, and the ends move
    const f32 extra = wide * window_rest.xx / (rest.xx * scale) - box->mSize.width;
    const f32 now = place_of(box).xx, half = extra * now * 0.5f;
    each(button, [&](Pane* pane) {
        nw4r::lyt::Picture* const picture = nw4r::ut::DynamicCast<nw4r::lyt::Picture*>(pane);
        if (!picture) return;
        f32* const across = matrix(picture)[0];
        const int side = picture->mBasePosition % 3;  // 0 hangs at its left edge, so it is the right end
        if (side == 1) picture->mSize.width += across[0] != 0.0f ? extra * now / across[0] : 0.0f;
        else across[3] += side == 0 ? half : -half;
    });
    if (!nw4r::ut::DynamicCast<nw4r::lyt::Picture*>(box)) matrix(box)[0][0] *= 1.0f + extra / box->mSize.width;
    const f32 sx = scale * window.xx / window_rest.xx, sy = scale * window.yy / window_rest.yy;
    move(button, sx, sy, window.x0 + x * window.xx - rest.x0 * sx, window.y0 + y * window.yy - rest.y0 * sy);
}
void unstretch(Pane* button, const f32* widths) {
    each(button, [&](Pane* pane) { pane->mSize.width = *widths++; });
}
constexpr int kButtonPanes = 64;
bool widths_of(Pane* button, f32* widths) {
    int n = 0;
    each(button, [&](Pane* pane) {
        if (n < kButtonPanes) widths[n] = pane->mSize.width;
        ++n;
    });
    return n <= kButtonPanes;
}
void show_all(Pane* tree) {
    each(tree, [](Pane* pane) { pane->SetVisible(true); });
}

// The window that asks about saving, if the game has it and doesn't use it.
SysInfoWindow* idle_window() {
    GameSystem* const system = SingletonHolder<GameSystem>::get();
    if (!system || !system->isDoneLoadSystemArchive() || !system->mSequenceDirector) return nullptr;
    const SaveDataHandleSequence* const save = system->mSequenceDirector->mSaveDataHandleSequence;
    SysInfoWindow* const window = save ? save->mSysInfoWindowConfirm : nullptr;
    if (!window || !MR::isDead(window) || GameSequenceFunction::isActiveSaveDataHandleSequence()) return nullptr;
    return window;
}

// One of a window's buttons, alone and with other words, after calcAnim(). In units of a layout.
struct Button {
    SysInfoWindow* window;
    Pane *pane, *box;
    Place rest;
};
void draw_button(const Button& button, const wchar_t* words, u16 length, f32 x, f32 y, f32 wide, f32 high) {
    f32 widths[kButtonPanes];
    widths_of(button.pane, widths);
    const Place whole = {button.rest.xx / button.rest.yy, 0.0f, 1.0f, 0.0f};  // on a wide picture the game makes its buttons narrower
    stretch(button.pane, button.box, button.rest, whole, whole, x, y, wide, high);
    MR::setupDrawForNW4RLayout(1.0f, true);
    // The letters and their shadow
    TextBox* texts[4];
    int count = 0;
    each(button.pane, [&](Pane* pane) {
        if (TextBox* const box = nw4r::ut::DynamicCast<TextBox*>(pane)) {
            if (count < 4) texts[count++] = box;
        }
    });
    wchar_t* before[4];
    u16 lengths[4];
    for (int i = 0; i < count; ++i) {
        before[i] = texts[i]->mTextBuf, lengths[i] = texts[i]->mTextLen;
        texts[i]->mTextBuf = const_cast<wchar_t*>(words), texts[i]->mTextLen = length;
        // Or longer words than the game's break into two lines. In the middle, it stays there; unstretch() gives it back
        if (texts[i]->mBasePosition % 3 == 1) texts[i]->mSize.width *= 2.0f;
    }
    button.pane->Draw(button.window->getLayoutManager()->mDrawInfo);
    for (int i = 0; i < count; ++i) texts[i]->mTextBuf = before[i], texts[i]->mTextLen = lengths[i];
    unstretch(button.pane, widths);
}

// --- the options -------------------------------------------------------------------------------------------------------------

struct Skin {
    SysInfoWindow* window;
    LayoutManager* layout;
    Pane *frame, *button, *box;
    Window* main;    // the frame itself. The one behind it, if there is one, is its shadow
    TextBox* words;
    Place rest, box_rest;  // of the main window and the button's box, when they have come up
    const gxb::Options* options;
    int cursor, page;
    bool open, picked;  // picked: the button has to say so, once it is there
};
Skin skin;

// In units of a layout: 608 across and 456 down, y goes up, the middle is 0. All inside the borders that a TV may hide.
constexpr f32 kWide = 520.0f, kHigh = 388.0f, kEdge = 222.0f;
constexpr f32 kMark = 446.0f;  // of the marked row at first. Lit up, the game's button is some 50 units wider, which has to stay inside the frame
constexpr f32 kTitleY = 158.0f, kFirstY = 116.0f, kStep = 33.0f, kHelpY = -108.0f, kLine = 21.0f, kHintY = -170.0f;
constexpr int kFit = 7;
struct Letters {
    f32 wide, high;
};
constexpr Letters kTitle = {22.0f, 32.0f}, kRow = {19.0f, 25.0f}, kSmall = {15.0f, 20.0f};
constexpr u32 kWhite = 0xFFFFFFFFu, kGrey = 0xB4BED2FFu;

class Page : Words {
public:
    Page(TextBox* box, const Place& window, const nw4r::lyt::DrawInfo& info) : Words(box), window_(window), info_(info) { box->mCharSpace = 0.0f, box->mBitsu8 &= 1; }
    // side: 0 begins at x, 1 has its middle there, 2 ends there. `middle` is the line's middle
    void line(f32 x, f32 middle, int side, const Letters& letters, u32 rgba, const char* words, int length = kMost) {
        set(words, length);
        const f32 wide = 600.0f;
        box_->mFontSize = nw4r::lyt::Size(letters.wide, letters.high);
        box_->mSize = nw4r::lyt::Size(wide, letters.high + 8.0f);
        box_->mTextColors[0] = box_->mTextColors[1] = nw4r::ut::Color(rgba);
        box_->SetTextPositionH(static_cast<u8>(side)), box_->SetTextPositionV(1);
        // The pane hangs at one of nine points; the text is wanted around the pane's middle
        const f32 from_x = x + (side == 0 ? 0.5f : side == 1 ? 0.0f : -0.5f) * wide;
        const int across = box_->mBasePosition % 3, down = box_->mBasePosition / 3;
        const f32 px = from_x + (across - 1) * 0.5f * wide, py = middle - (down - 1) * 0.5f * box_->mSize.height;
        put(box_, {window_.xx, window_.x0 + px * window_.xx, window_.yy, window_.y0 + py * window_.yy});
        box_->DrawSelf(info_);
    }
    // The same, made narrower if it is wider than `room`
    void within(f32 room, f32 x, f32 middle, int side, const Letters& letters, u32 rgba, const char* words) {
        const f32 wide = width(letters, words);
        line(x, middle, side, {wide > room ? letters.wide * room / wide : letters.wide, letters.high}, rgba, words);
    }
    f32 width(const Letters& letters, const char* words, int length = kMost) {
        set(words, length);
        nw4r::ut::TextWriterBase<wchar_t> writer;
        writer.SetFont(*box_->mpFont);
        writer.SetFontSize(letters.wide, letters.high);
        return writer.CalcStringWidth(box_->mTextBuf, box_->mTextLen);
    }

private:
    const Place window_;
    const nw4r::lyt::DrawInfo& info_;
};

// How many letters of `words` make a line that fits, broken at a space
int fits(Page& page, const char* words, f32 wide) {
    int whole = static_cast<int>(strlen(words));
    while (page.width(kSmall, words, whole) > wide) {
        int shorter = whole - 1;
        while (shorter > 0 && words[shorter] != ' ') --shorter;
        if (shorter <= 0) break;  // one long word
        whole = shorter;
    }
    return whole;
}

// The true edge of what the game draws, while the picture's size or place is being set
void picture_edge() {
    const int wide = MR::getFrameBufferWidth(), high = static_cast<int>(MR::getScreenHeight());
    const auto fill = [](int left, int top, int right, int bottom) {
        MR::fillScreenArea(TVec2s(static_cast<s16>(left), static_cast<s16>(top)), TVec2s(static_cast<s16>(right), static_cast<s16>(bottom)));
    };
    const GXColor green = {0x4C, 0xD9, 0x64, 0xFF};
    MR::fillScreenSetup(green);
    GXSetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
    fill(0, 0, wide, 2), fill(0, high - 2, wide, high), fill(0, 0, 2, high), fill(wide - 2, 0, wide, high);
}

void draw_page(Page& page, const gxb::Options& options, int first, int count, f32 step) {
    const gxb::OptionsWords& words = gxb::options_words(gxb_language());
    const int chosen = options.row(options.cursor()), here = gxb::options_page(chosen);
    page.line(-kEdge - 8.0f, kTitleY, 0, kTitle, kWhite, words.title);
    // The pages' names have what the title leaves, in any font
    constexpr f32 kGap = 14.0f;
    f32 x = kEdge + 8.0f, wanted = 0.0f;
    for (const char* name : words.pages) wanted += page.width(kSmall, name);
    const f32 room = 2.0f * x - page.width(kTitle, words.title) - 4.0f * kGap;
    const Letters letters = {wanted > room ? kSmall.wide * room / wanted : kSmall.wide, kSmall.high};
    for (int i = 3; i >= 0; --i) {
        page.line(x, kTitleY - 2.0f, 2, letters, i == here ? kWhite : kGrey & 0xFFFFFF80u, words.pages[i]);
        x -= page.width(letters, words.pages[i]) + kGap;
    }

    for (int i = 0; i < count; ++i) {
        const int row = options.row(first + i);
        const f32 y = kFirstY - static_cast<f32>(i) * step;
        const bool selected = first + i == options.cursor();
        char value[24], shown[32];
        gxb::options_value(value, sizeof value, options, row);
        snprintf(shown, sizeof shown, selected && row < GXB_SETTINGS ? "< %s >" : "%s", value);
        page.line(kEdge, y, 2, kRow, kWhite, shown);
        page.within(2.0f * kEdge - page.width(kRow, shown) - kGap, -kEdge, y, 0, kRow, kWhite, gxb::options_label(row));
    }

    if (here == static_cast<int>(gxb::SettingPage::kSystem)) {
        const f32 under = kFirstY - static_cast<f32>(count) * step - 4.0f, above = kHelpY + 3.25f * kLine;  // the help can have two lines
        const f32 y = under > above ? under : above;
        for (int i = 0; i < 3; ++i) page.line(0.0f, y - static_cast<f32>(i) * kLine, 1, kSmall, kGrey, words.thanks[i]);
    }

    const char* when = "";
    const char* help = gxb::options_help(chosen, when);
    f32 y = kHelpY;
    if (fits(page, help, 2.0f * kEdge) == static_cast<int>(strlen(help))) y -= 0.5f * kLine;
    for (int i = 0; i < 2 && *help; ++i, y -= kLine) {
        const int length = fits(page, help, 2.0f * kEdge);
        page.line(-kEdge, y, 0, kSmall, kWhite, help, length);
        help += length;
        while (*help == ' ') ++help;
    }
    page.within(2.0f * kEdge, -kEdge, y, 0, kSmall, kGrey, gxb_settings_problems() ? words.repaired : when);
    page.within(2.0f * kEdge, kEdge, kHintY, 2, kSmall, kGrey, options.is_saving() ? words.saving : words.keys);
}

// --- "Hold Start to skip" ----------------------------------------------------------------------------------------------------

// White words with a shadow, as the game writes a galaxy's name, and its picture of Start. They come and go softly at the bottom right, inside the
// borders that a TV may hide. While Start is held they turn gold from the left. Written with the text pane of the window that asks about saving,
// which is away and stays away: only its pane is drawn.
bool hinted;

void draw_hint() {
    static f32 seen;       // 0 to 1
    static int filled;     // of the last picture that had any, for while it goes
    const int part = gxb_skip_hint();
    if (gxb_frame_held()) return;
    if (gxb_skip_fast()) MR::fillScreen(GXColor{0, 0, 0, 255});
    if (part >= 0) filled = part;
    const f32 change = 0.09f * static_cast<f32>(gxb_frame_due_steps());
    seen = part >= 0 ? (seen + change < 1.0f ? seen + change : 1.0f) : (seen > change ? seen - change : 0.0f);
    SysInfoWindow* const window = seen > 0.0f ? idle_window() : nullptr;
    if (!window) return;
    LayoutManager* const layout = window->getLayoutManager();
    Pane* const inside = layout->mLayout->mpRootPane->FindPaneByName(kInside, true);
    TextBox* const box = inside ? last_of<TextBox>(inside) : nullptr;
    nw4r::ut::Font* const symbols = MR::getPictureFontNW4R();
    if (!box || !box->mpFont || !box->mpMaterial || !symbols) return;

    constexpr Letters kHint = {25.5f, 34.5f}, kSymbol = {37.5f, 37.5f};
    constexpr f32 kRight = 236.0f, kMiddle = -160.0f, kGap = 7.0f;
    static constexpr char kStart[] = {GXB_PROMPT_CHAR_PLUS, 0};
    const nw4r::lyt::DrawInfo& info = layout->mDrawInfo;
    const f32 narrow = info.IsLocationAdjust() ? info.GetLocationAdjustScale().x : 1.0f;  // on a wide picture, as the game's own words
    nw4r::ut::Font* const letters = const_cast<nw4r::ut::Font*>(box->mpFont);
    const u8 alpha = box->mGlbAlpha;
    // The window's words are dark: its material turns white into that
    nw4r::lyt::Material* const material = box->mpMaterial;
    const GXColorS10 darkest = material->GetTevColor(0), brightest = material->GetTevColor(1);
    material->SetTevColor(0, GXColorS10{0, 0, 0, 0});
    material->SetTevColor(1, GXColorS10{255, 255, 255, 255});
    MR::setupDrawForNW4RLayout(1.0f, true);
    {
        Page page(box, {narrow, kRight, 1.0f, kMiddle}, info);
        const gxb::OptionsWords& words = gxb::options_words(gxb_language_of_game());
        box->mpFont = symbols;
        const f32 symbol = page.width(kSymbol, kStart);
        box->mpFont = letters;
        // Narrower if it would come nearer to the left edge than to the right one: French needs twice as many letters as English
        const f32 room = 2.0f * kRight - symbol - 2.0f * kGap, needs = page.width(kHint, words.hold) + page.width(kHint, words.to_skip);
        const Letters hint = {needs > room ? kHint.wide * room / needs : kHint.wide, kHint.high};
        const f32 last = page.width(hint, words.to_skip), first = page.width(hint, words.hold);
        const f32 wide = first + symbol + last + 2.0f * kGap;
        const auto write = [&](f32 x, f32 y, u32 color, bool shadow) {
            page.line(x, y, 2, hint, color, words.to_skip);
            page.line(x - wide, y, 0, hint, color, words.hold);
            if (shadow) return;
            box->mpFont = symbols;
            page.line(x - last - kGap, y, 2, kSymbol, kWhite, kStart);
            box->mpFont = letters;
        };
        box->mGlbAlpha = static_cast<u8>(200.0f * seen);
        write(3.0f, -3.0f, 0x000000FFu, true);
        box->mGlbAlpha = static_cast<u8>(255.0f * seen);
        write(0.0f, 0.0f, kWhite, false);
        if (filled) {
            u32 x, y, across, high;
            GXGetScissor(&x, &y, &across, &high);
            const f32 to = kRight - wide * narrow * (1.0f - static_cast<f32>(filled) * 0.01f);
            GXSetScissor(0, 0, static_cast<u32>((0.5f + to / 608.0f) * static_cast<f32>(MR::getFrameBufferWidth())), static_cast<u32>(MR::getScreenHeight()));
            write(0.0f, 0.0f, 0xFFD23CFFu, false);
            GXSetScissor(x, y, across, high);
        }
    }
    material->SetTevColor(0, darkest);
    material->SetTevColor(1, brightest);
    box->mGlbAlpha = alpha;
    hinted = true;
}

// --- what the options do ---------------------------------------------------------------------------------------------------

void start(const char* animation) {
    static const char* const kPanes[] = {kFrame, kInside, kButton};
    for (const char* pane : kPanes) MR::startPaneAnim(skin.window, pane, animation, 0);
}

// The game's sound: its volumes, fades and new sounds are worked out once a step, and there is none
void sound(int steps) {
    GameSystem* const system = SingletonHolder<GameSystem>::get();
    for (; steps > 0; --steps) system->mObjHolder->updateAudioSystem();
}

}  // namespace

extern "C" {

int gxb_skin_open() {
    skin = Skin();
    SysInfoWindow* const window = idle_window();
    if (!window) return 0;
    skin.window = window, skin.layout = window->getLayoutManager();
    Pane* const root = skin.layout->mLayout->mpRootPane;
    skin.frame = root->FindPaneByName(kFrame, true);
    skin.button = root->FindPaneByName(kButton, true);
    skin.box = root->FindPaneByName(kButtonBox, true);
    Pane* const inside = root->FindPaneByName(kInside, true);
    if (skin.frame) skin.main = last_of<Window>(skin.frame);
    if (inside) skin.words = last_of<TextBox>(inside);
    f32 widths[kButtonPanes];
    if (!skin.main || !skin.words || !skin.words->mpFont || !skin.button || !skin.box || !widths_of(skin.button, widths)) {
        gxb_log("[options] the game's window isn't as expected: the simple look");
        return 0;
    }
    show_all(skin.button);  // as the game does for a question with "yes" and "no"
    start("ButtonWait");
    skin.layout->calcAnim();
    skin.rest = place_of(skin.main), skin.box_rest = place_of(skin.box);
    if (!stands(skin.rest) || !stands(skin.box_rest) || skin.box->mSize.width <= 0.0f || skin.box->mSize.height <= 0.0f) {
        gxb_log("[options] the game's window has no size: the simple look");
        return 0;
    }
    start("ButtonAppear");
    skin.cursor = skin.page = -1;
    skin.open = true;
    gxb_frame_hold(1);
    MR::startSystemSE("SE_SY_PAUSE_ON");
    gxb_log("[options] drawn by the game with its question window: %u bytes of ours, none of a heap", static_cast<unsigned>(sizeof skin));
    return 1;
}

void gxb_skin_show(const gxb::Options* options) {
    const int page = gxb::options_page(options->row(options->cursor()));
    if (skin.options && options->cursor() != skin.cursor) {
        MR::startSystemSE(page == skin.page ? "SE_SY_SELECT_PAUSE_ITEM" : "SE_SY_TALK_FOCUS_ITEM");
        skin.picked = true;
    } else if (skin.options && !options->is_saving()) {
        MR::startSystemSE("SE_SY_TALK_FOCUS_ITEM");
    } else {
        skin.picked = true;
    }
    skin.options = options, skin.cursor = options->cursor(), skin.page = page;
}

void gxb_skin_picture() {
    sound(gxb_frame_due_steps());
    // Its button is there only after it has come up, and then it lights up as if it was pointed at
    if (skin.picked && MR::isPaneAnimStopped(skin.window, kButton, 0)) {
        MR::startPaneAnim(skin.window, kButton, "ButtonSelectIn", 0);
        skin.picked = false;
    }
    SingletonHolder<GameSystem>::get()->frameLoop();
}

void gxb_skin_close() {
    MR::startSystemSE("SE_SY_PAUSE_OFF");
    start("ButtonEnd");
    skin.picked = false;
    for (int i = 0; i < 60 && !MR::isPaneAnimStopped(skin.window, kFrame, 0); ++i) gxb_skin_picture();
    skin.open = false;
    gxb_frame_hold(0);
}

int gxb_skin_hides(const char* layout) {
    if (!gxb_frame_held() || !layout) return 0;
    static const char* const kWindows[] = {"sysinfowindow", "iconabutton", "informationwindow", "talkballoon", "signboardballoon"};
    for (const char* const window : kWindows) {
        int i = 0;
        while (window[i] && (layout[i] | 0x20) == window[i]) ++i;
        if (!window[i]) return 1;
    }
    return 0;
}

int gxb_skin_hinted() {
    const bool was = hinted;
    hinted = false;
    return was;
}

void gxb_skin_draw() {
    draw_hint();
    if (!skin.open || !skin.options) return;
    const gxb::Options& options = *skin.options;
    LayoutManager* const layout = skin.layout;
    for (int i = gxb_frame_due_steps(); i > 0; --i) layout->movement();
    layout->calcAnim();
    const nw4r::lyt::DrawInfo& info = layout->mDrawInfo;
    if (options.row(options.cursor()) >= GXB_SET_PICTURE_WIDTH && options.row(options.cursor()) <= GXB_SET_PICTURE_DOWN) picture_edge();
    MR::setupDrawForNW4RLayout(1.0f, true);

    move(skin.frame, 1.0f, 1.0f, -skin.rest.x0, -skin.rest.y0);
    const Place window = place_of(skin.main);
    const f32 wider = kWide - skin.main->mSize.width, higher = kHigh - skin.main->mSize.height;
    const auto grow = [&](f32 by) {
        each(skin.frame, [&](Pane* pane) {
            if (nw4r::ut::DynamicCast<Window*>(pane)) pane->mSize.width += wider * by, pane->mSize.height += higher * by;
        });
    };
    grow(1.0f);
    skin.frame->Draw(info);
    grow(-1.0f);

    // The rows of the page that the cursor is on
    int first = options.cursor(), end = first + 1;
    const int here = gxb::options_page(options.row(first));
    while (first && gxb::options_page(options.row(first - 1)) == here) --first;
    while (end < options.rows() && gxb::options_page(options.row(end)) == here) ++end;
    const int count = end - first;
    const f32 step = count > kFit ? kStep * kFit / static_cast<f32>(count) : kStep;

    f32 widths[kButtonPanes];
    widths_of(skin.button, widths);
    each(skin.button, [](Pane* pane) {
        if (nw4r::ut::DynamicCast<TextBox*>(pane)) pane->SetVisible(false);
    });
    stretch(skin.button, skin.box, skin.box_rest, window, centered(skin.rest), 0.0f,
            kFirstY - static_cast<f32>(options.cursor() - first) * step, kMark, step - 5.0f);
    skin.button->Draw(info);
    unstretch(skin.button, widths);
    show_all(skin.button);

    Page page(skin.words, window, info);
    draw_page(page, options, first, count, step);
}

}  // extern "C"

// --- the button in the pause menu and at the title ------------------------------------------------------------------------

namespace {

// A button of a question window that the scene has anyway, while the window itself is away.
struct Row {
    SysInfoWindow* window;
    ButtonPaneController* button;
    Pane *pane, *box;
    Place rest;
    bool away, pressed;  // away: the game asks something with the window
    bool chosen, moved;  // at the title, where the game has no pointer. moved: the stick or D-pad isn't back in the middle yet
};
Row pause, title;

// The pause menu's is below the game's second button, between the counters; the title's below "Press"
constexpr f32 kPauseY = -146.0f, kTitleRowY = -182.0f, kRowWide = 250.0f, kRowHigh = 46.0f;

void init(Row& row, SysInfoWindow* window, const char* where) {
    row = Row();
    Pane* const root = window->getLayoutManager()->mLayout->mpRootPane;
    row.pane = root->FindPaneByName(kButton, true), row.box = root->FindPaneByName(kButtonBox, true);
    f32 widths[kButtonPanes];
    if (!row.pane || !row.box || !widths_of(row.pane, widths)) {
        gxb_log("[options] no button %s: the game's window isn't as expected", where);
        return;
    }
    show_all(row.pane);
    MR::startPaneAnim(window, kButton, "ButtonWait", 0);
    window->getLayoutManager()->calcAnim();
    row.rest = place_of(row.box);
    if (!stands(row.rest) || row.box->mSize.width <= 0.0f || row.box->mSize.height <= 0.0f) {
        gxb_log("[options] no button %s: it has no size", where);
        return;
    }
    JKRHeap* const heap = JKRHeap::sCurrentHeap;
    const s32 before = heap->getFreeSize();
    row.button = new ButtonPaneController(window, kButton, kButtonBox, 0, true);
    row.button->_22 = false;
    row.window = window;
    gxb_log("[options] the button %s: %d bytes of the scene's heap", where, static_cast<int>(before - heap->getFreeSize()));
}

void appear(Row& row) {
    row.away = row.pressed = row.chosen = false;
    row.moved = true;
    if (!row.window) return;
    show_all(row.pane);
    row.button->appear();
}

void disappear(Row& row) {
    if (row.window && !row.button->isHidden() && !row.button->isDisappearing()) row.button->disappear();
}

// True while it is being pressed.
bool pressed(Row& row) {
    if (row.pressed) {
        if (row.button->isTimingForSelectedSe()) MR::startSystemSE("SE_SY_TALK_SELECT_YES");
        if (row.button->isDecidedWait()) {
            gxb_options_ask();  // before the next picture
            row.pressed = false;
            row.button->forceToWait();
        }
        return true;
    }
    if (row.button->isPointingTrigger()) MR::startSystemSE("SE_SY_SELECT_PAUSE_ITEM");
    return row.pressed = row.button->trySelect();
}

void draw(Row& row, f32 y) {
    if (!row.window || !MR::isDead(row.window) || row.away || row.button->isHidden()) return;
    row.window->getLayoutManager()->calcAnim();
    wchar_t name[24];
    const u16 length = letters_of(name, 24, gxb::options_words(gxb_language_of_game()).title, 48);
    draw_button({row.window, row.pane, row.box, row.rest}, name, length, 0.0f, y, kRowWide, kRowHigh);
}

}  // namespace

extern "C" {

void gxb_pause_row_init(PauseMenu* menu) { init(pause, menu->_30, "in the pause menu"); }
void gxb_pause_row_appear() { appear(pause); }
void gxb_pause_row_disappear() { disappear(pause); }

void gxb_pause_row_update() {
    Row& row = pause;
    if (!row.window) return;
    if (!MR::isDead(row.window)) {
        row.away = true;
        return;
    }
    if (row.away) appear(row);
    // The D-pad's jumps leave out what stands in something hidden (gxb_pointer_ask), and the window around the button is away
    Pane* hidden[8];
    int count = 0;
    for (Pane* pane = row.pane->mpParent; pane; pane = pane->mpParent) {
        if (!pane->IsVisible() && count < 8) pane->SetVisible(true), hidden[count++] = pane;
    }
    row.button->update();
    while (count) hidden[--count]->SetVisible(false);
    row.window->getLayoutManager()->movement();
}

int gxb_pause_row_selecting() { return pause.window && !pause.away && pressed(pause); }
void gxb_pause_row_draw() { draw(pause, kPauseY); }

void gxb_title_row_init(SysInfoWindow* window) {
    init(title, window, "at the title");
    if (title.button) title.button->_23 = true;  // lit up when we say so, not by the pointer
}
void gxb_title_row_appear() { appear(title); }

int gxb_title_row_step() {
    Row& row = title;
    if (!row.window) return 0;
    gxb::OptionsInput in;
    gxb_options_read_pads(&in);
    const bool down = (in.held & GXB_PAD_DOWN) || in.y < -0.5f, up = (in.held & (GXB_PAD_UP | GXB_PAD_B)) || in.y > 0.5f;
    if (!row.moved && !row.pressed && (row.chosen ? up : down)) row.chosen = !row.chosen;
    row.moved = down || up;
    const bool busy = row.chosen;
    if (row.chosen) {
        if (!row.pressed) row.button->onPointing();
        pressed(row);
    }
    row.button->update();
    row.window->getLayoutManager()->movement();
    return busy;
}

void gxb_title_row_leave(int gone) {
    Row& row = title;
    if (!row.window) return;
    if (gone) row.button->forceToHide();  // the window is the game's again
    else disappear(row);
    row.button->update();
    row.window->getLayoutManager()->movement();
    if (gone) row.window = nullptr;
}

void gxb_title_row_draw() {
    if (!gxb_frame_held()) draw(title, kTitleRowY);  // else the options are open: they come up in its place
}

}  // extern "C"
#endif

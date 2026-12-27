// SPDX-License-Identifier: GPL-3.0-only
//
// The plain look of the options screen, with the loading screen's font and drawing. splash_simple keeps those to itself, so
// its file is compiled here a second time under another name (about 3 KB of code and font), and nothing is drawn twice over.
//
// 640x480, all of it inside the safe borders (8%: 52 to 588, 39 to 441), but the frame that shows where the game's picture ends.
// Text is 16 pixels wide and 20 apart: 33 to a line. The font has only ASCII. Small letters get their accents here, in the two rows that they
// leave free; capitals go without, as on old machines.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define gxb gxb_options_text
#include "port/splash_simple.cpp"  // NOLINT: on purpose, see above
#undef gxb

#include "gxb/language.h"
#include "gxb/options.h"
#include "gxb/video.h"

namespace gxb {
namespace {

namespace text = gxb_options_text;

constexpr int kLeft = 52, kWidth = 536, kScale = 2, kChar = 16, kLine = 20;
constexpr int kColumns = kWidth / kChar;
constexpr int kTitleY = 40, kListY = 82, kHelpY = kListY + kOptionsLines * kLine + 8, kCreditsY = 350, kHintY = 420;

// A line in Latin-1, one byte for each letter
struct Letters {
    char at[96];
    int count = 0;
    explicit Letters(const char* words) {
        while (*words && count + 1 < static_cast<int>(sizeof at)) at[count++] = static_cast<char>(options_letter(words));
        at[count] = 0;
    }
    void capitals() {
        for (char& c : at) {
            const unsigned char u = static_cast<unsigned char>(c);
            if ((u >= 'a' && u <= 'z') || (u >= 0xE0 && u != 0xF7 && u != 0xFF)) c = static_cast<char>(u - 0x20);
        }
    }
};

// The letter without its mark, for 0xC0 to 0xFF. The small ones are the same 32 further on
const char kBare[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPs";
enum Mark : uint8_t { kNone, kGrave, kAcute, kCircumflex, kTilde, kDots };
const uint8_t kMarks[32] = {kGrave, kAcute, kCircumflex, kTilde, kDots, kNone, kNone, kNone, kGrave, kAcute, kCircumflex, kDots, kGrave, kAcute, kCircumflex, kDots,
                            kNone, kTilde, kGrave, kAcute, kCircumflex, kTilde, kDots, kNone, kNone, kGrave, kAcute, kCircumflex, kDots, kAcute, kNone, kNone};
const uint8_t kMarkRows[6][2] = {{0, 0}, {0x08, 0x04}, {0x02, 0x04}, {0x04, 0x0A}, {0x0D, 0x12}, {0x00, 0x0A}};  // bit 4 is the leftmost of 5

void letter(const text::Screen& s, int x, int y, int scale, unsigned char c, uint32_t color) {
    const auto dots = [&](int row, unsigned bits) {
        for (int i = 0; i < 5; ++i) {
            if (bits & (0x10u >> i)) text::fill(s, x + (1 + i) * scale, y + row * scale, scale, scale, color);
        }
    };
    if (c == 0xA0) return;
    if (c == 0xA1 || c == 0xBF) {  // the Spanish ones are ! and ? upside down
        for (int row = 0; row < 7; ++row) {
            unsigned turned = 0;
            for (int i = 0; i < 5; ++i) turned |= (text::kFont[(c == 0xA1 ? '!' : '?') - 0x20][6 - row] >> i & 1u) << (4 - i);
            dots(row, turned);
        }
        return;
    }
    if (c < 0xC0) {
        const char plain = static_cast<char>(c);
        return text::draw_chars(s, x, y, scale, &plain, 1, color, false);
    }
    const int at = c & 0x1F;
    const bool small = c >= 0xE0;
    const char bare = static_cast<char>(small && kBare[at] < 'a' ? kBare[at] + 0x20 : kBare[at]);
    if (at == 7) dots(7, 0x04);
    if (!small || kMarks[at] == kNone) return text::draw_chars(s, x, y, scale, &bare, 1, color, false);
    for (int row = 2; row < 8; ++row) dots(row, text::kFont[bare - 0x20][row]);  // from 2 on, so an i has no dot
    dots(0, kMarkRows[kMarks[at]][0]), dots(1, kMarkRows[kMarks[at]][1]);
}

void put_letters(const text::Screen& s, int x, int y, const char* letters, int count, uint32_t color, int scale = kScale) {
    for (int i = 0; i < count; ++i, x += 8 * scale) letter(s, x, y, scale, static_cast<unsigned char>(letters[i]), color);
}

void put(const text::Screen& s, int x, int y, const char* words, uint32_t color, int scale = kScale) {
    const Letters line(words);
    put_letters(s, x, y, line.at, line.count, color, scale);
}

void centered(const text::Screen& s, int y, const char* words, uint32_t color) {
    put(s, kLeft + (kWidth - Letters(words).count * kChar) / 2, y, words, color);
}

void right(const text::Screen& s, int y, const Letters& line, uint32_t color) {
    put_letters(s, kLeft + kWidth - line.count * kChar, y, line.at, line.count, color);
}

Letters value_text(const Options& options, int row, bool selected) {
    char value[24], shown[32];
    options_value(value, sizeof value, options, row);
    snprintf(shown, sizeof shown, selected && row < GXB_SETTINGS ? "< %s >" : "%s  ", value);
    Letters line(shown);
    if (row != GXB_SET_LANGUAGE) line.capitals();  // a language's name stays as its speakers write it
    return line;
}

// The outermost two pixels of what the game draws, on all four sides
void picture_frame(const text::Screen& s) {
    const GxbVideoArea a = gxb_video_area();
    text::fill(s, a.x, a.y, a.width, 2, text::kGreen), text::fill(s, a.x, a.y + a.height - 2, a.width, 2, text::kGreen);
    text::fill(s, a.x, a.y, 2, a.height, text::kGreen), text::fill(s, a.x + a.width - 2, a.y, 2, a.height, text::kGreen);
}

}  // namespace

void options_draw(uint32_t* pixels, uint32_t width, uint32_t height, uint32_t pitch, const Options& options) {
    const text::SplashTarget to = {pixels, width, height, pitch};
    text::Screen s;
    if (!text::open_screen(to, s)) return;
    text::fill(s, 0, 0, s.width, s.height, text::kBack);
    const int chosen = options.row(options.cursor());
    if (chosen >= GXB_SET_PICTURE_WIDTH && chosen <= GXB_SET_PICTURE_DOWN) picture_frame(s);
    const OptionsWords& words = options_words(gxb_language());
    put(s, kLeft, kTitleY, words.plain_title, text::kWhite, 4);
    char place[16];  // the list can be longer than the screen
    snprintf(place, sizeof place, words.place, options.cursor() + 1, options.rows());
    Letters saving(words.saving);
    saving.capitals();
    right(s, kTitleY + 12, options.is_saving() ? saving : Letters(place), options.is_saving() ? text::kGreen : text::kGrey);
    text::fill(s, kLeft, kTitleY + 36, kWidth, 2, text::kFrame);

    int y = kListY, lines = 0, page = -1;
    for (int i = options.top(); i < options.rows(); ++i) {
        const int row = options.row(i);
        const int here = options_page(row);
        const int wanted = here == page ? 1 : 2;
        if (lines + wanted > kOptionsLines) break;
        if (here != page) {
            Letters name(words.pages[here]);
            name.capitals();
            put_letters(s, kLeft, y, name.at, name.count, text::kGrey);
            y += kLine, ++lines;
            page = here;
        }
        const bool selected = i == options.cursor();
        const uint32_t color = selected ? text::kGreen : text::kWhite;
        if (selected) put(s, kLeft, y, ">", color);
        put(s, kLeft + 2 * kChar, y, options_label(row), color);
        right(s, y, value_text(options, row, selected), color);
        y += kLine, ++lines;
    }

    // The help of the selected row, wrapped to two lines, then when it takes effect.
    const char* when = "";
    const Letters help(options_help(options.row(options.cursor()), when));
    text::fill(s, kLeft, kHelpY - 6, kWidth, 2, text::kFrame);
    const char* p = help.at;
    const char* const end = p + help.count;
    const char* line = nullptr;
    int n = 0, at = kHelpY;
    for (int i = 0; i < 2 && text::next_line(p, end, kColumns, line, n); ++i, at += kLine) {
        put_letters(s, kLeft, at, line, n, text::kWhite);
    }
    put(s, kLeft, at, gxb_settings_problems() ? words.repaired : when, text::kGrey);

    for (int i = 0; i < 3; ++i) centered(s, kCreditsY + 4 + i * kLine, words.thanks[i], text::kGrey);
    centered(s, kHintY, words.plain_keys, text::kWhite);
}

void skip_hint_draw(uint32_t* pixels, uint32_t pitch, int part) {
    const text::SplashTarget to = {pixels, 640, 480, pitch};
    text::Screen s;
    if (!text::open_screen(to, s)) return;
    const OptionsWords& ours = options_words(gxb_language_of_game());
    char words[48];
    snprintf(words, sizeof words, "%s START %s", ours.hold, ours.to_skip);
    const int width = Letters(words).count * kChar, x = kLeft + kWidth - width, y = 412;
    text::fill(s, x - 6, y - 6, width + 12, 34, text::kBack);  // what is behind it can be bright
    put(s, x, y, words, text::kWhite);
    text::fill(s, x, y + 20, width, 4, text::kFrame);
    text::fill(s, x, y + 20, width * part / 100, 4, text::kGreen);
}

}  // namespace gxb

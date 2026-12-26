// SPDX-License-Identifier: GPL-3.0-only
//
// The plain look of the options screen, with the loading screen's font and drawing. splash_simple keeps those to itself, so
// its file is compiled here a second time under another name (about 3 KB of code and font), and nothing is drawn twice over.
//
// 640x480, all of it inside the safe borders (8%: 52 to 588, 39 to 441), but the frame that shows where the game's picture ends.
// Text is 16 pixels wide and 20 apart: 33 to a line.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define gxb gxb_options_text
#include "port/splash_simple.cpp"  // NOLINT: on purpose, see above
#undef gxb

#include "gxb/options.h"
#include "gxb/video.h"

namespace gxb {
namespace {

namespace text = gxb_options_text;

constexpr int kLeft = 52, kWidth = 536, kScale = 2, kChar = 16, kLine = 20;
constexpr int kColumns = kWidth / kChar;
constexpr int kTitleY = 40, kListY = 82, kHelpY = kListY + kOptionsLines * kLine + 8, kCreditsY = 350, kHintY = 420;

void put(const text::Screen& s, int x, int y, const char* words, uint32_t color, int scale = kScale) {
    text::draw_chars(s, x, y, scale, words, text::text_length(words), color, false);
}

void centered(const text::Screen& s, int y, const char* words, uint32_t color) {
    put(s, kLeft + (kWidth - text::text_length(words) * kChar) / 2, y, words, color);
}

void right(const text::Screen& s, int y, const char* words, uint32_t color) {
    put(s, kLeft + kWidth - text::text_length(words) * kChar, y, words, color);
}

void value_text(char* out, unsigned size, const Options& options, int row, bool selected) {
    if (row < GXB_SETTINGS) {
        const SettingInfo& s = setting_info(row);
        char value[12];
        if (s.kind == SettingKind::kRange && !(s.choices[0] && gxb_setting(row) == s.max)) {
            snprintf(value, sizeof value, "%d%s", gxb_setting(row), s.unit);
        } else {
            snprintf(value, sizeof value, "%s", s.choices[s.kind == SettingKind::kRange ? 0 : gxb_setting(row)]);
            for (char* c = value; *c; ++c) {
                if (*c >= 'a' && *c <= 'z') *c = static_cast<char>(*c - 'a' + 'A');
            }
        }
        if (selected) snprintf(out, size, "< %s >", value);
        else snprintf(out, size, "%s  ", value);
        return;
    }
    const char* words = row == kRowCheckFiles && options.check_asked() ? "NEXT START" : selected && options.asking() ? "A AGAIN?" : "";
    snprintf(out, size, "%s  ", words);
}

// The outermost two pixels of what the game draws, on all four sides
void picture_frame(const text::Screen& s) {
    const GxbVideoArea a = gxb_video_area();
    text::fill(s, a.x, a.y, a.width, 2, text::kGreen), text::fill(s, a.x, a.y + a.height - 2, a.width, 2, text::kGreen);
    text::fill(s, a.x, a.y, 2, a.height, text::kGreen), text::fill(s, a.x + a.width - 2, a.y, 2, a.height, text::kGreen);
}

// Two lines: what the row does, and when it takes effect.
const char* help_of(int row, const char*& when) {
    if (row < GXB_SETTINGS) {
        when = setting_info(row).restart ? "Takes effect after a restart." : "Takes effect at once.";
        return setting_info(row).help;
    }
    when = row == kRowCheckFiles ? "Takes effect after a restart." : "A asks again first.";
    return row == kRowCheckFiles ? "Reads every byte of the game files." : row == kRowDefaults ? "All settings as at first." : "Leaves Galaxy-Box.";
}

}  // namespace

void options_draw(uint32_t* pixels, uint32_t width, uint32_t height, uint32_t pitch, const Options& options) {
    const text::SplashTarget to = {pixels, width, height, pitch};
    text::Screen s;
    if (!text::open_screen(to, s)) return;
    text::fill(s, 0, 0, s.width, s.height, text::kBack);
    const int chosen = options.row(options.cursor());
    if (chosen >= GXB_SET_PICTURE_WIDTH && chosen <= GXB_SET_PICTURE_DOWN) picture_frame(s);
    put(s, kLeft, kTitleY, "OPTIONS", text::kWhite, 4);
    char place[16];  // the list can be longer than the screen
    snprintf(place, sizeof place, "%d of %d", options.cursor() + 1, options.rows());
    right(s, kTitleY + 12, options.is_saving() ? "SAVING" : place, options.is_saving() ? text::kGreen : text::kGrey);
    text::fill(s, kLeft, kTitleY + 36, kWidth, 2, text::kFrame);

    static const char* const kPages[] = {"VIDEO", "CONTROLS", "SOUND", "SYSTEM"};
    static const char* const kActions[] = {"Check game files", "Defaults", "Quit to dashboard"};
    int y = kListY, lines = 0, page = -1;
    for (int i = options.top(); i < options.rows(); ++i) {
        const int row = options.row(i);
        const int here = row < GXB_SETTINGS ? static_cast<int>(setting_info(row).page) : static_cast<int>(SettingPage::kSystem);
        const int wanted = here == page ? 1 : 2;
        if (lines + wanted > kOptionsLines) break;
        if (here != page) {
            put(s, kLeft, y, kPages[here], text::kGrey);
            y += kLine, ++lines;
            page = here;
        }
        const bool selected = i == options.cursor();
        const uint32_t color = selected ? text::kGreen : text::kWhite;
        if (selected) put(s, kLeft, y, ">", color);
        put(s, kLeft + 2 * kChar, y, row < GXB_SETTINGS ? setting_info(row).label : kActions[row - kRowCheckFiles], color);
        char value[20];
        value_text(value, sizeof value, options, row, selected);
        right(s, y, value, color);
        y += kLine, ++lines;
    }

    // The help of the selected row, wrapped to two lines, then when it takes effect.
    const char* when = "";
    const char* help = help_of(options.row(options.cursor()), when);
    text::fill(s, kLeft, kHelpY - 6, kWidth, 2, text::kFrame);
    const char* p = help;
    const char* const end = help + text::text_length(help);
    const char* line = nullptr;
    int n = 0, at = kHelpY;
    for (int i = 0; i < 2 && text::next_line(p, end, kColumns, line, n); ++i, at += kLine) {
        text::draw_chars(s, kLeft, at, kScale, line, n, text::kWhite, false);
    }
    put(s, kLeft, at, gxb_settings_problems() ? "settings.ini repaired: see log" : when, text::kGrey);

    centered(s, kCreditsY + 4, "Thanks to Petari, Prime-X, RXDK", text::kGrey);
    centered(s, kCreditsY + 4 + kLine, "and Nebula Engine by keepvaibin.", text::kGrey);
    centered(s, kCreditsY + 4 + 2 * kLine, "GPL-3.0. Details: NOTICE", text::kGrey);
    centered(s, kHintY, "A, LEFT/RIGHT change    B back", text::kWhite);
}

void skip_hint_draw(uint32_t* pixels, uint32_t pitch, int part) {
    const text::SplashTarget to = {pixels, 640, 480, pitch};
    text::Screen s;
    if (!text::open_screen(to, s)) return;
    const char* const words = "Hold START to skip";
    const int width = text::text_length(words) * kChar, x = kLeft + kWidth - width, y = 412;
    text::fill(s, x - 6, y - 6, width + 12, 34, text::kBack);  // what is behind it can be bright
    put(s, x, y, words, text::kWhite);
    text::fill(s, x, y + 20, width, 4, text::kFrame);
    text::fill(s, x, y + 20, width * part / 100, 4, text::kGreen);
}

}  // namespace gxb

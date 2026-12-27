// SPDX-License-Identifier: GPL-3.0-only
//
// What the list of stages looks like: the plain look of the options screen (src/port/options/draw.cpp), whose text comes from the loading
// screen in the same way. 640x480, all of it inside the safe borders. Only in developer builds.
#include "port/stage_list.h"

#if GXB_DEVELOPER
#include <stdio.h>

#define gxb gxb_stage_text
#include "port/splash_simple.cpp"  // NOLINT: on purpose, see options/draw.cpp
#undef gxb

namespace gxb {
namespace {

namespace text = gxb_stage_text;

constexpr int kLeft = 52, kWidth = 536, kChar = 16, kLine = 20, kColumns = kWidth / kChar;
constexpr int kTitleY = 40, kListY = 82, kWordsY = kListY + kStageLines * kLine + 12, kSavedY = kWordsY + 3 * kLine + 4, kHintY = 420;
constexpr uint32_t kYellow = 0xFFD040;

void put(const text::Screen& s, int x, int y, const char* words, int most, uint32_t color, int scale = 2) {
    const int length = text::text_length(words);
    text::draw_chars(s, x, y, scale, words, length < most ? length : most, color, false);
}

void right(const text::Screen& s, int y, const char* words, uint32_t color) {
    put(s, kLeft + kWidth - text::text_length(words) * kChar, y, words, kColumns, color);
}

}  // namespace

void stage_list_draw(uint32_t* pixels, uint32_t pitch, const StageList& list, const StageListWords& words) {
    text::Screen s;
    if (!text::open_screen({pixels, 640, 480, pitch}, s)) return;
    text::fill(s, 0, 0, s.width, s.height, text::kBack);
    put(s, kLeft, kTitleY, "STAGES", 8, text::kWhite, 4);
    char line[40];
    snprintf(line, sizeof line, "%d of %d", list.count() ? list.cursor() + 1 : 0, list.count());
    right(s, kTitleY + 12, line, text::kGrey);
    text::fill(s, kLeft, kTitleY + 36, kWidth, 2, text::kFrame);

    for (int i = list.top(); i < list.count() && i < list.top() + kStageLines; ++i) {
        const StageRow& row = list.rows()[i];
        const int y = kListY + (i - list.top()) * kLine;
        const bool selected = i == list.cursor();
        const uint32_t color = selected ? text::kGreen : text::kWhite;
        if (selected) put(s, kLeft, y, ">", 1, color);
        if (selected) snprintf(line, sizeof line, "< %d/%d >", list.scenario(), row.scenarios);
        else snprintf(line, sizeof line, "%d  ", row.scenarios);
        put(s, kLeft + 2 * kChar, y, row.name, kColumns - 3 - text::text_length(line), color);
        right(s, y, line, selected ? color : text::kGrey);
    }

    text::fill(s, kLeft, kWordsY - 8, kWidth, 2, text::kFrame);
    put(s, kLeft, kWordsY, words.galaxy, kColumns, text::kWhite);
    put(s, kLeft, kWordsY + kLine, words.scenario, kColumns, text::kWhite);
    if (words.lacks_kb) {
        snprintf(line, sizeof line, "Needs more memory: %u KB", words.lacks_kb);
        put(s, kLeft, kWordsY + 2 * kLine, line, kColumns, kYellow);
    }
    right(s, kWordsY + 2 * kLine, list.luigi() ? "Y Luigi" : "Y Mario", list.luigi() ? text::kGreen : text::kWhite);
    const uint32_t color = words.saves_off ? kYellow : text::kGrey;
    put(s, kLeft, kSavedY, words.saves_off ? "Saving is off" : "Starting a stage turns saving off", kColumns, color);
    put(s, kLeft, kSavedY + kLine, "until you restart the game.", kColumns, color);
    put(s, kLeft, kHintY, words.back ? "A start  LEFT/RIGHT star  B title" : "A start  LEFT/RIGHT star  B back", kColumns, text::kWhite);
}

void stage_list_hint(uint32_t* pixels, uint32_t pitch, bool title, bool saves_off) {
    text::Screen s;
    if (!text::open_screen({pixels, 640, 480, pitch}, s)) return;
    const char* const words = !saves_off ? "X+Y: stages" : title ? "X+Y: stages. Saving is off until you restart the game." : "Saving is off until you restart the game.";
    text::fill(s, kLeft - 4, 427, text::text_length(words) * 8 + 8, 14, text::kBack);  // the title behind it can be bright
    put(s, kLeft, 430, words, 60, saves_off ? kYellow : text::kWhite, 1);
}

}  // namespace gxb
#endif

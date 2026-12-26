// SPDX-License-Identifier: GPL-3.0-only
//
// What the options screen does with the pads. No drawing, no platform: tests/options/ drives it.
#include "gxb/options.h"

namespace gxb {
namespace {

#ifdef GXB_OPTIONS_ALL_ROWS  // tests/options/: the screen as it will be when every feature is there
constexpr bool kAllRows = true;
#else
constexpr bool kAllRows = false;
#endif

enum { kUp = 1, kDown, kLeft, kRight };
constexpr uint32_t kRepeatFirstMs = 350, kRepeatMs = 100;
constexpr float kPush = 0.5f, kRest = 0.3f;  // well below, for a stick that is held at the edge of a push

int direction(const OptionsInput& in) {
    if (in.held & GXB_PAD_UP) return kUp;
    if (in.held & GXB_PAD_DOWN) return kDown;
    if (in.held & GXB_PAD_LEFT) return kLeft;
    if (in.held & GXB_PAD_RIGHT) return kRight;
    const float ax = in.x < 0 ? -in.x : in.x, ay = in.y < 0 ? -in.y : in.y;
    if (ay >= kPush && ay >= ax) return in.y > 0 ? kUp : kDown;
    if (ax >= kPush) return in.x > 0 ? kRight : kLeft;
    return 0;
}

bool at_rest(const OptionsInput& in) {
    return !(in.held & (GXB_PAD_UP | GXB_PAD_DOWN | GXB_PAD_LEFT | GXB_PAD_RIGHT)) && in.x * in.x + in.y * in.y < kRest * kRest;
}

}  // namespace

void Options::open(bool can_check_files, unsigned held) {
    *this = Options();
    for (int i = 0; i < GXB_SETTINGS; ++i) {
        if (setting_info(i).ready || kAllRows) rows_[count_++] = i;
    }
    if (can_check_files) rows_[count_++] = kRowCheckFiles;
    rows_[count_++] = kRowDefaults;
    rows_[count_++] = kRowQuit;
    before_ = held;
    changed_ = true;
}

int options_page(int row) { return static_cast<int>(row < GXB_SETTINGS ? setting_info(row).page : SettingPage::kSystem); }

// Lines of the list from row `top` to row `last`, page names included.
static int lines_to(const int* rows, int top, int last) {
    int lines = 0, page = -1;
    for (int i = top; i <= last; ++i) {
        const int here = options_page(rows[i]);
        if (here != page) ++lines;
        page = here;
        ++lines;
    }
    return lines;
}

void Options::move(int by) {
    cursor_ = (cursor_ + by + count_) % count_;
    if (cursor_ < top_) top_ = cursor_;
    while (lines_to(rows_, top_, cursor_) > kOptionsLines) ++top_;
    asking_ = false;
    changed_ = true;
}

// To the first row of the page before or after this one, and round at the ends.
void Options::turn(int by) {
    const auto page = [this](int at) { return options_page(rows_[(at + count_) % count_]); };
    int at = cursor_;
    if (by > 0) {
        while (page(at) == page(cursor_)) ++at;
    } else {
        while (page(at) == page(cursor_)) --at;        // the last row of the page before
        while (page(at - 1) == page(at)) --at;
    }
    move((at % count_ + count_) % count_ - cursor_);
}

// `across`: -1 left, 1 right, 0 the A button.
OptionsEvent Options::press(unsigned pressed, int across) {
    const int row = rows_[cursor_];
    const bool a = (pressed & GXB_PAD_A) != 0;
    if (row < GXB_SETTINGS) {
        const SettingInfo& s = setting_info(row);
        const int before = gxb_setting(row);
        int value = before + (across ? across : 1) * s.step;
        if (a && before >= s.max) value = s.min;  // A goes round, left and right stop at the ends
        gxb_setting_set(row, value);
        if (gxb_setting(row) == before) return OptionsEvent::kNone;
        changed_ = true;
        return OptionsEvent::kChanged;
    }
    if (!a) return OptionsEvent::kNone;
    changed_ = true;
    if (row == kRowCheckFiles) {
        check_asked_ = true;
        return OptionsEvent::kCheckFiles;
    }
    if (!asking_) {  // the other two ask again
        asking_ = true;
        return OptionsEvent::kNone;
    }
    asking_ = false;
    if (row == kRowQuit) return OptionsEvent::kQuit;
    gxb_settings_defaults();
    return OptionsEvent::kChanged;
}

OptionsEvent Options::update(const OptionsInput& input, uint32_t now_ms) {
    const unsigned pressed = input.held & ~before_;
    before_ = input.held;
    if (pressed & (GXB_PAD_B | GXB_PAD_BACK | GXB_PAD_START)) {
        // Not on the way to L + R + Back + Black.
        if (!(input.held & (GXB_PAD_L | GXB_PAD_R | GXB_PAD_BLACK))) return OptionsEvent::kClose;
    }
    if (at_rest(input)) rested_ = true;
    const int now = rested_ ? direction(input) : 0;  // Mario may have been running
    int step = 0;
    if (now != direction_) {
        direction_ = now;
        step = now;
        repeat_at_ = now_ms + kRepeatFirstMs;
    } else if (now && static_cast<int32_t>(now_ms - repeat_at_) >= 0) {
        step = now;
        repeat_at_ = now_ms + kRepeatMs;
    }
    if (step == kUp || step == kDown) {
        move(step == kUp ? -1 : 1);
        return OptionsEvent::kNone;
    }
    if (step) return press(0, step == kLeft ? -1 : 1);
    // One alone: both, with Back and Black, are the way out of the game
    const unsigned sides = input.held & (GXB_PAD_L | GXB_PAD_R | GXB_PAD_BACK | GXB_PAD_BLACK);
    if ((pressed & sides) == GXB_PAD_L || (pressed & sides) == GXB_PAD_R) {
        if (sides == (pressed & sides)) turn(pressed & GXB_PAD_L ? -1 : 1);
        return OptionsEvent::kNone;
    }
    if (pressed & GXB_PAD_A) return press(pressed, 0);
    return OptionsEvent::kNone;
}

}  // namespace gxb

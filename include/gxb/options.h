// SPDX-License-Identifier: GPL-3.0-only
//
// The port's options screen (U03): src/port/options/. Back opens it. Rows come from the table in
// settings.cpp (only those whose feature is there), then a few actions. Built-in types only.
//
// Who holds the program calls gxb_options_hold() and gives it pads, a picture and a way to save. It returns when the screen
// is closed and no button is held any more, so the game never sees what was used here. Meanwhile no game step may run.
//
// It has two looks. options_draw() is the simple one, into any 640x480 XRGB buffer. In the game its own window, button and letters are
// used (U04): gxb/skin.h, src/port/options/skin.cpp. The simple one is there before the game's files are loaded, and if anything of the
// other is missing.
#pragma once

#include <stdint.h>

#include "gxb/pad.h"
#include "gxb/settings.h"

namespace gxb {

struct OptionsInput {
    unsigned held;  // GXB_PAD_ bits of all pads
    float x, y;     // the left stick pushed furthest, up and right are positive
};

enum class OptionsEvent {
    kNone,
    kChanged,     // a value: apply it
    kCheckFiles,  // check the game files at the next start
    kClose,
    kQuit,        // confirmed
};

// One row is a setting (its GxbSetting) or one of these.
enum OptionsRow { kRowCheckFiles = GXB_SETTINGS, kRowDefaults, kRowQuit, kRowsMost };

class Options {
public:
    // `held`: what is down now, which counts for nothing until it was let go. The same goes for the sticks and the d-pad.
    void open(bool can_check_files, unsigned held);
    // Once a picture. Sets changed() when the screen looks different.
    OptionsEvent update(const OptionsInput& input, uint32_t now_ms);
    bool changed() {  // since the last call
        const bool was = changed_;
        changed_ = false;
        return was;
    }
    int rows() const { return count_; }
    int row(int at) const { return rows_[at]; }
    int cursor() const { return cursor_; }
    int top() const { return top_; }
    bool asking() const { return asking_; }  // the row under the cursor wants A again
    bool check_asked() const { return check_asked_; }
    void saving() { saving_ = changed_ = true; }
    bool is_saving() const { return saving_; }

private:
    OptionsEvent press(unsigned pressed, int across);
    void move(int by);
    void turn(int by);  // pages
    int rows_[kRowsMost] = {};
    int count_ = 0, cursor_ = 0, top_ = 0;
    unsigned before_ = 0;
    int direction_ = 0;
    bool rested_ = false;  // stick and d-pad, once since it opened
    uint32_t repeat_at_ = 0;
    bool changed_ = false, asking_ = false, check_asked_ = false, saving_ = false;
};

int options_page(int row);  // its SettingPage

// The words, for both looks: src/port/options/words.cpp. UTF-8 up to U+00FF, in gxb_language() (gxb/language.h).
const char* options_label(int row);
void options_value(char* out, unsigned size, const Options& options, int row);  // "" if it has none
const char* options_help(int row, const char*& when);                           // what it does, and when that happens
// The next letter, which is its place in Latin-1 too, and on to the one behind it. 0xA0 looks like a space, and no line breaks there.
unsigned char options_letter(const char*& at);

struct OptionsWords {
    const char *title;        // of the button in the pause menu and at the title too
    const char *plain_title;  // in capitals and without accents
    const char *pages[4];     // SettingPage
    const char *place;        // printf's: row, rows
    const char *saving, *repaired;
    const char *keys, *plain_keys;  // the line at the bottom
    const char *thanks[3];
    const char *hold, *to_skip;  // before and behind the picture of Start, or the word
};
const OptionsWords& options_words(int language);

// Rows that fit the list, page names included.
constexpr int kOptionsLines = 10;

// Into 640x480 XRGB pixels; `pitch` is in bytes.
void options_draw(uint32_t* pixels, uint32_t width, uint32_t height, uint32_t pitch, const Options& options);
// gxb/skip.h's hint, bottom right, with a bar that is `part` percent full. It stands here for the font.
void skip_hint_draw(uint32_t* pixels, uint32_t pitch, int part);

}  // namespace gxb

// --- the loop (src/port/options/hold.cpp) ---

typedef struct GxbOptionsHost {
    void (*poll)(gxb::OptionsInput* input);  // reads the pads, once
    void (*draw)(const gxb::Options* options);
    // Until the next picture may be drawn: lets other threads run and tells the watchdog.
    void (*wait)(void);
    uint32_t (*time_ms)(void);
    void (*stop_rumble)(void);
    // Calls gxb_settings_save() off the game's threads and waits for it; on a thread that isn't the game's it may just call it.
    void (*save)(void);
    void (*check_files)(void);  // null: the row is left out
    void (*quit)(void);         // does not come back on the console
} GxbOptionsHost;

void gxb_options_hold(const GxbOptionsHost* host);

// Opening: give it what is held, at every poll of the pads. Back opens when it is let go, unless L, R or Black were down
// with it, which is on the way to quitting.
void gxb_options_watch(unsigned held);
// True once for each such press.
int gxb_options_wanted(void);
// Opens it too, from the pause menu's row.
void gxb_options_ask(void);

// Reads all four pads of gxb/pad.h into an OptionsInput, without polling.
void gxb_options_read_pads(gxb::OptionsInput* input);

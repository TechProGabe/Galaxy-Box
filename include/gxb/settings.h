// SPDX-License-Identifier: GPL-3.0-only
//
// The port's settings (U02): E:\UDATA\<title id>\settings.ini, a text file that a person can read and change, and a spare
// copy that the port keeps in E:\TDATA\<title id>\. src/port/settings.cpp. Built-in types only.
//
// Loading and saving wait for the drive: never on a game thread once the game has started, and never while a game save is
// written. Reading a value is fine anywhere. Change values only while the game is held (the options screen).
//
// Memory: 13 KB of statics (`xbe`), no heap.
#pragma once

// In the order of the table in settings.cpp, which is also the order of the rows on the screen and of the lines in the file.
enum GxbSetting {
    GXB_SET_OUTPUT,
    GXB_SET_WIDESCREEN,
    GXB_SET_PICTURE_WIDTH,
    GXB_SET_PICTURE_HEIGHT,
    GXB_SET_PICTURE_ACROSS,
    GXB_SET_PICTURE_DOWN,
    GXB_SET_FRAME_RATE,
    GXB_SET_BLOOM,
    GXB_SET_FLICKER_FILTER,
    GXB_SET_FPS_COUNTER,
    GXB_SET_RIGHT_STICK,
    GXB_SET_POINTER_SPEED,
    GXB_SET_POINTER_MAGNET,
    GXB_SET_AUTO_STAR_BITS,
    GXB_SET_INVERT_X,
    GXB_SET_INVERT_Y,
    GXB_SET_RUMBLE,
    GXB_SET_DEAD_ZONE,
    GXB_SET_TILT_STRENGTH,
    GXB_SET_MUSIC,
    GXB_SET_EFFECTS,
    GXB_SET_REMOTE_SOUNDS,
    GXB_SET_LANGUAGE,  // 0: the dashboard's, else one more than its GxbLanguage (gxb/language.h)
    GXB_SET_DEBUG_MODE,  // the list of stages at the title (src/port/stage_list.h). Off, so that nobody finds it by accident
    GXB_SET_LOG_FILE,
    GXB_SETTINGS
};

namespace gxb {

enum class SettingKind { kRange, kChoice };
enum class SettingPage { kVideo, kControls, kSound, kSystem };

struct SettingInfo {
    const char* name;            // in the file
    SettingKind kind;
    int min, max, step, preset;  // preset: the default. A choice is 0 to max
    const char* unit;            // after a range's number on the screen
    const char* choices[4];      // the words of a choice, in the file and, in capitals, on the screen. A range may have one: for its max
    SettingPage page;
    bool restart;                // takes effect after a restart, not at once
    bool ready;                  // the port has the feature. Without it the screen leaves the row out; the file keeps it
    const char* label;           // the row's text in English, 18 characters at most. The other languages' are in options/words.cpp
    const char* help;            // one line for the screen and the file, 66 characters at most
};

const SettingInfo& setting_info(int id);

// The drive, as the settings need it. src/port/settings.cpp has the console's and a stand-in for the host build; a test
// built with -DGXB_SETTINGS_TEST brings its own.
namespace settings_io {
enum class Io { kOk, kMissing, kError };
Io folder(const char* path);  // made if it isn't there
// Up to `room` bytes from the start. `bytes`: how long the file is, which may be more.
Io read(const char* path, void* to, unsigned room, unsigned& bytes);
// The file holds exactly this afterwards, flushed and read back. A file that is there is written into, not replaced.
Io write(const char* path, const void* data, unsigned bytes);
}  // namespace settings_io

}  // namespace gxb

// Reads the file, repairs what is wrong and says so in the log. Never fails: what can't be read is the default.
void gxb_settings_load(void);
// How many things the last load had to repair.
int gxb_settings_problems(void);

int gxb_setting(int id);
void gxb_setting_set(int id, int value);  // kept within the range
void gxb_settings_defaults(void);

// Writes the file if a value differs from it. 0: the drive didn't take it; the values stay for this run.
int gxb_settings_save(void);
int gxb_settings_dirty(void);

// Hands the values to the parts of the port that use them (src/port/options/apply.cpp). After a load and after a change.
void gxb_settings_apply(void);

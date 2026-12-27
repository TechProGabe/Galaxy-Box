// SPDX-License-Identifier: GPL-3.0-only
//
// The settings file (U02). The interface is gxb/settings.h.
//
// Two files, each in a folder of its own, so that one bad folder sector can't take both (docs/boot-safety.md, "Saves"):
//
//   E:\UDATA\<title>\settings.ini   the person's. Plain text, and what counts
//   E:\TDATA\<title>\settings.bak   ours: a sector with a header, then the same text
//
// A save: the new text to the spare copy, marked "not in settings.ini yet"; then to settings.ini; then the mark goes. A power
// cut leaves either a settings.ini that was not touched, or a marked spare copy that the next start finishes from. Nothing
// is renamed or replaced, so the file table that the game's save hangs on is left alone once the files are there.
//
// Lines we don't know stay as they are, and so does any line whose value we can read.
#include "gxb/autopad.h"
#include "gxb/settings.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gxb/log.h"

#if !defined(GXB_HOST) && !defined(GXB_SETTINGS_TEST)
#include <xtl.h>
#endif

#define GXB_SETTINGS_INI "E:\\UDATA\\" GXB_TITLE_ID_TEXT "\\settings.ini"
#define GXB_DEBUG_MODE_FILE "D:\\debugmode.txt"  // the page puts it beside the game (prep/web/src/save/own.js)
#define GXB_SETTINGS_OLD "E:\\UDATA\\" GXB_TITLE_ID_TEXT "\\settings.bad.ini"
#define GXB_SETTINGS_SPARE "E:\\TDATA\\" GXB_TITLE_ID_TEXT "\\settings.bak"

namespace gxb {
namespace {

using settings_io::Io;

constexpr SettingKind kRange = SettingKind::kRange, kChoice = SettingKind::kChoice;
constexpr SettingPage kVideo = SettingPage::kVideo, kControls = SettingPage::kControls, kSound = SettingPage::kSound,
                      kSystem = SettingPage::kSystem;

#define GXB_RANGE(name, min, max, step, preset, unit) name, kRange, min, max, step, preset, unit, {}
// The last value is a word, not a number: the port chooses
#define GXB_RANGE_AUTO(name, min, max, step, unit) name, kRange, min, (max) + 1, step, (max) + 1, unit, {"auto"}
#define GXB_CHOICE2(name, preset, a, b) name, kChoice, 0, 1, 1, preset, "", {a, b}
#define GXB_CHOICE3(name, preset, a, b, c) name, kChoice, 0, 2, 1, preset, "", {a, b, c}
#define GXB_CHOICE4(name, preset, a, b, c, d) name, kChoice, 0, 3, 1, preset, "", {a, b, c, d}
#define GXB_SWITCH(name, preset) GXB_CHOICE2(name, preset, "off", "on")

// name, type, range, default; page, needs a restart, the feature is there; the row's text; its line of help.
const SettingInfo kTable[] = {
    {GXB_CHOICE2("output", 0, "480p", "480i"), kVideo, true, true, "Video output", "480p needs component cables and the dashboard's setting."},
    {GXB_CHOICE3("widescreen", 0, "auto", "on", "off"), kVideo, true, true, "Widescreen", "auto follows the dashboard."},
    {GXB_RANGE_AUTO("picture_width", 85, 100, 1, "%"), kVideo, false, true, "Picture width", "Until the TV shows the whole green frame. auto is as on a Wii."},
    {GXB_RANGE_AUTO("picture_height", 85, 100, 1, "%"), kVideo, false, true, "Picture height", "Until the TV shows the whole green frame."},
    {GXB_RANGE("picture_across", -48, 48, 2, 0, ""), kVideo, false, true, "Move right, left", "Minus is left. Only as far as there is room."},
    {GXB_RANGE("picture_down", -48, 48, 2, 0, ""), kVideo, false, true, "Move down, up", "Minus is up. Only as far as there is room."},
    {GXB_CHOICE2("frame_rate", 0, "30", "60"), kVideo, false, false, "Frame rate", "60 when there is time for it."},
    {GXB_CHOICE3("bloom", 0, "full", "simple", "off"), kVideo, false, true, "Bloom", "The glow around bright things."},
    {GXB_SWITCH("flicker_filter", 1), kVideo, false, false, "Flicker filter", "Calms thin lines on interlaced screens."},
    {GXB_SWITCH("fps_counter", 0), kVideo, false, true, "FPS counter", "Pictures per second in a corner. 30 is full speed."},
    {GXB_CHOICE2("right_stick", 0, "pointer", "camera"), kControls, false, true, "Right stick", "camera: a light pull on the right trigger aims the star."},
    {GXB_RANGE("pointer_speed", 50, 200, 10, 100, "%"), kControls, false, true, "Pointer speed", "How fast the star pointer moves."},
    {GXB_SWITCH("pointer_magnet", 1), kControls, false, true, "Pointer magnet", "The pointer leans toward targets."},
    {GXB_SWITCH("auto_star_bits", 1), kControls, false, true, "Auto-grab bits", "Star Bits near you come by themselves."},
    {GXB_SWITCH("invert_x", 0), kControls, false, true, "Invert camera X", "Turns the camera the other way, sideways."},
    {GXB_SWITCH("invert_y", 0), kControls, false, true, "Invert camera Y", "Turns the camera the other way, up and down."},
    {GXB_RANGE("rumble", 0, 100, 10, 100, "%"), kControls, false, true, "Rumble", "Motor strength. 0% turns it off."},
    {GXB_RANGE("dead_zone", 0, 50, 2, 24, "%"), kControls, false, true, "Dead zone", "Stick travel that is ignored. Raise it if it drifts."},
    {GXB_RANGE("tilt_strength", 50, 150, 10, 100, "%"), kControls, false, true, "Tilt strength", "How far the stick tilts."},
    {GXB_RANGE("music_volume", 0, 100, 10, 100, "%"), kSound, false, true, "Music", "Volume of the music."},
    {GXB_RANGE("effects_volume", 0, 100, 10, 100, "%"), kSound, false, true, "Effects", "Volume of the sound effects."},
    {GXB_RANGE("remote_sounds", 0, 100, 10, 100, "%"), kSound, false, true, "Remote sounds", "The Remote's speaker, on the TV."},
    // First on its page, the last one: Back, then L leads to it, whatever the words around it say
    {GXB_CHOICE4("language", 0, "xbox", "english", "french", "spanish"), kSystem, true, true, "Language", "Xbox setting: the dashboard's language."},
    {GXB_SWITCH("debug_mode", 0), kSystem, false, true, "Debug mode", "X and Y together at the title: the list of stages."},
    {GXB_SWITCH("log_file", 1), kSystem, false, false, "Log file", "Writes boot.log."},
};
static_assert(sizeof kTable / sizeof kTable[0] == GXB_SETTINGS, "one line for each GxbSetting");

// The file. A generated one is under 2 KB; the rest is room for a person's own lines.
constexpr unsigned kMost = 6144;
constexpr unsigned kLineMost = 160;  // the longest line we write
constexpr unsigned kHeadBytes = 512, kMagic = 0x54535847u /* GXST */, kVersion = 1;
constexpr unsigned kTries = 3;

struct Head {
    uint32_t magic, version, marked, bytes, text_crc, crc;
};

int values[GXB_SETTINGS], stored[GXB_SETTINGS];
char text[kMost];                        // the file as it was last read or written
alignas(4) char spare[kHeadBytes + kMost];  // header and text; also where the next text is put together
char* const next = spare + kHeadBytes;
unsigned text_bytes;
int problems;
bool ini_suspect;  // a write of settings.ini failed: the spare copy is the good one and isn't touched before the next try

uint32_t crc32(const void* data, unsigned bytes) {
    uint32_t crc = ~0u;
    for (const uint8_t* at = static_cast<const uint8_t*>(data); bytes; --bytes) {
        crc ^= *at++;
        for (int i = 0; i < 8; ++i) crc = crc >> 1 ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

int preset(int id) { return kTable[id].preset; }

// --- reading and writing lines ----------------------------------------------------------------------------------------

struct Span {
    const char* at;
    unsigned length;
};

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

Span trimmed(const char* at, const char* end) {
    while (at < end && is_space(*at)) ++at;
    while (end > at && is_space(end[-1])) --end;
    return {at, static_cast<unsigned>(end - at)};
}

bool same(Span a, const char* word) {
    unsigned i = 0;
    for (; i < a.length && word[i]; ++i) {
        const char c = a.at[i];
        if ((c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c) != word[i]) return false;
    }
    return i == a.length && !word[i];
}

struct Line {
    Span whole;    // with its line end
    Span value;
    Span comment;  // from ';' or '#', without the line end
    int id;        // -1: not one of ours
};

Line take_line(const char*& at, const char* end) {
    const char* const from = at;
    while (at < end && *at != '\n') ++at;
    const char* stop = at;
    if (at < end) ++at;
    Line line = {{from, static_cast<unsigned>(at - from)}, {from, 0}, {from, 0}, -1};
    const char* comment = from;
    while (comment < stop && *comment != ';' && *comment != '#') ++comment;
    line.comment = trimmed(comment, stop);
    const char* equals = from;
    while (equals < comment && *equals != '=') ++equals;
    if (equals == comment) return line;
    const Span name = trimmed(from, equals);
    for (int i = 0; i < GXB_SETTINGS; ++i) {
        if (same(name, kTable[i].name)) line.id = i;
    }
    line.value = trimmed(equals + 1, comment);
    return line;
}

// False: not a value this setting can have.
bool parse(int id, Span from, int& value) {
    const SettingInfo& s = kTable[id];
    if (s.kind == kChoice) {
        for (int i = 0; i <= s.max; ++i) {
            if (same(from, s.choices[i])) return value = i, true;
        }
        if (s.max == 1 && same({s.choices[0], 3}, "off")) {  // a switch
            if (same(from, "0") || same(from, "no") || same(from, "false")) return value = 0, true;
            if (same(from, "1") || same(from, "yes") || same(from, "true")) return value = 1, true;
        }
        return false;
    }
    if (from.length && from.at[from.length - 1] == '%') {
        from = trimmed(from.at, from.at + from.length - 1);
    }
    if (s.choices[0] && same(from, s.choices[0])) return value = s.max, true;
    const bool minus = from.length && from.at[0] == '-';
    if (minus) ++from.at, --from.length;
    if (!from.length || from.length > 6) return false;
    int number = 0;
    for (unsigned i = 0; i < from.length; ++i) {
        if (from.at[i] < '0' || from.at[i] > '9') return false;
        number = number * 10 + (from.at[i] - '0');
    }
    if (minus) number = -number;
    if (number < s.min || number > s.max - (s.choices[0] ? 1 : 0)) return false;
    return value = number, true;
}

struct Out {
    unsigned at = 0;
    bool add(const char* from, unsigned bytes) {
        if (bytes > kMost - at) return false;
        memcpy(next + at, from, bytes);
        at += bytes;
        return true;
    }
};

// "name = value    ; comment". The comment a person wrote stays.
unsigned make_line(char (&line)[kLineMost], int id, Span comment) {
    const SettingInfo& s = kTable[id];
    char value[8];
    if (s.kind == kChoice) snprintf(value, sizeof value, "%s", s.choices[values[id]]);
    else if (s.choices[0] && values[id] == s.max) snprintf(value, sizeof value, "%s", s.choices[0]);
    else snprintf(value, sizeof value, "%d", values[id]);
    char left[40];
    snprintf(left, sizeof left, "%s = %s", s.name, value);
    int length;
    if (comment.length) {
        length = snprintf(line, sizeof line, "%-24s %.*s", left, static_cast<int>(comment.length > 100 ? 100 : comment.length), comment.at);
    } else if (s.kind == kChoice) {
        const char *const third = s.max > 1 ? s.choices[2] : "", *const fourth = s.max > 2 ? s.choices[3] : "";
        length = snprintf(line, sizeof line, "%-24s ; %s, %s%s%s%s%s. %s%s", left, s.choices[0], s.choices[1], s.max > 1 ? ", " : "", third,
                          s.max > 2 ? ", " : "", fourth, s.help, s.ready ? "" : " Not used yet.");
    } else {
        length = snprintf(line, sizeof line, "%-24s ; %d to %d%s%s. %s%s", left, s.min, s.choices[0] ? s.max - 1 : s.max, s.choices[0] ? ", " : "",
                          s.choices[0] ? s.choices[0] : "", s.help, s.ready ? "" : " Not used yet.");
    }
    const unsigned n = length < static_cast<int>(sizeof line) - 2 ? static_cast<unsigned>(length) : sizeof line - 3;
    line[n] = '\r';
    line[n + 1] = '\n';
    return n + 2;
}

// Puts the new file together in `next`, from the old text and `values`.
unsigned compose(const char* old, unsigned old_bytes) {
    static const char kTop[] =
        "; Galaxy-Box settings. One \"name = value\" a line; change them here or with Back in the game.\r\n"
        "; A value that can't be read goes back to its default. Delete this file to get all defaults.\r\n";
    Out out;
    if (!old_bytes) out.add(kTop, sizeof kTop - 1);
    bool written[GXB_SETTINGS] = {};
    unsigned left = GXB_SETTINGS * kLineMost;  // room kept for the settings that aren't in the text yet
    for (const char *at = old, *end = old + old_bytes; at < end;) {
        const Line line = take_line(at, end);
        if (line.id < 0) {
            if (out.at + line.whole.length + left > kMost || !out.add(line.whole.at, line.whole.length)) {
                gxb_log("[settings] no room: a line of the file is dropped");
            }
            continue;
        }
        if (written[line.id]) continue;  // the first one counts
        written[line.id] = true;
        left -= kLineMost;
        int value;
        const bool keep = parse(line.id, line.value, value) && value == values[line.id];
        if (keep) {
            out.add(line.whole.at, line.whole.length);
        } else {
            char made[kLineMost];
            out.add(made, make_line(made, line.id, line.comment));
        }
    }
    if (out.at && next[out.at - 1] != '\n') out.add("\r\n", 2);
    for (int i = 0; i < GXB_SETTINGS; ++i) {
        if (written[i]) continue;
        char made[kLineMost];
        out.add(made, make_line(made, i, {"", 0}));
    }
    return out.at;
}

// --- the two files ----------------------------------------------------------------------------------------------------

Io read_file(const char* path, void* to, unsigned room, unsigned& bytes) {
    Io result = Io::kError;
    for (unsigned i = 0; i < kTries && result == Io::kError; ++i) result = settings_io::read(path, to, room, bytes);
    return result;
}

bool write_file(const char* path, const void* data, unsigned bytes) { return settings_io::write(path, data, bytes) == Io::kOk; }

// The spare copy, with `bytes` of text already behind the header.
bool write_spare(unsigned bytes, bool marked) {
    Head head = {kMagic, kVersion, marked, bytes, crc32(next, bytes), 0};
    head.crc = crc32(&head, sizeof head - sizeof head.crc);
    memset(spare, 0, kHeadBytes);
    memcpy(spare, &head, sizeof head);
    return write_file(GXB_SETTINGS_SPARE, spare, kHeadBytes + bytes);
}

// Reads it into `spare`. False: there is none, or it isn't whole.
bool read_spare(Head& head) {
    unsigned size = 0;
    if (read_file(GXB_SETTINGS_SPARE, spare, sizeof spare, size) != Io::kOk || size < kHeadBytes || size > sizeof spare) return false;
    memcpy(&head, spare, sizeof head);
    return head.magic == kMagic && head.version == kVersion && head.crc == crc32(&head, sizeof head - sizeof head.crc) &&
           head.bytes <= size - kHeadBytes && head.text_crc == crc32(next, head.bytes);
}

// The text in `next` becomes the file.
bool commit(unsigned bytes) {
    const bool spared = !ini_suspect && write_spare(bytes, true);
    if (!write_file(GXB_SETTINGS_INI, next, bytes)) {
        ini_suspect = true;
        gxb_log("[settings] settings.ini can't be written");
        return false;
    }
    ini_suspect = false;
    memcpy(text, next, bytes);
    text_bytes = bytes;
    if (!write_spare(bytes, false) && !spared) gxb_log("[settings] the spare copy can't be written");
    return true;
}

bool looks_like_text(const char* from, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) {
        const unsigned char c = static_cast<unsigned char>(from[i]);
        if (c < 32 && c != '\r' && c != '\n' && c != '\t' && c != 26 /* Ctrl-Z of old editors */) return false;
    }
    return true;
}

// Takes `values` from `text`. Returns how many lines were wrong; `missing`: how many settings the text doesn't have.
int parse_text(int& missing) {
    int wrong = 0;
    bool seen[GXB_SETTINGS] = {};
    for (int i = 0; i < GXB_SETTINGS; ++i) values[i] = preset(i);
    const char* at = text;
    const char* const end = text + text_bytes;
    if (text_bytes >= 3 && !memcmp(at, "\xEF\xBB\xBF", 3)) at += 3;  // Notepad
    while (at < end) {
        const Line line = take_line(at, end);
        if (line.id < 0) continue;
        const char* name = kTable[line.id].name;
        if (seen[line.id]) {
            gxb_log("[settings] %s is there twice: the first one counts", name);
            ++wrong;
            continue;
        }
        seen[line.id] = true;
        if (!parse(line.id, line.value, values[line.id])) {
            gxb_log("[settings] bad value for %s: \"%.*s\". The default is used", name,
                    static_cast<int>(line.value.length > 40 ? 40 : line.value.length), line.value.at);
            ++wrong;
        }
    }
    missing = 0;
    for (bool there : seen) missing += !there;
    return wrong;
}

}  // namespace

const SettingInfo& setting_info(int id) { return kTable[id >= 0 && id < GXB_SETTINGS ? id : 0]; }

}  // namespace gxb

using namespace gxb;

void gxb_settings_load(void) {
    problems = 0;
    ini_suspect = false;
    settings_io::folder("E:\\UDATA");
    settings_io::folder("E:\\UDATA\\" GXB_TITLE_ID_TEXT);
    settings_io::folder("E:\\TDATA");
    settings_io::folder("E:\\TDATA\\" GXB_TITLE_ID_TEXT);

    Head head;
    const bool spared = read_spare(head);
    unsigned size = 0;
    const Io opened = read_file(GXB_SETTINGS_INI, text, sizeof text, size);
    text_bytes = opened == Io::kOk ? size < sizeof text ? size : sizeof text : 0;
    const bool damaged = opened == Io::kError || (opened == Io::kOk && (size > kMost || !looks_like_text(text, text_bytes)));
    bool rewrite = false;

    if (spared && head.marked && !(opened == Io::kOk && size == head.bytes && !memcmp(text, next, size))) {
        gxb_log("[settings] a save was cut off: settings.ini is written again from the spare copy");
        memcpy(text, next, head.bytes);
        text_bytes = head.bytes;
        ini_suspect = true;  // the spare copy stays as it is until settings.ini is whole
        ++problems;
        rewrite = true;
    } else if (damaged) {
        ++problems;
        rewrite = true;
        if (text_bytes) write_file(GXB_SETTINGS_OLD, text, text_bytes);
        if (spared) {
            gxb_log("[settings] settings.ini is damaged: the spare copy is used");
            memcpy(text, next, head.bytes);
            text_bytes = head.bytes;
            ini_suspect = true;
        } else {
            gxb_log("[settings] settings.ini is damaged: all defaults");
            text_bytes = 0;
        }
    } else if (opened == Io::kMissing) {
        gxb_log("[settings] no settings.ini: written with the defaults");
        rewrite = true;
    }

    int missing = 0;
    const int wrong = parse_text(missing);
    problems += wrong;
    if (wrong && !damaged) write_file(GXB_SETTINGS_OLD, text, text_bytes);
    if (wrong || (missing && text_bytes)) rewrite = true;
    for (int i = 0; i < GXB_SETTINGS; ++i) stored[i] = values[i];

    if (rewrite) {
        const unsigned bytes = compose(text, text_bytes);
        if (!commit(bytes)) {
            memcpy(text, next, bytes);  // what the next save builds on
            text_bytes = bytes;
        }
    } else if (!spared || head.marked || head.bytes != text_bytes || memcmp(next, text, text_bytes)) {
        memcpy(next, text, text_bytes);  // a person changed it: the spare copy follows
        write_spare(text_bytes, false);
    }
    char some[4];
    if (settings_io::read(GXB_DEBUG_MODE_FILE, some, sizeof some, size) == Io::kOk) {
        gxb_log("[settings] debugmode.txt is there: Debug mode is on");
        values[GXB_SET_DEBUG_MODE] = stored[GXB_SET_DEBUG_MODE] = 1;
    }
    gxb_log("[settings] loaded, %d problems", problems);
}

int gxb_settings_problems(void) { return problems; }

int gxb_setting(int id) { return id >= 0 && id < GXB_SETTINGS ? values[id] : 0; }

void gxb_setting_set(int id, int value) {
    if (id < 0 || id >= GXB_SETTINGS) return;
    const SettingInfo& s = setting_info(id);
    values[id] = value < s.min ? s.min : value > s.max ? s.max : value;
}

void gxb_settings_defaults(void) {
    for (int i = 0; i < GXB_SETTINGS; ++i) values[i] = preset(i);
}

int gxb_settings_dirty(void) {
    for (int i = 0; i < GXB_SETTINGS; ++i) {
        if (values[i] != stored[i]) return 1;
    }
    return ini_suspect;
}

int gxb_settings_save(void) {
    if (!gxb_settings_dirty()) return 1;
    if (!commit(compose(text, text_bytes))) return 0;
    for (int i = 0; i < GXB_SETTINGS; ++i) stored[i] = values[i];
    gxb_log("[settings] saved");
    return 1;
}

// --- the drive --------------------------------------------------------------------------------------------------------

#ifndef GXB_SETTINGS_TEST
namespace gxb::settings_io {
#ifdef GXB_HOST  // the host build keeps no settings: every run is the same
Io folder(const char*) { return Io::kOk; }
Io read(const char*, void*, unsigned, unsigned&) { return Io::kMissing; }
Io write(const char*, const void*, unsigned) { return Io::kOk; }
#else
Io folder(const char* path) {
    return CreateDirectoryA(path, nullptr) || GetLastError() == ERROR_ALREADY_EXISTS ? Io::kOk : Io::kError;
}

Io read(const char* path, void* to, unsigned room, unsigned& bytes) {
#if GXB_DEVELOPER
    if (gxb_autopad_on()) return Io::kMissing;  // a script plays with the defaults, and leaves the owner's settings alone
#endif
    const HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return Io::kMissing;
        gxb_log("[settings] can't open %s: error %lu", path, error);
        return Io::kError;
    }
    bytes = GetFileSize(file, nullptr);
    const DWORD wanted = bytes < room ? bytes : room;
    DWORD done = 0;
    const bool good = ReadFile(file, to, wanted, &done, nullptr) && done == wanted;
    if (!good) gxb_log("[settings] can't read %s: error %lu", path, GetLastError());
    CloseHandle(file);
    return good ? Io::kOk : Io::kError;
}

Io write(const char* path, const void* data, unsigned bytes) {
#if GXB_DEVELOPER
    if (gxb_autopad_on()) return Io::kOk;
#endif
    HANDLE file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED && SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL)) {
        file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (file == INVALID_HANDLE_VALUE) {
        gxb_log("[settings] can't make %s: error %lu", path, GetLastError());
        return Io::kError;
    }
    DWORD done = 0;
    bool good = WriteFile(file, data, bytes, &done, nullptr) && done == bytes && SetEndOfFile(file) && FlushFileBuffers(file) &&
                SetFilePointer(file, 0, nullptr, FILE_BEGIN) == 0;
    for (unsigned at = 0; at < bytes && good; at += 512) {
        unsigned char back[512];
        const DWORD part = bytes - at < sizeof back ? bytes - at : sizeof back;
        good = ReadFile(file, back, part, &done, nullptr) && done == part && !memcmp(back, static_cast<const char*>(data) + at, part);
    }
    if (!good) gxb_log("[settings] can't write %s: error %lu", path, GetLastError());
    CloseHandle(file);
    return good ? Io::kOk : Io::kError;
}
#endif
}  // namespace gxb::settings_io
#endif

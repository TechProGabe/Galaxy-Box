// SPDX-License-Identifier: GPL-3.0-only
//
// src/port/settings.cpp on the made-up FATX drive of tests/nand/: damage, round trips and power cuts.
#include "drive_io.h"

// --- helpers -----------------------------------------------------------------------------------------------------------

#define INI "E:\\UDATA\\47580001\\settings.ini"
#define OLD "E:\\UDATA\\47580001\\settings.bad.ini"
#define SPARE "E:\\TDATA\\47580001\\settings.bak"

using gxb::setting_info;
using Values = std::vector<int>;
namespace io = gxb::settings_io;

static Values values() {
    Values v;
    for (int i = 0; i < GXB_SETTINGS; ++i) v.push_back(gxb_setting(i));
    return v;
}
static Values defaults() {
    Values v;
    for (int i = 0; i < GXB_SETTINGS; ++i) v.push_back(setting_info(i).preset);
    return v;
}
static void set_all(const Values& v) {
    for (int i = 0; i < GXB_SETTINGS; ++i) gxb_setting_set(i, v[i]);
}
static Values some(unsigned seed) {
    std::mt19937 random(seed);
    Values v;
    for (int i = 0; i < GXB_SETTINGS; ++i) {
        const auto& s = setting_info(i);
        v.push_back(s.min + static_cast<int>(random() % ((s.max - s.min) / s.step + 1)) * s.step);
    }
    return v;
}
static bool in_range(const Values& v) {
    for (int i = 0; i < GXB_SETTINGS; ++i) {
        if (v[i] < setting_info(i).min || v[i] > setting_info(i).max) return false;
    }
    return true;
}
static std::string file(const char* path) {
    char data[16384];
    unsigned bytes = 0;
    if (io::read(path, data, sizeof data, bytes) != io::Io::kOk) return "<none>";
    return std::string(data, bytes);
}
static void put(const char* path, const std::string& text) { CHECK(io::write(path, text.data(), text.size()) == io::Io::kOk); }
static void load() {
    logged.clear();
    gxb_settings_load();
}
static bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

static void basics() {
    Drive d(64);
    drive = &d;
    load();
    CHECK(values() == defaults() && !gxb_settings_problems() && !gxb_settings_dirty());
    const std::string first = file(INI);
    for (int i = 0; i < GXB_SETTINGS; ++i) {  // every line is there, with its whole comment
        const auto& s = setting_info(i);
        CHECK(has(first, (std::string("\n") + s.name + " = ").c_str()) && has(first, s.help));
        CHECK(std::strlen(s.label) <= 18 && std::strlen(s.help) <= 66);
        CHECK(s.preset >= s.min && s.preset <= s.max);
    }
    d.written.clear();
    load();
    CHECK(file(INI) == first && !gxb_settings_problems() && d.written.empty());  // nothing to do, nothing written

    for (int i = 0; i < GXB_SETTINGS; ++i) {  // round trip of every value of every setting
        const auto& s = setting_info(i);
        for (int v = s.min; v <= s.max; v += s.step) {
            gxb_setting_set(i, v);
            const Values want = values();
            CHECK(gxb_settings_save());
            load();
            CHECK(values() == want && !gxb_settings_problems());
        }
    }
    // Beside the game lies debugmode.txt, from the page: Debug mode is on at every start, whatever settings.ini says, and nothing is written
    gxb_settings_defaults();
    gxb_settings_save();
    io::debug_file = "Debug mode is on.";
    d.written.clear();
    load();
    CHECK(gxb_setting(GXB_SET_DEBUG_MODE) == 1 && !gxb_settings_dirty() && !gxb_settings_problems() && d.written.empty());
    CHECK(has(file(INI), "debug_mode = off"));
    io::debug_file = nullptr;
    load();
    CHECK(values() == defaults());
    gxb_setting_set(GXB_SET_RUMBLE, 1000);
    CHECK(gxb_setting(GXB_SET_RUMBLE) == 100);
    gxb_settings_defaults();
    CHECK(values() == defaults());

    // A person's file: other order, capitals, their own lines and comments, other spellings. Nothing of it changes.
    const std::string mine = "\xEF\xBB\xBF# my notes\n\n[controls]\n  RUMBLE=40 ; soft\nled_colour = blue\nfps_counter = yes\n"
                             "dead_zone = 30%\nnot a setting at all\n";
    put(INI, mine);
    load();
    CHECK(!gxb_settings_problems() && gxb_setting(GXB_SET_RUMBLE) == 40 && gxb_setting(GXB_SET_FPS_COUNTER) == 1 &&
          gxb_setting(GXB_SET_DEAD_ZONE) == 30);
    std::string now = file(INI);
    CHECK(now.compare(0, mine.size(), mine) == 0);  // the missing settings were added after it
    gxb_setting_set(GXB_SET_RUMBLE, 70);
    CHECK(gxb_settings_save());
    now = file(INI);
    CHECK(has(now, "rumble = 70") && has(now, "; soft") && has(now, "led_colour = blue\n") && has(now, "[controls]\n") &&
          has(now, "fps_counter = yes\n") && has(now, "not a setting at all\n"));

    // A range with a word for its last value, and one that goes below 0. The number behind the word is nobody's to write.
    put(INI, "picture_width = AUTO\npicture_height = 90\npicture_across = -12\npicture_down = 4\n");
    load();
    CHECK(!gxb_settings_problems() && gxb_setting(GXB_SET_PICTURE_WIDTH) == setting_info(GXB_SET_PICTURE_WIDTH).max &&
          gxb_setting(GXB_SET_PICTURE_HEIGHT) == 90 && gxb_setting(GXB_SET_PICTURE_ACROSS) == -12 && gxb_setting(GXB_SET_PICTURE_DOWN) == 4);
    put(INI, "picture_width = 101\npicture_height = -90\npicture_across = -49\npicture_down = -\nrumble = auto\n");
    load();
    CHECK(gxb_settings_problems() == 5 && values() == defaults() && has(file(INI), "picture_width = auto ") && has(file(INI), "85 to 100, auto."));

    // Bad values: the default, named in the log, the file as it was kept.
    const std::string bad = "rumble = lots\ndead_zone = 51\npointer_speed = -10\nright_stick = both\nrumble = 20\nkeep = me\n";
    put(INI, bad);
    load();
    CHECK(gxb_settings_problems() == 5 && values() == defaults());
    CHECK(has(logged, "bad value for rumble: \"lots\"") && has(logged, "dead_zone") && has(logged, "pointer_speed") &&
          has(logged, "right_stick") && has(logged, "twice"));
    CHECK(file(OLD) == bad && has(file(INI), "keep = me\n") && has(file(INI), "rumble = 100"));
    load();
    CHECK(!gxb_settings_problems());

    // Missing: defaults, also with a spare copy around (deleting the file is how a person starts again).
    gxb_setting_set(GXB_SET_RUMBLE, 30);
    CHECK(gxb_settings_save() && d.remove(INI));
    load();
    CHECK(values() == defaults() && !gxb_settings_problems());

    // Unreadable or noise: the spare copy, or without one the defaults. Never a stop.
    gxb_setting_set(GXB_SET_RUMBLE, 30);
    CHECK(gxb_settings_save());
    for (unsigned sector : d.sectors_of(INI)) d.bad_reads[sector] = 1000;
    load();
    CHECK(gxb_setting(GXB_SET_RUMBLE) == 30 && gxb_settings_problems() == 1);
    d.bad_reads.clear();
    put(INI, std::string("\0\1\2\3", 4));
    load();
    CHECK(gxb_setting(GXB_SET_RUMBLE) == 30 && gxb_settings_problems() == 1 && file(OLD) == std::string("\0\1\2\3", 4));
    put(INI, std::string(7000, 'a'));
    CHECK(d.remove(SPARE));
    load();
    CHECK(values() == defaults() && gxb_settings_problems() == 1 && file(INI).size() < 3000);

    // A full room of a person's lines: whole lines go, the settings stay.
    std::string large = "rumble = 40\n";
    while (large.size() < 6000) large += "a line of a person's own that is kept while there is room\n";
    put(INI, large);
    load();
    CHECK(gxb_setting(GXB_SET_RUMBLE) == 40 && file(INI).size() <= 6144);
    load();
    CHECK(gxb_setting(GXB_SET_RUMBLE) == 40 && !gxb_settings_problems() && has(file(INI), "dead_zone = 24"));

    // A drive that takes nothing: the values count for this run, and the boot goes on.
    d.refuse_writes = true;
    load();
    gxb_setting_set(GXB_SET_RUMBLE, 10);
    CHECK(!gxb_settings_save() && gxb_setting(GXB_SET_RUMBLE) == 10);
    d.refuse_writes = false;
    CHECK(gxb_settings_save());
    load();
    CHECK(gxb_setting(GXB_SET_RUMBLE) == 10);
    d.dead = true;
    load();
    CHECK(values() == defaults());
    d.dead = false;
}

// Every byte of a file replaced, and the file cut at every length, with the spare copy and without.
static int damage() {
    Drive d(64);
    drive = &d;
    load();
    put(INI, "mine = 1 ; own\r\n" + file(INI));
    load();
    set_all(some(7));
    CHECK(gxb_settings_save());
    const std::string good = file(INI), spare = file(SPARE);
    const Values kept = values();
    int cases = 0;
    auto one = [&](const std::string& damaged, bool with_spare) {
        if (with_spare) put(SPARE, spare);
        else if (file(SPARE) != "<none>") CHECK(d.remove(SPARE));
        put(INI, damaged);
        load();
        CHECK(in_range(values()));
        const Values loaded = values();
        const std::string after = file(INI);
        load();  // repaired once and for all
        CHECK(!gxb_settings_problems() && values() == loaded && file(INI) == after);
        ++cases;
    };
    for (unsigned n = 0; n <= good.size(); ++n) {
        one(good.substr(0, n), n & 1);
        if (n > good.find("\noutput") && n % 37 == 0) CHECK(has(file(INI), "mine = 1 ; own"));
    }
    for (unsigned i = 0; i < good.size(); ++i) {
        for (const char with : {'\0', 'x', '9', '\n', '=', ';', '\xFF'}) {
            std::string damaged = good;
            damaged[i] = with;
            one(damaged, (i + static_cast<unsigned>(with)) & 1);
            if (with == '\0' && (i + static_cast<unsigned>(with) & 1)) CHECK(values() == kept);  // the spare copy's
        }
    }
    // The spare copy damaged instead: settings.ini counts, whatever the other says.
    put(INI, good);
    for (unsigned i = 0; i < spare.size(); i += i < 40 ? 1 : 13) {
        std::string damaged = spare;
        damaged[i] ^= 0x41;
        put(SPARE, damaged);
        put(INI, good);
        load();
        CHECK(values() == kept && !gxb_settings_problems());
        ++cases;
        damaged = spare.substr(0, i);
        put(SPARE, damaged);
        load();
        CHECK(values() == kept && !gxb_settings_problems());
        ++cases;
    }
    return cases;
}

// The power goes at every step of a save, in every way fatx.h knows. After it the settings are all old or all new.
static long stuck_ones;

static long power(unsigned seeds, bool lies) {
    long cases = 0;
    const Values old = some(1), fresh = some(2);
    Drive base(64);
    drive = &base;
    load();
    put(INI, "mine = 1\r\n" + file(INI));
    load();
    set_all(old);
    CHECK(gxb_settings_save());
    base.flush();
    base.flush_lies = lies;

    Drive whole = base;
    drive = &whole;
    load();
    set_all(fresh);
    const long from = whole.steps;
    CHECK(gxb_settings_save());
    const long steps = whole.steps - from;

    for (long cut = 0; cut < steps; ++cut) {
        for (int after = 0; after < kAfters; ++after) {
            for (unsigned seed = 0; seed < seeds; ++seed) {
                Drive d = base;
                drive = &d;
                load();
                set_all(fresh);
                d.cut_at = d.steps + cut;
                bool gone = false;
                try {
                    gxb_settings_save();
                } catch (PowerCut&) {
                    gone = true;
                }
                CHECK(gone);
                d.lose_power(static_cast<After>(after), seed * 131 + static_cast<unsigned>(cut));
                // The next start, sometimes with a second cut in the middle of its repair. Not when a file's folder went with the
                // first one: making the file again writes the drive's file table, and a cut there is beyond any file.
                if ((seed & 1) && d.entry_sector(INI) && d.entry_sector(SPARE)) {
                    d.cut_at = d.steps + seed % 7;
                    try {
                        load();
                        d.cut_at = -1;
                    } catch (PowerCut&) {
                        d.lose_power(static_cast<After>((after + 1) % kAfters), seed);
                    }
                }
                load();
                const Values got = values();
                // A folder sector left as noise or unreadable takes settings.ini away until the drive's folder is whole again. Then the
                // spare copy still has it all, and every start says so and uses it.
                const bool stuck = has(logged, "settings.ini can't be written");
                if (!lies) {
                    CHECK(got == old || got == fresh);
                    CHECK(has(file(stuck ? SPARE : INI), "mine = 1"));
                } else {
                    CHECK(in_range(got));
                }
                load();
                CHECK(values() == got && (stuck || !gxb_settings_problems()));
                // Only a folder sector that was left as noise or unreadable does that.
                CHECK(!stuck || lies || after == static_cast<int>(After::kGarbage) || after == static_cast<int>(After::kUnreadable));
                stuck_ones += stuck;
                ++cases;
            }
        }
    }
    // And of the very first start.
    Drive empty(64);
    empty.flush_lies = lies;
    Drive first = empty;
    drive = &first;
    load();
    for (long cut = 0; cut < first.steps; ++cut) {
        for (int after = 0; after < kAfters; ++after) {
            Drive d = empty;
            drive = &d;
            d.cut_at = cut;
            try {
                load();
                CHECK(false);
            } catch (PowerCut&) {
            }
            d.lose_power(static_cast<After>(after), static_cast<unsigned>(cut));
            load();
            CHECK(values() == defaults() || lies);
            CHECK(in_range(values()));
            ++cases;
        }
    }
    return cases;
}

int main(int argc, char** argv) {
    const bool quick = argc > 1 && !std::strcmp(argv[1], "quick");
    basics();
    std::printf("settings: defaults, every value there and back, a person's file, bad values, no drive: fine\n");
    std::printf("settings: %d damaged and cut files: fine\n", damage());
    const long cuts = power(quick ? 2 : 24, false);
    std::printf("settings: %ld power cuts, all old or all new (%ld left its folder broken, the spare copy used): fine\n", cuts, stuck_ones);
    std::printf("settings: %ld power cuts on a drive that says it flushed: nothing out of range\n", power(quick ? 1 : 4, true));
}

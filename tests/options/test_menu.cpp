// SPDX-License-Identifier: GPL-3.0-only
//
// The options screen (src/port/options/) driven by scripted pads, and what it draws. Built twice: with the rows that have a
// feature, and with GXB_OPTIONS_ALL_ROWS, as the screen will be later.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "gxb/camera_mode.h"
#include "gxb/options.h"
#include "gxb/video.h"
#include "gxb/video_core.h"
#include "sdk/wpad/remote.h"

#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            std::exit(1); \
        } \
    } while (0)

extern "C" void gxb_log(const char*, ...) {}

// The pads, the settings' drive and what apply.cpp calls.
static int rumble_set = -1, dead_set = -1, music_set = -1, effects_set = -1, remote_set = -1;
void gxb_volume_set(int music, int effects, int remote) { music_set = music, effects_set = effects, remote_set = remote; }
static GxbPad pads[GXB_PADS];
extern "C" {
int gxb_bloom = -1;
static int adjusted[4] = {-1, -1, -1, -1};
void gxb_video_adjust(int width, int height, int across, int down) { adjusted[0] = width, adjusted[1] = height, adjusted[2] = across, adjusted[3] = down; }
GxbVideoArea gxb_video_area(void) {
    const auto a = gxb::core::picture_area(640, 456, {adjusted[0], adjusted[1], adjusted[2], adjusted[3]}, false, false, false);
    return {a.x, a.y, a.width, a.height};
}
void gxb_pad_set_rumble_strength(int percent) { rumble_set = percent; }
void gxb_pad_set_dead_zone(int percent) { dead_set = percent; }
unsigned gxb_pad_any(void) {
    unsigned held = 0;
    for (const GxbPad& pad : pads) held |= pad.held;
    return held;
}
const GxbPad* gxb_pad_get(int port) { return &pads[port & 3]; }
}
namespace gxb {
PointerFeel pointer_feel;
CameraFeel camera_feel;
namespace settings_io {
static std::string files[3];
static int writes;
static int which(const char* path) { return std::strstr(path, ".bak") ? 0 : std::strstr(path, "bad") ? 1 : 2; }
Io folder(const char*) { return Io::kOk; }
Io read(const char* path, void* to, unsigned room, unsigned& bytes) {
    const std::string& file = files[which(path)];
    if (file.empty()) return Io::kMissing;
    bytes = file.size();
    std::memcpy(to, file.data(), bytes < room ? bytes : room);
    return Io::kOk;
}
Io write(const char* path, const void* data, unsigned bytes) {
    ++writes;
    files[which(path)].assign(static_cast<const char*>(data), bytes);
    return Io::kOk;
}
}  // namespace settings_io
}  // namespace gxb

using gxb::Options;
using gxb::OptionsEvent;
using gxb::OptionsInput;

static uint32_t now_ms;
static OptionsEvent frame(Options& o, unsigned held, float x = 0, float y = 0) {
    now_ms += 33;
    return o.update({held, x, y}, now_ms);
}
static OptionsEvent tap(Options& o, unsigned button) {
    const OptionsEvent event = frame(o, button);
    frame(o, 0);
    return event;
}
static void go_to(Options& o, int row) {
    for (int i = 0; i <= o.rows(); ++i) {
        if (o.row(o.cursor()) == row) return;
        tap(o, GXB_PAD_DOWN);
    }
    CHECK(false);
}

// --- drawing -----------------------------------------------------------------------------------------------------------

static uint32_t screen[500 * 660];  // with room above, below and to the right to see a stray write
static long drawn;
static std::string ppm;

static void draw_and_check(const Options& o) {
    constexpr uint32_t kCanary = 0xDEADBEEF;
    for (uint32_t& p : screen) p = kCanary;
    uint32_t* const at = screen + 10 * 660;
    gxb_settings_apply();
    gxb::options_draw(at, 640, 480, 660 * 4, o);
    const int chosen = o.row(o.cursor());
    const bool framed = chosen >= GXB_SET_PICTURE_WIDTH && chosen <= GXB_SET_PICTURE_DOWN;
    const GxbVideoArea a = gxb_video_area();
    const auto edge = [&](int x, int y) {
        const int l = x - a.x, t = y - a.y, r = a.width - 1 - l, b = a.height - 1 - t;
        return framed && l >= 0 && t >= 0 && r >= 0 && b >= 0 && (l < 2 || t < 2 || r < 2 || b < 2);
    };
    for (int i = 0; i < 10 * 660; ++i) CHECK(screen[i] == kCanary && screen[490 * 660 + i] == kCanary);
    for (int y = 0; y < 480; ++y) {
        for (int x = 0; x < 660; ++x) {
            const uint32_t p = at[y * 660 + x];
            if (x >= 640) CHECK(p == kCanary);
            else if (edge(x, y)) CHECK(p == 0x4CD964 || (p & 0xFFFFFF) != 0);  // the frame, or a letter over it
            else if (x < 52 || x >= 588 || y < 39 || y >= 441) CHECK(p == 0);  // TV-safe borders
        }
    }
    ++drawn;
    if (!ppm.empty()) {
        if (std::FILE* f = std::fopen(ppm.c_str(), "wb")) {
            std::fprintf(f, "P6 640 480 255\n");
            for (int y = 0; y < 480; ++y) {
                for (int x = 0; x < 640; ++x) {
                    const uint32_t p = at[y * 660 + x];
                    const unsigned char rgb[3] = {static_cast<unsigned char>(p >> 16), static_cast<unsigned char>(p >> 8),
                                                  static_cast<unsigned char>(p)};
                    std::fwrite(rgb, 1, 3, f);
                }
            }
            std::fclose(f);
        }
        ppm.clear();
    }
}

// --- the menu ------------------------------------------------------------------------------------------------------------

static void rows_and_values(bool can_check) {
    gxb_settings_defaults();
    Options o;
    o.open(can_check, 0);
    frame(o, 0);  // nothing held
    std::set<int> rows;
    for (int i = 0; i < o.rows(); ++i) rows.insert(o.row(i));
#ifdef GXB_OPTIONS_ALL_ROWS
    CHECK(o.rows() == GXB_SETTINGS + 2 + can_check);
#else
    const std::set<int> want = can_check
        ? std::set<int>{GXB_SET_OUTPUT, GXB_SET_WIDESCREEN, GXB_SET_PICTURE_WIDTH, GXB_SET_PICTURE_HEIGHT, GXB_SET_PICTURE_ACROSS, GXB_SET_PICTURE_DOWN, GXB_SET_BLOOM, GXB_SET_FPS_COUNTER, GXB_SET_RIGHT_STICK, GXB_SET_POINTER_SPEED, GXB_SET_POINTER_MAGNET, GXB_SET_AUTO_STAR_BITS, GXB_SET_INVERT_X, GXB_SET_INVERT_Y, GXB_SET_RUMBLE, GXB_SET_DEAD_ZONE, GXB_SET_TILT_STRENGTH, GXB_SET_MUSIC, GXB_SET_EFFECTS, GXB_SET_REMOTE_SOUNDS, gxb::kRowCheckFiles, gxb::kRowDefaults, gxb::kRowQuit}
        : std::set<int>{GXB_SET_OUTPUT, GXB_SET_WIDESCREEN, GXB_SET_PICTURE_WIDTH, GXB_SET_PICTURE_HEIGHT, GXB_SET_PICTURE_ACROSS, GXB_SET_PICTURE_DOWN, GXB_SET_BLOOM, GXB_SET_FPS_COUNTER, GXB_SET_RIGHT_STICK, GXB_SET_POINTER_SPEED, GXB_SET_POINTER_MAGNET, GXB_SET_AUTO_STAR_BITS, GXB_SET_INVERT_X, GXB_SET_INVERT_Y, GXB_SET_RUMBLE, GXB_SET_DEAD_ZONE, GXB_SET_TILT_STRENGTH, GXB_SET_MUSIC, GXB_SET_EFFECTS, GXB_SET_REMOTE_SOUNDS, gxb::kRowDefaults, gxb::kRowQuit};
    CHECK(rows == want);
#endif

    // Down goes through every row and round, up the other way. Each screen is drawn and checked.
    for (int i = 0; i < o.rows(); ++i) {
        CHECK(o.cursor() == i && i >= o.top());
        draw_and_check(o);
        tap(o, GXB_PAD_DOWN);
    }
    CHECK(o.cursor() == 0 && o.top() == 0);
    tap(o, GXB_PAD_UP);
    CHECK(o.cursor() == o.rows() - 1);
    for (int i = 0; i < o.rows(); ++i) draw_and_check(o), tap(o, GXB_PAD_UP);

    // Every value of every row, with left and right, which stop at the ends, and with A, which goes round.
    for (int i = 0; i < o.rows(); ++i) {
        const int row = o.row(i);
        if (row >= GXB_SETTINGS) continue;
        const auto& s = gxb::setting_info(row);
        go_to(o, row);
        for (int n = 0; n < 200; ++n) tap(o, GXB_PAD_LEFT);
        CHECK(gxb_setting(row) == s.min && tap(o, GXB_PAD_LEFT) == OptionsEvent::kNone);
        std::set<int> seen = {s.min};
        while (tap(o, GXB_PAD_RIGHT) == OptionsEvent::kChanged) {
            seen.insert(gxb_setting(row));
            draw_and_check(o);
        }
        CHECK(gxb_setting(row) == s.max && static_cast<int>(seen.size()) == (s.max - s.min + s.step - 1) / s.step + 1);
        CHECK(tap(o, GXB_PAD_A) == OptionsEvent::kChanged && gxb_setting(row) == s.min);
        for (int n = 1; gxb_setting(row) != s.max; ++n) CHECK(tap(o, GXB_PAD_A) == OptionsEvent::kChanged && n < 100);
        gxb_setting_set(row, s.min + 1);  // typed by hand, between two steps
        if (s.max > s.min + 1) {
            for (int n = 0; n < 100 && gxb_setting(row) != s.max; ++n) tap(o, GXB_PAD_A);
            CHECK(gxb_setting(row) == s.max);
        }
    }

    // Actions: left and right do nothing, two of them ask again, moving takes the question back.
    for (const int row : {static_cast<int>(gxb::kRowDefaults), static_cast<int>(gxb::kRowQuit)}) {
        go_to(o, row);
        CHECK(tap(o, GXB_PAD_RIGHT) == OptionsEvent::kNone && !o.asking());
        CHECK(tap(o, GXB_PAD_A) == OptionsEvent::kNone && o.asking());
        draw_and_check(o);
        tap(o, GXB_PAD_UP);
        CHECK(!o.asking());
        go_to(o, row);
        CHECK(tap(o, GXB_PAD_A) == OptionsEvent::kNone && o.asking());
        gxb_setting_set(GXB_SET_RUMBLE, 40);
        const OptionsEvent event = tap(o, GXB_PAD_A);
        CHECK(row == gxb::kRowQuit ? event == OptionsEvent::kQuit : event == OptionsEvent::kChanged && gxb_setting(GXB_SET_RUMBLE) == 100);
    }
    if (can_check) {
        go_to(o, gxb::kRowCheckFiles);
        CHECK(!o.check_asked() && tap(o, GXB_PAD_A) == OptionsEvent::kCheckFiles && o.check_asked());
        draw_and_check(o);
    }

    for (const unsigned button : {GXB_PAD_B, GXB_PAD_BACK, GXB_PAD_START}) CHECK(frame(o, button) == OptionsEvent::kClose && frame(o, 0) == OptionsEvent::kNone);
    CHECK(frame(o, GXB_PAD_L | GXB_PAD_R | GXB_PAD_BLACK | GXB_PAD_BACK) == OptionsEvent::kNone);
    frame(o, 0);
}

// R goes to the first row of the next page, L to that of the page before, and round. Together they are on the way out of the game.
static void pages() {
    Options o;
    o.open(true, 0);
    frame(o, 0);
    std::vector<int> firsts;
    for (int i = 0; i < o.rows(); ++i) {
        if (!i || gxb::options_page(o.row(i)) != gxb::options_page(o.row(i - 1))) firsts.push_back(i);
    }
    CHECK(firsts.size() == 4);
    const int pages = static_cast<int>(firsts.size());
    for (int page = 0; page < pages; ++page) {
        for (int at = firsts[page]; at < (page + 1 < pages ? firsts[page + 1] : o.rows()); ++at) {
            for (const auto& [button, by] : {std::pair{GXB_PAD_R, 1}, std::pair{GXB_PAD_L, pages - 1}}) {
                go_to(o, o.row(at));
                CHECK(tap(o, button) == OptionsEvent::kNone && o.cursor() == firsts[(page + by) % pages] && o.cursor() >= o.top());
                draw_and_check(o);
            }
        }
    }
    const int before = o.cursor();
    frame(o, GXB_PAD_BACK | GXB_PAD_L | GXB_PAD_R);
    frame(o, 0);
    frame(o, GXB_PAD_L | GXB_PAD_BLACK);
    frame(o, 0);
    CHECK(o.cursor() == before);
}

// Mario was running when Back was pressed: the stick, or the d-pad, moves nothing until it was at rest.
static void held_at_the_start() {
    for (const bool dpad : {false, true}) {
        Options o;
        o.open(false, dpad ? GXB_PAD_DOWN : 0);
        const auto push = [&](float y) { return dpad ? frame(o, y ? GXB_PAD_DOWN : 0) : frame(o, 0, 0, y); };
        for (int i = 0; i < 60; ++i) CHECK(push(-1) == OptionsEvent::kNone && o.cursor() == 0);
        if (!dpad) {
            for (int i = 0; i < 20; ++i) push(i & 1 ? -0.45f : -0.55f);  // still held, only less
            CHECK(o.cursor() == 0);
        }
        CHECK(tap(o, GXB_PAD_R) == OptionsEvent::kNone && o.cursor() != 0);  // buttons do count
        tap(o, GXB_PAD_L);
        push(0);
        push(-1);
        CHECK(o.cursor() == 1);
    }
}

static void repeats_and_stick() {
    gxb_settings_defaults();
    Options o;
    o.open(false, GXB_PAD_DOWN | GXB_PAD_A | GXB_PAD_B);  // held at the start: nothing
    CHECK(frame(o, GXB_PAD_A | GXB_PAD_B) == OptionsEvent::kNone && o.cursor() == 0);
    frame(o, 0);
    int moves = 0;
    const uint32_t from = now_ms;
    std::vector<uint32_t> at;
    while (now_ms - from < 1000) {
        const int before = o.cursor();
        frame(o, GXB_PAD_DOWN);
        if (o.cursor() != before) ++moves, at.push_back(now_ms - from);
    }
    CHECK(moves >= 6 && moves <= 8 && at[1] - at[0] >= 350 && at[1] - at[0] < 420 && at[3] - at[2] >= 100 && at[3] - at[2] < 140);
    frame(o, 0);
    go_to(o, o.row(0));
    frame(o, 0, 0.0f, -0.3f);
    CHECK(o.cursor() == 0);  // not far enough
    frame(o, 0, 0.3f, -0.9f);
    CHECK(o.cursor() == 1);
    frame(o, 0);
    frame(o, 0, 0.0f, 0.9f);
    CHECK(o.cursor() == 0);
    frame(o, 0);
    go_to(o, GXB_SET_RUMBLE);
    frame(o, 0, -0.9f, 0.2f);
    CHECK(gxb_setting(GXB_SET_RUMBLE) == 90);
}

// --- the loop ------------------------------------------------------------------------------------------------------------

#ifndef GXB_OPTIONS_ALL_ROWS  // the loop counts rows: today's
struct Script {
    std::vector<unsigned> held;  // one a poll; then nothing
    unsigned polls, draws, waits, stops, saves, checks, quits;
} script;

static const GxbOptionsHost kHost = {
    [](OptionsInput* in) {
        CHECK(script.polls < 1000);  // the screen never closed
        *in = {script.polls < script.held.size() ? script.held[script.polls] : 0u, 0, 0};
        ++script.polls;
    },
    [](const Options* o) { ++script.draws, draw_and_check(*o); },
    [] { ++script.waits, now_ms += 33; },
    [] { return now_ms; },
    [] { ++script.stops; },
    [] { ++script.saves; CHECK(gxb_settings_save()); },
    [] { ++script.checks; },
    [] { ++script.quits; },
};

static void run(std::vector<unsigned> held) {
    script = {std::move(held), 0, 0, 0, 0, 0, 0, 0};
    gxb_options_hold(&kHost);
    CHECK(script.stops == 1 && script.draws >= 1 && script.polls >= script.held.size());  // waited for every button to be let go
}

// Down to a row, then these.
static void run_at(int row, std::vector<unsigned> rest) {
    std::vector<unsigned> held = {0};
    for (int i = 0; i < GXB_SETTINGS && i != row; ++i) {
        if (gxb::setting_info(i).ready) held.push_back(GXB_PAD_DOWN), held.push_back(0);
    }
    held.insert(held.end(), rest.begin(), rest.end());
    run(std::move(held));
}

static void loop() {
    gxb_settings_load();
    run({0, GXB_PAD_B, GXB_PAD_B, GXB_PAD_B, 0});
    CHECK(!script.saves && !script.quits && script.draws == 1);  // nothing changed: nothing written, drawn once

    // One step right is the simple one, and at the end it stays off.
    run_at(GXB_SET_BLOOM, {GXB_PAD_RIGHT, 0, GXB_PAD_B, 0});
    CHECK(gxb_setting(GXB_SET_BLOOM) == 1 && gxb_bloom == 1 && script.saves == 1);
    gxb_setting_set(GXB_SET_BLOOM, 2), gxb_settings_apply();
    CHECK(gxb_bloom == 2);
    gxb_setting_set(GXB_SET_BLOOM, 0), gxb_settings_apply();
    CHECK(gxb_bloom == 0 && gxb_settings_save());

    // Rumble, one step left, close: applied at once, saved once.
    const int writes = gxb::settings_io::writes;
    run_at(GXB_SET_RUMBLE, {GXB_PAD_LEFT, 0, GXB_PAD_BACK, GXB_PAD_BACK, 0});
    CHECK(gxb_setting(GXB_SET_RUMBLE) == 90 && rumble_set == 90 && script.saves == 1 && gxb::settings_io::writes > writes);
    gxb_settings_load();
    CHECK(gxb_setting(GXB_SET_RUMBLE) == 90);

    run_at(GXB_SET_POINTER_SPEED, {GXB_PAD_LEFT, 0, GXB_PAD_B, 0});
    CHECK(gxb_setting(GXB_SET_POINTER_SPEED) == 90 && gxb::pointer_feel.cross_seconds > 0.88f && gxb::pointer_feel.cross_seconds < 0.9f);
    gxb_settings_apply();
    CHECK(gxb::pointer_feel.cross_seconds > 0.88f && gxb::pointer_feel.cross_seconds < 0.9f && dead_set == 24);
    CHECK(gxb::pointer_feel.magnet == 1);
    run_at(GXB_SET_POINTER_MAGNET, {GXB_PAD_LEFT, 0, GXB_PAD_B, 0});
    CHECK(gxb_setting(GXB_SET_POINTER_MAGNET) == 0 && gxb::pointer_feel.magnet == 0 && script.saves == 1);

    // The right stick, each of the three rows its own.
    const auto camera = [](int on, int x, int y) { return gxb::camera_feel.on == on && gxb::camera_feel.invert_x == x && gxb::camera_feel.invert_y == y; };
    CHECK(camera(0, 0, 0) && gxb::camera_feel.grab_bits);
    run_at(GXB_SET_RIGHT_STICK, {GXB_PAD_RIGHT, 0, GXB_PAD_B, 0});
    CHECK(camera(1, 0, 0) && gxb::camera_feel.grab_bits && script.saves == 1);
    run_at(GXB_SET_AUTO_STAR_BITS, {GXB_PAD_LEFT, 0, GXB_PAD_B, 0});
    CHECK(camera(1, 0, 0) && !gxb::camera_feel.grab_bits);
    run_at(GXB_SET_INVERT_X, {GXB_PAD_RIGHT, 0, GXB_PAD_B, 0});
    CHECK(camera(1, 1, 0));
    run_at(GXB_SET_INVERT_Y, {GXB_PAD_RIGHT, 0, GXB_PAD_B, 0});
    CHECK(camera(1, 1, 1));
    gxb_settings_load(), gxb_settings_apply();
    CHECK(camera(1, 1, 1) && !gxb::camera_feel.grab_bits);

    // Music and effects: applied while the screen is open, and only their own.
    CHECK(music_set == 100 && effects_set == 100);
    run_at(GXB_SET_MUSIC, {GXB_PAD_LEFT, 0, GXB_PAD_LEFT, 0, GXB_PAD_B, 0});
    CHECK(gxb_setting(GXB_SET_MUSIC) == 80 && music_set == 80 && effects_set == 100);
    run_at(GXB_SET_EFFECTS, {GXB_PAD_LEFT, 0, GXB_PAD_B, 0});
    CHECK(gxb_setting(GXB_SET_EFFECTS) == 90 && music_set == 80 && effects_set == 90 && remote_set == 100);
    run_at(GXB_SET_REMOTE_SOUNDS, {GXB_PAD_LEFT, 0, GXB_PAD_B, 0});
    CHECK(gxb_setting(GXB_SET_REMOTE_SOUNDS) == 90 && effects_set == 90 && remote_set == 90);

    // Where the picture goes: at once, and auto is a zero for whoever asks.
    CHECK(adjusted[0] == 0 && adjusted[1] == 0 && adjusted[2] == 0 && adjusted[3] == 0);
    run_at(GXB_SET_PICTURE_WIDTH, {GXB_PAD_LEFT, 0, GXB_PAD_LEFT, 0, GXB_PAD_B, 0});
    CHECK(gxb_setting(GXB_SET_PICTURE_WIDTH) == 99 && adjusted[0] == 99 && adjusted[1] == 0);
    run_at(GXB_SET_PICTURE_ACROSS, {GXB_PAD_LEFT, 0, GXB_PAD_B, 0});
    CHECK(gxb_setting(GXB_SET_PICTURE_ACROSS) == -2 && adjusted[2] == -2);
    gxb_settings_defaults(), gxb_settings_apply();
    CHECK(gxb_settings_save() && adjusted[0] == 0 && adjusted[2] == 0);

    // Check files, then quit: up twice from the top is the check.
    run({0, GXB_PAD_UP, 0, GXB_PAD_UP, 0, GXB_PAD_UP, 0, GXB_PAD_A, 0, GXB_PAD_DOWN, 0, GXB_PAD_DOWN, 0, GXB_PAD_A, 0, GXB_PAD_A, 0});
    CHECK(script.checks == 1 && script.quits == 1);
}

#endif

static void opening() {
    auto opens = [](std::vector<unsigned> held) {
        for (const unsigned h : held) gxb_options_watch(h);
        return gxb_options_wanted() != 0;
    };
    CHECK(opens({GXB_PAD_BACK, GXB_PAD_BACK, 0}) && !gxb_options_wanted());
    CHECK(!opens({GXB_PAD_BACK}));  // only when let go
    CHECK(opens({0}));
    CHECK(!opens({GXB_PAD_A, 0}));
    for (const unsigned with : {GXB_PAD_L, GXB_PAD_R, GXB_PAD_BLACK, GXB_PAD_WHITE}) {
        CHECK(!opens({GXB_PAD_BACK, GXB_PAD_BACK | with, GXB_PAD_BACK, 0}));
        CHECK(!opens({with | GXB_PAD_BACK, 0}));
    }
    CHECK(opens({GXB_PAD_BACK, 0}));
    pads[2].held = GXB_PAD_A, pads[2].lx = 0.9f, pads[0].ly = 0.2f;
    OptionsInput in = {};
    gxb_options_read_pads(&in);
    CHECK(in.held == GXB_PAD_A && in.x == 0.9f && in.y == 0.0f);
    pads[2] = GxbPad(), pads[0] = GxbPad();
}

int main(int argc, char** argv) {
    gxb_settings_load();
    if (argc > 1) {  // a picture to look at
        ppm = argv[1];
        Options o;
        o.open(true, 0);
        frame(o, 0);
        tap(o, GXB_PAD_DOWN);
        draw_and_check(o);
    }
    rows_and_values(false);
    rows_and_values(true);
    pages();
    held_at_the_start();
    repeats_and_stick();
#ifndef GXB_OPTIONS_ALL_ROWS
    loop();
#endif
    opening();
    std::printf("menu: every row and value, repeats, the stick, asking again, opening and closing, %ld screens inside the safe borders: fine\n",
                drawn);
}

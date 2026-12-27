// SPDX-License-Identifier: GPL-3.0-only
//
// The list of stages (src/port/stage_list.h, developer builds): its buttons, what it looks like, and the way of a visit from the list to
// the list, with a made-up game behind it. tests/console/run.py has the real one.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "gxb/frame.h"
#include "gxb/mem.h"
#include "port/stage_list.h"

#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            std::exit(1); \
        } \
    } while (0)

namespace {

std::vector<std::string> said;
unsigned long long now_ns = 1000000000;
unsigned held;                        // of the pad
int debug = 0;                        // the setting
int player = -1;                      // as the last stage was started: 0 Mario, 1 Luigi
std::vector<unsigned> presses;        // while the list is open: each is held for some pictures, then let go
int polls, title_asked, saves_off, opened;
bool can_leave = true;
std::string started;
int last_steps = 2;

bool was_said(const char* words) {
    for (const std::string& line : said) {
        if (line.find(words) != std::string::npos) return true;
    }
    return false;
}

const gxb::StageRow kRows[] = {{"FirstGalaxy", 3}, {"SecondGalaxy", 1}, {"ThirdGalaxy", 6}, {"A4", 1}, {"A5", 1}, {"A6", 1}, {"A7", 1}, {"A8", 1},
                               {"A9", 1}, {"A10", 1}, {"A11", 1}, {"A12", 1}, {"A13", 2}, {"AGalaxyWithTheLongestNameOfAll", 2}};
constexpr int kCount = sizeof kRows / sizeof kRows[0];

const GxbOptionsHost kHost = {
    [](gxb::OptionsInput* input) {
        // Three polls down, three up
        const unsigned at = static_cast<unsigned>(polls++) / 3;
        held = at % 2 && at / 2 < presses.size() ? presses[at / 2] : 0;
        CHECK(at / 2 <= presses.size());  // else it waits for ever
        *input = {held, 0, 0};
    },
    nullptr, [] { now_ns += 16000000; }, [] { return static_cast<uint32_t>(now_ns / 1000000); }, [] {}, nullptr, nullptr, nullptr};

void picture(unsigned ms = 33) {
    now_ns += ms * 1000000ull;
    gxb_stage_list_between(&kHost);
}
void open_with(std::vector<unsigned> buttons) { presses = std::move(buttons), polls = 0; }

}  // namespace

// In C++'s way in gxb/options.h
void gxb_options_read_pads(gxb::OptionsInput* input) { *input = {held, 0, 0}; }
int gxb_options_wanted(void) { return 0; }

extern "C" {
void gxb_log(const char* format, ...) {
    char line[400];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    CHECK(strlen(line) < 240);  // a line of the log holds 256 bytes with the time
    said.push_back(line);
}
unsigned long long gxb_time_ns(void) { return now_ns; }
int gxb_frame_last_steps(void) { return last_steps; }
int gxb_mem_heap_at(int index, const char** id, uint32_t* size, uint32_t* used, uint32_t* peak) {
    static const char* const ids[] = {"system.game_heap", "audio.heap", "stationed.napa", "stationed.gddr", "scene.files", "scene.napa", "scene.gddr"};
    if (index >= 7) return 0;
    *id = ids[index], *size = 14680064, *used = 10000000, *peak = 12000000;
    return 1;
}
void gxb_mem_peaks_by_scene(void) {}
int gxb_autopad_on(void) { return 0; }
}
int gxb_setting(int id) {
    CHECK(id == GXB_SET_DEBUG_MODE);
    return debug;
}
extern "C" {
void gxb_save_off(void) { ++saves_off; }
void gxb_autopad_again(const char* name) { opened += !strcmp(name, "list"); }
int gxb_stage_list_rows(gxb::StageRow* rows, int most) {
    CHECK(most >= kCount);
    for (int i = 0; i < kCount; ++i) rows[i] = kRows[i];
    return kCount;
}
void gxb_stage_list_names(const char* stage, int, char* galaxy, char* name, unsigned size) {
    snprintf(galaxy, size, "%s", stage);
    name[0] = 0;
}
int gxb_stage_list_can_leave(void) { return can_leave; }
int gxb_stage_list_start(const char* stage, int scenario) {
    CHECK(saves_off);
    CHECK(!gxb_stage_list_move(1, stage, scenario));  // the game's change of scene comes through the same door
    started = stage + (":" + std::to_string(scenario));
    return 1;
}
void gxb_stage_list_player(int luigi) { player = luigi; }
void gxb_stage_list_title(void) {
    CHECK(!gxb_stage_list_move(7, nullptr, 1));
    ++title_asked;
}
}

namespace {

enum { kMoving, kSync, kSelect, kDome, kClear, kMiss, kLoaded, kTitle };

void buttons() {
    gxb::StageList list;
    uint32_t ms = 0;
    const auto press = [&](unsigned bits, int times = 1) {
        gxb::StageListEvent last = gxb::StageListEvent::kNone;
        for (int i = 0; i < times; ++i) {
            last = list.update({bits, 0, 0}, ms += 16);
            CHECK(list.update({0, 0, 0}, ms += 16) == gxb::StageListEvent::kNone);
            CHECK(list.cursor() >= list.top() && list.cursor() < list.top() + gxb::kStageLines);
        }
        return last;
    };
    list.open(kCount, kRows, GXB_PAD_A);
    CHECK(list.update({GXB_PAD_A, 0, 0}, ms) == gxb::StageListEvent::kNone);  // still down from before
    press(0);
    press(GXB_PAD_LEFT);
    CHECK(list.scenario() == 1);
    press(GXB_PAD_RIGHT, 5);
    CHECK(list.scenario() == 3);
    press(GXB_PAD_Y);
    CHECK(list.luigi() && list.changed() && list.scenario() == 3);
    press(GXB_PAD_Y);
    CHECK(!list.luigi());
    press(GXB_PAD_DOWN);
    CHECK(list.cursor() == 1 && list.scenario() == 1);
    press(GXB_PAD_UP, 2);
    CHECK(list.cursor() == kCount - 1);  // round
    press(GXB_PAD_DOWN);
    CHECK(list.cursor() == 0 && list.top() == 0);
    press(GXB_PAD_R, 3);
    CHECK(list.cursor() == kCount - 1);  // not round
    press(GXB_PAD_L);
    CHECK(list.cursor() == kCount - 11);
    for (int i = 0; i < 200; ++i) list.update({0, 0, -1}, ms += 16);  // held: repeats, and stops at the end
    CHECK(list.cursor() == kCount - 1);
    press(GXB_PAD_RIGHT);
    list.open(kCount, kRows, 0);
    CHECK(list.cursor() == kCount - 1 && list.scenario() == 2);  // stays between two visits
    CHECK(press(GXB_PAD_A) == gxb::StageListEvent::kStart && press(GXB_PAD_B) == gxb::StageListEvent::kClose);
    list.open(0, kRows, 0);
    CHECK(press(GXB_PAD_A) == gxb::StageListEvent::kNone && press(GXB_PAD_DOWN) == gxb::StageListEvent::kNone);
}

void inside(const std::vector<uint32_t>& pixels, bool all) {
    int lit = 0;
    for (int y = 0; y < 480; ++y) {
        for (int x = 0; x < 660; ++x) {
            const uint32_t p = pixels[static_cast<size_t>(y * 660 + x)];
            if (x >= 640) CHECK(p == 0x123456);
            else if (x < 48 || x >= 588 || y < 39 || y >= 441) CHECK(p == (all ? 0 : 0x123456));  // the borders that a TV hides
            else lit += p != 0 && p != 0x123456;
        }
    }
    CHECK(lit > 100);
}

void looks() {
    gxb::StageList list;
    list.open(kCount, kRows, 0);
    uint32_t ms = 0;
    for (int i = 0; i < kCount; ++i) {
        std::vector<uint32_t> pixels(660 * 480, 0x123456);
        list.update({i % 3 ? 0u : GXB_PAD_Y, 0, 0}, ms += 16);
        gxb::StageListWords words = {"The Longest Name Of All Galaxies!", "A star with quite a long name, to", 9999, true, i % 2 != 0};
        gxb::stage_list_draw(pixels.data(), 660 * 4, list, words);
        inside(pixels, true);
        list.update({GXB_PAD_DOWN, 0, 0}, ms += 16);
        list.update({0, 0, 0}, ms += 16);
    }
    for (int i = 0; i < 4; ++i) {
        std::vector<uint32_t> pixels(660 * 480, 0x123456);
        gxb::stage_list_hint(pixels.data(), 660 * 4, i & 1, i & 2);
        inside(pixels, false);
    }
}

void visits() {
    // Not at the title, or without both buttons: nothing
    held = GXB_PAD_X | GXB_PAD_Y;
    gxb_stage_list_step(0);
    picture();
    gxb_stage_list_step(2);
    picture();
    gxb_stage_list_step(1);
    held = GXB_PAD_X;
    picture();
    CHECK(!opened);
    CHECK(!gxb_stage_list_move(kMiss, "SomeGalaxy", 1) && !gxb_stage_list_move(kTitle, nullptr, 1));  // the game is the player's

    // Without debug mode nobody finds it
    held = GXB_PAD_X | GXB_PAD_Y;
    picture();
    CHECK(!opened);
    debug = 1;

    // Opened and closed: as if nothing had been
    can_leave = false;
    picture();
    CHECK(!opened);
    can_leave = true;
    open_with({GXB_PAD_DOWN, GXB_PAD_B});
    picture();
    CHECK(opened == 1 && !saves_off && !title_asked && !held);
    CHECK(!gxb_stage_list_move(kMiss, "SomeGalaxy", 1));

    // A stage
    held = GXB_PAD_X | GXB_PAD_Y;
    open_with({GXB_PAD_DOWN, GXB_PAD_RIGHT, GXB_PAD_A});
    picture();
    CHECK(opened == 2 && saves_off == 1 && started == "ThirdGalaxy:2" && player == 0);
    CHECK(gxb_stage_list_move(kTitle, nullptr, 1) == 1);  // what the old scene still asks for
    gxb_stage_list_step(0);
    picture(5000);
    CHECK(opened == 2);
    gxb_stage_list_scene("ThirdGalaxy", 2);
    CHECK(was_said("[stages] 1 ThirdGalaxy:2 plays after 5.0 s") && was_said("scene.gddr=4680064"));
    said.clear();
    held = GXB_PAD_X | GXB_PAD_Y;  // means nothing in a stage
    picture();
    for (int i = 0; i < 9; ++i) picture(30);
    last_steps = 3;
    picture(60);
    last_steps = 2;
    gxb_stage_list_held();  // the options were open for a minute
    picture(60000);
    CHECK(!gxb_stage_list_move(kMoving, "OtherGalaxy", 1));  // from one stage into another
    picture(7000);
    gxb_stage_list_scene("OtherGalaxy", 1);
    picture();
    picture(30);
    CHECK(gxb_stage_list_move(kMiss, "OtherGalaxy", 1) == 1 && gxb_stage_list_move(kMiss, "OtherGalaxy", 1) == 1);
    CHECK(was_said("ThirdGalaxy:2 over: miss, ") && was_said(" 11 pictures, average 32.7 ms, worst 60.0 ms, 1 late"));
    CHECK(was_said("scene.files=12000000/14680064"));

    // The list again, by itself, as soon as nothing is being saved
    can_leave = false;
    open_with({GXB_PAD_A});
    picture();
    CHECK(opened == 2);
    can_leave = true;
    picture();
    CHECK(opened == 3 && started == "ThirdGalaxy:2" && saves_off == 1);
    gxb_stage_list_scene("ThirdGalaxy", 2);

    // Every other way out of a stage, and B, which goes to the title
    for (const unsigned way : {kDome, kClear, kTitle}) {
        CHECK(gxb_stage_list_move(way, nullptr, 1) == 1);
        open_with({GXB_PAD_A});
        picture();
        gxb_stage_list_scene("ThirdGalaxy", 2);
    }
    CHECK(gxb_stage_list_move(kDome, nullptr, 1) == 1);
    open_with({GXB_PAD_B});
    picture();
    CHECK(title_asked == 1 && opened == 7);
    CHECK(!gxb_stage_list_move(kTitle, nullptr, 1));
    gxb_stage_list_step(1);

    // A reset in a stage: the title comes without being asked for
    held = GXB_PAD_X | GXB_PAD_Y;
    open_with({GXB_PAD_A});
    picture();
    gxb_stage_list_step(0);
    gxb_stage_list_scene("ThirdGalaxy", 2);
    gxb_stage_list_step(1);
    CHECK(was_said("over: reset") && !gxb_stage_list_move(kTitle, nullptr, 1) && opened == 8 && saves_off == 1);
}

}  // namespace

int main() {
    buttons();
    looks();
    visits();
    std::printf("stages: buttons, looks, and every way from the list to the list: fine\n");
}

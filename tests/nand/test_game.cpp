// SPDX-License-Identifier: GPL-3.0-only
//
// The game's own save classes, S04's threads and src/sdk/nand/, on the made-up drive.
#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <revolution/os/OSThread.h>

#include "fatx.h"
#include "game_parts.h"
#include "sdk/nand/save.h"
#include "sdk/nand/store.h"
#include "sdk/os/interrupt.h"

using namespace gxb::save;

extern "C" {
bool gxb_save_busy(void);
void gxb_save_off(void);
}

namespace {

bool loud;
long checks;
const char* where = "";
u8 language = 1;

std::string text(int which) {
    std::string out;
    for (const wchar_t* at = game_window_text(which); at && *at; ++at) out += *at == '\n' ? ' ' : *at < 128 ? static_cast<char>(*at) : '?';
    return out;
}

#define CHECK(what)                                                                                                       \
    do {                                                                                                                  \
        ++checks;                                                                                                         \
        if (!(what)) {                                                                                                    \
            printf("%s:%d: %s\n  %s, window %s: %s\n", __FILE__, __LINE__, #what, where, game_window_name(), text(0).c_str()); \
            fflush(stdout);                                                                                               \
            _Exit(1);                                                                                                     \
        }                                                                                                                 \
    } while (0)

using Clock = std::chrono::steady_clock;
double ms(Clock::duration time) { return std::chrono::duration<double, std::milli>(time).count(); }

double longest_frame;

void frame() {
    const Clock::time_point start = Clock::now();
    game_frame();
    longest_frame = std::max(longest_frame, ms(Clock::now() - start));
    game_rest();
}

// Until the game has nothing to do (0) or waits for the player in this window.
void until(const char* window) {
    // Frames pass much faster here than the drive's copies do under the thread sanitizer, so it gives up by the clock.
    const Clock::time_point start = Clock::now();
    for (int i = 0; i < 20000 || Clock::now() - start < std::chrono::minutes(3); ++i) {
        frame();
        if (!game_active() || game_window() == 1 || game_window() == 3) break;
    }
    if (!window) CHECK(!game_active() && !game_window());
    else CHECK(!strcmp(game_window_name(), window));
}

// Our window with these first words, and the answer to it.
void answer(const char* words, int yes) {
    CHECK(game_window());
    CHECK(text(0).rfind(words, 0) == 0);
    CHECK(game_window() == 1 || (!text(1).empty() && !text(2).empty()));
    CHECK(game_can_quit());  // the way out is open in every one of them
    game_press(yes);
}

std::unique_ptr<Drive> disk;

void new_drive(const char* name) {
    where = name;
    disk = std::make_unique<Drive>(100);
    drive = disk.get();
    game_wants_menu = 0;
}

std::string file(int copy) { return GXB_SAVE_FOLDER "\\" + std::to_string(copy + 1) + "\\GameData.bin"; }
void hurt(int copy) { disk->platter(disk->sectors_of(file(copy))[20])[3] += 1; }

// As at power-on, but on the thread that is there already.
void again() {
    game_new_sequence();
    game_load();
}

void save(unsigned value) {
    game_set(value);
    game_save(0);
    until(nullptr);
    CHECK(game_result() == 2);
}

unsigned loaded() {
    game_set(0);
    game_take();
    return game_get();
}

void normal() {
    new_drive("a new drive");
    again();
    until(nullptr);
    CHECK(game_result() == 2);
    CHECK(disk->free_clusters() == 100 - 1 - 2 - 24);  // the files are there before the first save
    disk->fill_up(0);
    for (const unsigned value : {7u, 8u, 9u, 10u, 11u}) save(value);
    again();
    until(nullptr);
    CHECK(loaded() == 11);

    where = "with the question";
    game_set(12);
    game_save(1);
    until("System_Save00");
    CHECK(!game_window_text(0));  // the disc's own
    game_press(1);
    frame();
    frame();
    CHECK(!strcmp(game_window_name(), "System_Save01") && text(0) == "Saving. Don't turn off the Xbox.");
    until("System_Save02");
    game_press(1);
    until(nullptr);
    game_set(13);
    game_save(1);
    until("System_Save00");
    game_press(0);
    until(nullptr);
    CHECK(game_result() == 3);
    again();
    until(nullptr);
    CHECK(loaded() == 12);
}

// The power goes before each of the drive's steps while the game saves, and the way out is asked for in each frame.
void cuts_and_quits() {
    new_drive("a cut while the game saves");
    again();
    until(nullptr);
    save(20);
    long cuts = 0;
    disk->before_step = [&] {
        disk->before_step = nullptr;  // not in the copy
        for (int after = 0; after < kAfters; ++after) {
            Drive copy = *disk;
            copy.lose_power(static_cast<After>(after), static_cast<unsigned>(++cuts));
            drive = &copy;
            Store store;
            CHECK(store.find() == Status::kOk && store.bytes() == 48640);
        }
        drive = disk.get();
        disk->before_step = [] {};
    };
    const std::function<void()> look = disk->before_step;
    disk->before_step = [&, look] {
        const std::function<void()> self = disk->before_step;
        look();
        disk->before_step = self;
    };
    save(21);
    disk->before_step = nullptr;
    CHECK(cuts > 600);

    where = "leaving while the game saves";
    disk->delay_us = 100;
    game_set(22);
    const long before = disk->steps;
    game_save(0);
    int frames = 0;
    do {
        frame();
        CHECK(++frames < 20000);
    } while (!game_can_quit());
    // The game may be left now: nothing is on its way any more.
    const long steps = disk->steps;
    CHECK(steps - before > 95);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(disk->steps == steps);
    disk->lose_power(After::kNothing, 1);
    disk->delay_us = 0;
    until(nullptr);
    again();
    until(nullptr);
    CHECK(loaded() == 22);
}

void speed() {
    new_drive("a slow drive");
    again();
    until(nullptr);
    disk->delay_us = 1000;
    longest_frame = 0;
    game_set(30);
    game_save(0);
    const Clock::time_point start = Clock::now();
    until(nullptr);
    const double all = ms(Clock::now() - start);
    disk->delay_us = 0;
    CHECK(all > 200);
    CHECK(longest_frame < all / 4);
    printf("a save of %.0f ms never held a frame for more than %.1f ms\n", all, longest_frame);
}

void full() {
    new_drive("a full drive");
    disk->fill_up(10);
    again();
    until("NAND_07");
    answer("The Xbox hard drive is full. Saving needs 24 free blocks.", 0);
    until("NAND_07");
    answer("Go on without saving?", 0);
    until("NAND_07");
    answer("The Xbox hard drive is full.", 0);
    until("NAND_07");
    answer("Go on without saving?", 1);
    until(nullptr);
    CHECK(game_result() == 2 && !game_wants_menu);
    save(1);  // silently not
    CHECK(disk->free_clusters() == 10);
    again();
    until("NAND_07");
    answer("The Xbox hard drive is full.", 1);
    until(nullptr);
    CHECK(game_wants_menu == 1);
}

void damaged() {
    new_drive("a damaged save");
    again();
    until(nullptr);
    save(40);
    save(41);
    hurt(1);
    again();
    until("NAND_07");
    answer("Your newest save was damaged.", 1);
    until(nullptr);
    CHECK(game_result() == 2 && loaded() == 40);
    save(42);
    again();
    until(nullptr);  // said once
    CHECK(loaded() == 42);

    for (int copy = 0; copy < 4; ++copy) hurt(copy);
    const Drive hurt_drive = *disk;
    again();
    until("NAND_07");
    answer("The saved game is damaged", 0);
    until("NAND_07");
    answer("Go on without saving?", 1);
    until(nullptr);
    CHECK(game_result() == 2);
    CHECK(disk->steps == hurt_drive.steps);  // nothing was touched
    again();
    until("NAND_07");
    answer("The saved game is damaged", 1);
    until("NAND_07");
    answer("The damaged save was deleted.", 1);
    until(nullptr);
    save(43);
    again();
    until(nullptr);
    CHECK(loaded() == 43);
}

void broken() {
    new_drive("a drive that doesn't answer");
    again();
    until(nullptr);
    save(50);
    again();
    disk->dead = true;
    until("NAND_07");
    answer("The Xbox hard drive can't be used,", 1);
    until("NAND_07");
    answer("The Xbox hard drive can't be used,", 0);
    until("NAND_07");
    answer("Go on without saving?", 0);
    until("NAND_07");
    disk->dead = false;
    answer("The Xbox hard drive can't be used,", 1);
    until(nullptr);
    CHECK(loaded() == 50);

    where = "a save that fails";
    disk->refuse_writes = true;
    game_set(51);
    game_save(0);
    until("NAND_07");
    answer("The game could not be saved. Your last save is still there.", 1);
    until("NAND_07");
    disk->refuse_writes = false;
    answer("The game could not be saved.", 1);
    until(nullptr);
    CHECK(game_result() == 2);
    disk->refuse_writes = true;
    game_set(52);
    game_save(1);
    until("System_Save00");
    game_press(1);
    until("NAND_07");
    answer("The game could not be saved.", 0);
    until("NAND_07");
    answer("Go on without saving?", 1);
    until(nullptr);
    CHECK(game_result() == 2);
    disk->refuse_writes = false;
    again();
    until(nullptr);
    CHECK(loaded() == 51);
    save(53);  // the next one is tried again

    where = "no files can be made";
    new_drive(where);
    disk->refuse_writes = true;
    again();
    until("NAND_07");
    disk->refuse_writes = false;
    answer("The Xbox hard drive can't be used,", 1);
    until(nullptr);
    CHECK(game_result() == 2);
    save(54);
    again();
    until(nullptr);
    CHECK(loaded() == 54);
}

void newer() {
    new_drive("a later version's save");
    again();
    until(nullptr);
    save(60);
    Header header;
    unsigned char* sector = disk->platter(disk->sectors_of(file(0))[0]);
    memcpy(&header, sector, sizeof header);
    header.version = header.needs = 2;
    header.crc = crc32(0, &header, sizeof header - 4);
    memcpy(sector, &header, sizeof header);
    again();
    until("NAND_07");
    answer("The saved game was made by a newer Galaxy-Box.", 0);
    until("NAND_07");
    answer("Go on without saving?", 1);
    until(nullptr);
    save(61);
    CHECK(!memcmp(sector, &header, sizeof header));
}

// The game's window holds four lines of about 40 letters, and a button 20.
void words() {
    where = "words";
    const char* const names[] = {"NAND_02", "NAND_07", "System_Save01", "System_Save04", "System_Save05", "GXB_Save", "GXB_Drive", "GXB_Newer", "GXB_Older"};
    for (language = 0; language < 10; ++language) {
        for (const char* name : names) {
            for (const char* end : {"", "_Yes", "_No"}) {
                const wchar_t* words = gxb_save_text((std::string(name) + end).c_str());
                if (!words && *end && (!strncmp(name, "System_Save01", 13) || !strncmp(name, "System_Save05", 13) || !strcmp(name, "GXB_Older"))) continue;
                CHECK(words);
                unsigned lines = 1, width = 0, widest = 0;
                for (; *words; ++words) {
                    if (*words == '\n') ++lines, width = 0;
                    else widest = std::max(widest, ++width);
                    CHECK(*words < 0x100 && *words != 0xA0);  // the disc's fonts have these, and nobody knows that of a space that doesn't break
                }
                CHECK(lines <= 4 && widest <= (*end ? 20u : 42u));
            }
        }
    }
    CHECK(!gxb_save_text("System_Save00"));
    language = 1;
}

std::string on_the_drive() {
    disk->mark();
    std::string all;
    for (int copy = 0; copy < 4; ++copy) {
        for (const unsigned sector : disk->sectors_of(file(copy))) all.append(reinterpret_cast<const char*>(disk->platter(sector)), 512);
    }
    return all;
}

// A stage came from the list of stages. Last, because there is no way back.
void switched_off() {
    new_drive("saves that are switched off");
    again();
    until(nullptr);
    save(50);
    disk->delay_us = 100;
    game_set(51);
    game_save(0);
    while (!gxb_save_busy()) frame();
    gxb_save_off();  // waits for what is under way
    CHECK(!gxb_save_busy());
    disk->delay_us = 0;
    const std::string before = on_the_drive();
    const long clusters = disk->free_clusters();
    until(nullptr);
    CHECK(game_result() == 2);
    save(52);
    save(53);
    CHECK(on_the_drive() == before && disk->free_clusters() == clusters);
    again();
    until(nullptr);  // whole, and read as always
    const unsigned value = loaded();
    CHECK(value == 50 || value == 51);
}

}  // namespace

extern "C" {

void gxb_os_host_force(int on);

unsigned long long gxb_time_ns(void) { return static_cast<unsigned long long>(Clock::now().time_since_epoch().count()); }
void gxb_mem_note(const char*, const char*, uint32_t) {}
void gxb_crash_guard(void (*fn)(void*), void* arg, const char*) { fn(arg); }
u8 SCGetLanguage(void) { return language; }

void gxb_log(const char* format, ...) {
    if (!loud) return;
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    puts("");
}

void gxb_fatal(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    puts("");
    fflush(stdout);
    _Exit(1);
}

void test_fail(const char* what) { gxb_fatal("%s: %s", where, what); }
void* test_memory(unsigned long bytes) { return calloc(1, bytes); }

}  // extern "C"

int main(int count, char** words_given) {
    gxb_os_host_force(count > 1 ? atoi(words_given[1]) : 0);
    loud = count > 2;
    gxb_os_init();
    disk = std::make_unique<Drive>(100);
    drive = disk.get();
    game_start();
    normal();
    cuts_and_quits();
    speed();
    full();
    damaged();
    broken();
    newer();
    words();
    switched_off();
    printf("game: %ld checks\n", checks);
    fflush(stdout);
    _Exit(0);  // the other threads never end
}

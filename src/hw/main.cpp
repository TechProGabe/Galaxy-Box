// First program (F02): boots, writes boot.log, sets 640x480, shows the U01 loading screen, answers the first pad.
//
// Everything here is a stand-in, kept small on purpose. Each "SEAM" names the card that replaces the block under it.
// The screen itself is src/hw/video.cpp. No heap use of our own and no static array over 1 KB. Runs on the main thread only.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/frame.h"
#include "gxb/game_audio.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/options.h"
#include "gxb/pack.h"
#include "gxb/pad.h"
#include "gxb/settings.h"
#include "gxb/video.h"
#include "gxb/watchdog.h"
#include "gxb_build_id.h"
#include "hw/audio_test.h"
#include "hw/splash.h"
#include "hw/video.h"
#include "nv2a/device.h"
#include "nv2a/gfx_test.h"
#include "port/splash_simple.h"

#ifndef GXB_GFX_TEST
#define GXB_GFX_TEST 0
#endif
#ifndef GXB_SOUND_TEST
#define GXB_SOUND_TEST 0
#endif
constexpr bool kDraws = GXB_GFX_TEST || GXB_START_GAME;  // the GX layer's driver runs, so it gets its buffers

namespace {

uint32_t time_ms() { return static_cast<uint32_t>(gxb_time_ns() / 1000000u); }

}  // namespace

// Every stub in src/sdk/stubs.cpp calls this the first time it runs.
extern "C" void gxb_log_stub(const char* name) { gxb_log("stub: %s", name); }

namespace {

// --- memory --------------------------------------------------------------------------------------
// The kernel's own figures. On a 128 MB console they include what gxb_mem_hold() took; gxb_mem_report() leaves that out.
void log_memory(const char* when) {
    MM_STATISTICS stats = {};
    stats.Length = sizeof stats;
    if (MmQueryStatistics(&stats) < 0) return;
    gxb_log("memory %s: %lu KB total, %lu KB free, image %lu KB, stacks %lu KB, pool %lu KB, cache %lu KB", when,
             stats.TotalPhysicalPages * 4, stats.AvailablePages * 4, stats.ImagePagesCommitted * 4,
             stats.StackPagesCommitted * 4, stats.PoolPagesCommitted * 4, stats.CachePagesCommitted * 4);
}

// --- the loading screen ---------------------------------------------------------------------------
using gxb::video::device;

gxb::SplashState screen = {"", 0, "v" GXB_BUILD_ID, 0, 0, nullptr};

gxb::SplashTarget target(const gxb::video::Picture& picture) { return {picture.pixels, 640, 480, picture.pitch}; }

// Draws the loading screen and waits until it is showing. Returns the CPU time spent drawing, in microseconds.
uint32_t show_screen() {
    const gxb::SplashTarget picture = target(gxb::video::begin());
    uint64_t start = gxb_time_ns();
    gxb::splash_draw(picture, screen);
    uint32_t took = static_cast<uint32_t>((gxb_time_ns() - start) / 1000u);
    gxb::video::show();
    return took;
}

// Memory ran out, maybe in the middle of a Direct3D call: writes the message into both buffers with the CPU, so whichever is
// showing has it, and calls nothing.
void show_error(const char* text) {
    screen.error = text;
    for (const gxb::video::Picture& picture : gxb::video::pictures) {
        if (picture.pixels) gxb::splash_draw(target(picture), screen);
    }
}

// Shows a boot step long enough to read, with the bar moving up to it.
void show_step(const char* text, int32_t progress) {
    int32_t from = screen.progress;
    screen.step = text;
    uint32_t start = time_ms(), passed;
    while ((passed = time_ms() - start) < 800) {
        screen.progress = from + (progress - from) * static_cast<int32_t>(passed < 400 ? passed : 400) / 400;
        show_screen();
    }
    screen.progress = progress;
}

void show_steps(bool logging) {
    char text[64];
    show_step(logging ? "LOG FILE OPEN" : "NO LOG FILE: DISK NOT WRITABLE", 200);
    snprintf(text, sizeof text, "KERNEL %u.%u.%u", XboxKrnlVersion.Major, XboxKrnlVersion.Minor, XboxKrnlVersion.Build);
    show_step(text, 400);
    snprintf(text, sizeof text, "VIDEO %s", gxb::video::text);
    show_step(text, 600);
    gxb_pad_poll();
    show_step(gxb_pad_describe(text, sizeof text) ? "CONTROLLER FOUND" : "NO CONTROLLER YET", 800);
    if (gxb_settings_problems()) show_step("SETTINGS REPAIRED, SEE THE LOG", 900);
    show_step("READY", 1000);
}

// For 10 seconds, or until A. Two lines of 33 characters are all there is room for. A crash can leave the sound chip stuck, and only its power helps.
void show_no_sound() {
    screen.step = gxb_audio_stuck() ? "NO SOUND: THE CHIP DOESN'T ANSWER\nSWITCH THE CONSOLE OFF AND ON."
                                    : "NO SOUND: IT DIDN'T START.\nTHE GAME GOES ON WITHOUT.";
    gxb_watchdog_loading(1);  // it draws without telling the watchdog
    const uint32_t start = time_ms();
    for (uint32_t passed = 0, seen = ~0u; passed < 10000; passed = time_ms() - start) {
        screen.progress = 1000 - static_cast<int32_t>(passed / 10);
        show_screen();
        gxb_pad_poll();
        const uint32_t held = gxb_pad_any();
        if (held & ~seen & GXB_PAD_A) break;
        seen = held;
    }
    gxb_watchdog_loading(0);
}

// --- the pack: the screen and buttons of src/port/boot_check.cpp ---
bool splash;  // the final loading screen is up. It is there to start a game; the tests and the first programs keep the first one

void show_boot(const char* step, int progress, const char* error) {
    if (splash) return gxb::splash::show(step, progress, error);
    screen.step = step;
    screen.progress = progress;
    screen.error = error;
    show_screen();
}

unsigned boot_buttons() {
    gxb_pad_poll();
    const uint32_t held = gxb_pad_any(), check = GXB_PAD_L | GXB_PAD_R | GXB_PAD_Y;
    return (held & GXB_PAD_A ? GXB_BOOT_A : 0) | (held & GXB_PAD_B ? GXB_BOOT_B : 0) |
           ((held & check) == check ? GXB_BOOT_CHECK : 0) | (gxb_pad_quit() ? GXB_BOOT_QUIT : 0);
}

bool any_button() {
    gxb_pad_poll();
    return gxb_pad_any() != 0;
}

}  // namespace

extern "C" [[noreturn]] void gxb_leave_game();  // src/port/wii_stubs/leave_game.cpp

namespace {

[[noreturn]] void quit_to_dashboard(const char* why) {
    gxb_log("quit: %s", why);
    gxb_pad_stop();
    gxb_watchdog_stop();
    gxb_leave_game();
}

// --- the options screen over the loading screen (src/port/options/). The game's own thread doesn't exist yet, so saving
// here is fine ---
void options_poll(gxb::OptionsInput* input) {
    gxb_pad_poll();
    if (gxb_pad_quit()) quit_to_dashboard("L + R + Back + Black");
    gxb_options_read_pads(input);
}

void options_picture(const gxb::Options* options) {
    const gxb::video::Picture picture = gxb::video::begin();
    gxb::options_draw(picture.pixels, 640, 480, picture.pitch, *options);
    gxb::video::show();
}

void options_wait() {
    device->BlockUntilVerticalBlank();
    gxb_watchdog_frame();
}

void options_stop_rumble() {
    for (int i = 0; i < GXB_PADS; ++i) gxb_pad_rumble(i, 0);
}

const GxbOptionsHost kOptions = {options_poll, options_picture, options_wait, time_ms, options_stop_rumble,
                                 [] { gxb_settings_save(); }, nullptr, [] { quit_to_dashboard("the options screen"); }};

// The graphics and sound tests ask once a frame how many pages to move by.
int test_input() {
    static uint32_t seen;
    gxb_pad_poll();
    if (gxb_pad_quit()) quit_to_dashboard("L + R + Back + Black");
    const uint32_t held = gxb_pad_any(), pressed = held & ~seen;
    seen = held;
    return pressed & (GXB_PAD_A | GXB_PAD_RIGHT) ? 1 : pressed & GXB_PAD_LEFT ? -1 : 0;
}

void test_show(const char* text, int progress) {
    screen.step = text;
    screen.progress = progress;
    show_screen();
}

// The screen Gabe looks at. The bar fills once every 10 seconds by our clock, so a wrong clock can be seen with a watch.
[[noreturn]] void live_screen() {
    char text[320];
    uint32_t seen = 0, logged = 0, frames = 0, slowest = 0;
    uint32_t start = time_ms();
    screen.step = text;
    for (;;) {
        gxb_pad_poll();
        const uint32_t held = gxb_pad_any();
        if (gxb_pad_quit()) quit_to_dashboard("L + R + Back + Black");
        gxb_options_watch(held);
        if (gxb_options_wanted()) {
            const uint32_t from = time_ms();
            gxb_options_hold(&kOptions);
            start += time_ms() - from;  // the clock check below doesn't count this
            continue;
        }
#if GXB_CRASH_TEST
        // Hold WHITE and press another button.
        static const uint32_t tests[] = {GXB_PAD_A, GXB_PAD_B, GXB_PAD_X, GXB_PAD_Y, GXB_PAD_BLACK, GXB_PAD_START, GXB_PAD_UP,
                                         GXB_PAD_DOWN, GXB_PAD_LEFT, GXB_PAD_RIGHT, GXB_PAD_BACK, GXB_PAD_L};
        for (int i = 0; i < 12; ++i) {
            if ((held & GXB_PAD_WHITE) && (held & tests[i])) gxb_crash_test(i);
        }
#endif
        const int found = gxb_pad_describe(text, sizeof text);
        bool used = false;
        for (int i = 0; i < GXB_PADS; ++i) {
            const GxbPad* pad = gxb_pad_get(i);
            used = used || pad->held || pad->lx != 0 || pad->ly != 0 || pad->rx != 0 || pad->ry != 0;
            gxb_pad_rumble(i, pad->held & GXB_PAD_X ? 100 : 0);
        }
        const uint32_t pressed = held & ~seen;
        if (pressed && logged < 100) {
            ++logged;
            gxb_log("pad %s", text);
        }
        seen = held;
        if (!found) {
            snprintf(text, sizeof text, "PLUG IN A CONTROLLER");
        } else if (!used) {
            snprintf(text, sizeof text, "PRESS ANY BUTTON. BACK: OPTIONS\nX RUMBLES, L+R+BACK+BLACK QUITS");
        }
#if GXB_PAD_TEST
        // Two lines: what is held, and what became of the last send.
        for (int i = 0; i < GXB_PADS; ++i) {
            if (!gxb_pad_get(i)->connected) continue;
            if (pressed & gxb_pad_get(i)->held & GXB_PAD_Y) gxb_log("pad %d: Y, the other pipe: %s", i + 1, gxb_pad_rumble_other_pipe(i) ? "open" : "no");
            char send[40];
            gxb_pad_rumble_text(i, send, sizeof send);
            snprintf(text, sizeof text, "%s\n%s", held & GXB_PAD_X ? "X HELD. DOES IT RUMBLE?" : "HOLD X: RUMBLE. Y: OTHER PIPE", send);
            break;
        }
#endif
        uint32_t passed = time_ms() - start;
        screen.progress = static_cast<int32_t>(passed % 10000 / 10);
        uint32_t took = show_screen();
        if (took > slowest) slowest = took;
        // The display runs from its own crystal, so frames against our clock says whether the clock is right.
        if (++frames == 600) {
            passed = time_ms() - start;
            gxb_log("clock: 600 frames in %lu ms, slowest draw %lu us", static_cast<ULONG>(passed), static_cast<ULONG>(slowest));
            log_memory("running");
        }
    }
}

}  // namespace

// The game's main(), from Petari, and its constructors, from cmake/ctors.cpp.
void gxbGameMain();
extern "C" void gxb_run_game_ctors();
extern "C" void gxb_options_install_game();  // src/port/options/game.cpp
extern "C" void gxb_string_test();  // src/hw/string_test.cpp
extern "C" void gxb_os_init();  // src/sdk/os/: this becomes the game's main thread

static void run(void*) {
    gxb_float_mode_set();
    const bool logging = gxb_log_open();
    gxb_watchdog_start();
    gxb_watchdog_reset_buttons(gxb_pad_after_crash);
    // Before anything else allocates. The code repair right after borrows 72 KB, which then comes from below 64 MB as well.
    gxb_mem_show(show_error);
    screen.memory_mb = gxb_mem_hold();
    gxb_mem_note("system.stack_watchdog", "watchdog", 16 * 1024);
#if GXB_DEBUG
    const bool clock_test = GetFileAttributesA("D:\\clocktest.txt") != INVALID_FILE_ATTRIBUTES;
    if (clock_test) gxb_code_test_patch(gxb_log);
#endif
    gxb_code_repair(gxb_log);
    GxbSpeed speed;
    gxb_clock_start(gxb_log, &speed);
    screen.cpu_mhz = (speed.cpu_khz + 500) / 1000;
#if GXB_DEBUG
    if (clock_test) {
        gxb_clock_test_skew(120);
        gxb_log("clock: TEST, made to run 20%% fast");
    }
#endif
    gxb_log("kernel %u.%u.%u.%u, hardware flags %08lx, GPU revision %02x", XboxKrnlVersion.Major, XboxKrnlVersion.Minor,
             XboxKrnlVersion.Build, XboxKrnlVersion.Qfe & 0x7FFFu, XboxHardwareInfo.Flags, XboxHardwareInfo.GpuRevision);
    log_memory("at start");

    gxb_pad_start();

    // Before the screen, which two of them choose the mode of. Never stops the boot: what can't be read is the default.
    gxb_settings_load();
    gxb_settings_apply();

    if (!gxb::video::open(kDraws)) {
        Sleep(3000);
        quit_to_dashboard("no video mode");
    }
    log_memory("with video");
    if (!gxb_float_mode_ok()) {
        gxb_log("fpu: Direct3D changed the rounding mode, set back");
        gxb_float_mode_set();
    }

    constexpr bool plays = GXB_START_GAME && !GXB_GFX_TEST && !GXB_SOUND_TEST && !GXB_CACHE_TEST;
    if (plays) {
        // From here on something moves on the screen, and a line that waits for the disk holds it up: 3 ms on some days, 50 ms on others
        gxb_mem_note("system.stack_log", "log writer", 16 * 1024);
        gxb_log_start_writer();
    }
    splash = plays &&
             // What the first screen shows step by step is in the log. On this one is only what the player should know
             gxb::splash::open(gxb_video()->wide, !logging                ? "NO LOG FILE: DISK NOT WRITABLE"
                                                  : gxb_settings_problems() ? "SETTINGS REPAIRED, SEE THE LOG" : nullptr);
    if (!splash) show_steps(logging);
    if (GXB_CACHE_TEST) {
        gxb_watchdog_loading(1);  // it draws without telling the watchdog
        gxb_mem_cache_test(device, gxb_time_ns);
        gxb_string_test();
        gxb_watchdog_loading(0);
    }
    if (GXB_GFX_TEST) {  // after the cache test, which borrows the memory of the vertex ring
        gxb_mem_note("system.stack_log", "log writer", 16 * 1024);
        gxb_log_start_writer();
        gxb::nv2a::test_run(test_input);
        quit_to_dashboard("the graphics test could not start");
    }
    if (GXB_SOUND_TEST) {  // without the log's writer: lines are few here, and the last one before a freeze must be on the disk
        gxb_watchdog_loading(1);  // it draws without telling the watchdog
        gxb::audio::test_run({test_show, test_input});
        quit_to_dashboard("the sound test could not start");
    }
    if (!gxb_mem_arena_open()) gxb_log("the game's memory isn't there: it can't be started");
    const GxbBootScreen boot = {show_boot, boot_buttons, GXB_START_GAME, splash, gxb::splash::damaged};
    if (!gxb_boot_check(&boot)) quit_to_dashboard("the pack can't be used");
    screen.error = nullptr;
    gxb_mem_report();
    gxb_log("boot steps done");
    if (GXB_START_GAME) {
        // Not in normal builds: most of the SDK is still stubs (src/sdk/stubs.cpp). See CMakeLists.txt.
        // 60 seconds after this without a picture the watchdog writes down where every thread is.
        gxb_log("starting the game");
        // Asked here and not when the game's sound begins, because from its first picture on the screen is the game's.
        const bool sound = gxbAudioStart();
        if (splash) gxb::splash::finish(any_button), splash = false;
        if (!sound) show_no_sound();
        gxb::nv2a::device_start(gxb::nv2a::kCopiesMost);
        gxb_os_init();
        gxb::nv2a::device_rest(gxb_frame_rest);
        gxb_frame_start();
        gxb_options_install_game();
        gxb_run_game_ctors();
        gxbGameMain();
        quit_to_dashboard("the game ended");
    }
    gxb_mem_note("system.stack_log", "log writer", 16 * 1024);
    gxb_log_start_writer();
    live_screen();
}

int main() { gxb_crash_guard(run, nullptr, "main"); }

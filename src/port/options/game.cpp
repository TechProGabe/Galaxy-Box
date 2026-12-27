// SPDX-License-Identifier: GPL-3.0-only
//
// The options screen over the running game (gxb/options.h). It holds the game's main thread between two pictures, so no step
// runs. The game draws it (gxb/skin.h), or, if it can't, the CPU does, into both of Direct3D's color buffers. Settings are
// written by a thread of ours (16 KB stack) while the screen is still up: no game step runs, so no save can start meanwhile, and it doesn't open during one.
#ifndef GXB_HOST
#include <xtl.h>

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/frame.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/options.h"
#include "gxb/pack.h"
#include "gxb/shaders.h"
#include "gxb/shot.h"
#include "gxb/skin.h"
#include "gxb/fps.h"
#include "gxb/skip.h"
#include "gxb/video.h"
#include "gxb/watchdog.h"
#include "hw/video.h"
#include "port/stage_list.h"
#include "sdk/wpad/remote.h"

extern "C" {
void VIWaitForRetrace(void);
void GXDrawDone(void);
[[noreturn]] void gxb_leave_game();
bool gxb_save_busy(void);  // src/sdk/nand/nand.cpp
}

namespace {

HANDLE work;
volatile bool save_wanted, check_wanted, busy;

void writer(void*) {
    gxb_float_mode_set();
    for (;;) {
        WaitForSingleObject(work, INFINITE);
        const bool asked = busy;  // else it is only about the list of programs
        if (check_wanted) gxb_pack_mark_checked(0);
        check_wanted = false;
        if (save_wanted) gxb_settings_save();
        save_wanted = false;
        if (asked) busy = false;
        gxb_shaders_work();
    }
}

DWORD WINAPI writer_start(void*) {
    gxb_crash_guard(writer, nullptr, "settings");
    return 0;
}

void wait() {
    VIWaitForRetrace();  // the game's other threads run
    gxb_watchdog_frame();
}

void ask_writer() {
    busy = true;
    SetEvent(work);
    while (busy) wait();
}

void poll(gxb::OptionsInput* input) {
    gxb_pad_poll();
    if (gxb_pad_quit()) gxb_leave_game();
    gxb_options_read_pads(input);
}

void draw(const gxb::Options* options) {
    GXDrawDone();
    for (const gxb::video::Picture& picture : gxb::video::pictures) {
        if (picture.pixels) gxb::options_draw(picture.pixels, 640, 480, picture.pitch, *options);
    }
}

uint32_t time_ms() { return static_cast<uint32_t>(gxb_time_ns() / 1000000u); }

void stop_rumble() {
    for (int i = 0; i < GXB_PADS; ++i) gxb_pad_rumble(i, 0);
}

const GxbOptionsHost kGame = {poll,
                              draw,
                              wait,
                              time_ms,
                              stop_rumble,
                              [] { save_wanted = true, ask_writer(); },
                              [] { check_wanted = true, ask_writer(); },
                              [] { gxb_leave_game(); }};

const GxbOptionsHost kSkin = {[](gxb::OptionsInput* input) {
                                  // Once for each step that would have run, as the game does: a script's clock is the reads of the pad
                                  for (int more = gxb_frame_due_steps(); more > 1; --more) gxb_pad_poll();
                                  poll(input);
                              },
                              gxb_skin_show,
                              gxb_skin_picture,
                              time_ms,
                              stop_rumble,
                              [] { gxb_skin_picture(), save_wanted = true, ask_writer(); },  // "Saving" is seen first
                              [] { check_wanted = true, ask_writer(); },
                              [] { gxb_leave_game(); }};

bool wanted;

void between() {
    gxb_shaders_picture();
#if GXB_DEVELOPER
    gxb_shot_between();  // before anything is drawn over the picture
    gxb_stage_list_between(&kGame);
#endif
    wanted = gxb_options_wanted() || wanted;
    if (!wanted || gxb_save_busy() || gxb_skip_fast()) return;  // during a save, or while a scene is skipped, it opens afterwards
    wanted = false;
    const bool skin = gxb_skin_open();
    gxb_options_hold(skin ? &kSkin : &kGame);
    if (skin) gxb_skin_close();
#if GXB_DEVELOPER
    gxb_stage_list_held();
#endif
    if (!skin) gxb_video_borders();
}

}  // namespace

extern "C" void gxb_options_install_game() {
    gxb_skip_install();
    gxb_fps_install();
    work = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    gxb_mem_note("system.stack_settings", "settings writer", 16 * 1024);
    const HANDLE thread = work ? CreateThread(nullptr, GXB_POOL("system.stack_settings", 16 * 1024), writer_start, nullptr, 0, nullptr) : nullptr;
    if (!thread) return gxb_log("[options] no thread: the screen stays closed in the game");
    CloseHandle(thread);
    gxb_shaders_writer([] { SetEvent(work); });
    gxb::remote_hooks.buttons = gxb_options_watch;
    gxb_frame_between(between);
#if GXB_DEVELOPER
    gxb_stage_list_install();
#endif
}
#endif

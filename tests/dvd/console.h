// SPDX-License-Identifier: GPL-3.0-only
//
// Our program on the made-up console, started the way src/hw/main.cpp does it, but without a screen, pads and a GPU (card S06).
#pragma once

#include "xbox/machine.h"

struct Console : Machine {
    std::string stopped;  // what gxb_fatal said
    u32 retraces = 0;
    u32 vi_queue = 0;
    std::function<u32(Script&)> game;  // null: gxbGameMain
    bool in_game = false;

    explicit Console(const std::string& build) : Machine(build) {
        replace_simple("gxb_log", [this](Thread& t) {
            say(format(arg(t, 0), t.cpu.r[ESP] + 8));
            return 0;
        });
        replace_simple("gxb_fatal", [this](Thread& t) -> u32 {
            stopped = format(arg(t, 0), t.cpu.r[ESP] + 8);
            throw Stopped(stopped + "\n    " + where(t));
        });
        replace("gxb_crash_guard", [this](Script& s) {
            if (!booted_) {
                booted_ = true;
                return boot(s);
            }
            return s.call(s.arg(0), {s.arg(1)});
        });
        // No drive with a disc in it, no partitions.
        replace_simple("XapiVerifyMediaInDrive", [](Thread&) { return 0; });
        replace_simple("XapiValidateDiskPartitionEx", [](Thread&) { return 0; });
        replace_simple("XapiSetupPerTitleDriveLetters", [](Thread&) { return 0; });
        replace_simple("XMountUtilityDrive@4", [](Thread&) { return 1; }, 1);
        replace_simple("gxb::nv2a::device_start(unsigned int)", [](Thread&) { return 1; });  // no GPU: the GX layer counts what it would draw
        // S08's: until then VIWaitForRetrace returns at once, and then no thread below the main one ever runs.
        replace("VIWaitForRetrace", [this](Script& s) {
            const u32 level = s.call("OSDisableInterrupts");
            s.call("OSSleepThread", {vi_queue});
            s.call("OSRestoreInterrupts", {level});
            return 0;
        });
    }

    void power_on() {
        const u32 header = 0x10000;
        u32 entry = load<u32>(header + 0x128) ^ 0xA8FC57AB;  // the two keys that programs are made with
        if (entry - header > load<u32>(header + 0x10C)) entry = load<u32>(header + 0x128) ^ 0x94859D4B;
        start("start", [entry](Script& s) { return s.call(entry); });
    }

  private:
    bool booted_ = false;

    u32 boot(Script& s) {
        s.t.name = "main";
        s.t.cpu.fcw = 0x027F;  // gxb_float_mode_set
        s.call("gxb_mem_hold");
        if (!s.call("gxb_mem_arena_open")) throw Stopped("no memory for the game");
        const u32 screen = s.room(12);
        store<u32>(screen, function([this](Script& t) {
            if (t.arg(2)) throw Stopped("boot: " + string(t.arg(2)));
            return 0;
        }));
        store<u32>(screen + 4, function([](Script&) { return 0; }));
        store<u32>(screen + 8, 1);
        if (!s.call("gxb_boot_check", {screen})) throw Stopped("the pack can't be used");
        say("the pack is open");
        s.call("gxb_watchdog_loading", {1});
        s.call("gxb_os_init");
        vi_queue = take_virtual(64);  // zeros: an empty OSThreadQueue
        const u32 wake = function([this](Script& t) {
            t.call("OSWakeupThread", {vi_queue});
            return 0;
        });
        start("display", [this, wake](Script& t) {
            for (;;) {
                t.sleep_ms(16);
                ++retraces;
                t.call("gxb_os_interrupt", {wake, 0});
            }
            return 0;
        }, 14);
        in_game = true;
        s.call("gxb_run_game_ctors");
        say("constructors done");
        if (game) return game(s);
        return s.call("gxbGameMain()");
    }
};

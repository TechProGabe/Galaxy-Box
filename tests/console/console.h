// SPDX-License-Identifier: GPL-3.0-only
//
// Our program on the made-up console, started the way src/hw/main.cpp does it, but without the loading screen (card S06). With
// `draws` it has a graphics chip (gpu.h), and Direct3D and the driver start as on a real one (card H02).
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "gxb/language.h"
#include "gxb/settings.h"
#include "xbox/gpu.h"
#include "xbox/machine.h"

struct Console : Machine {
    std::string stopped;  // what gxb_fatal said
    u32 blanks = 0, pictures = 0;
    std::function<u32(Script&)> game;  // null: gxbGameMain
    bool in_game = false;
    u32 music_volume = 100;  // of the settings, in percent
    bool counter = false;    // the FPS counter
    bool debug = false;      // the setting "Debug mode"
    int language = 0;        // the row "Language": 1 English, 2 French, 3 Spanish
    std::map<std::string, std::vector<u8>> saves;  // the files on E:

    std::unique_ptr<Gpu> gpu;                      // with `draws`

    // own_saves: src/sdk/nand's functions run as they are. Only for a script that the game plays: then they don't touch the drive
    explicit Console(const std::string& build, bool draws = false, bool own_saves = false) : Machine(build) {
        if (draws) gpu = std::make_unique<Gpu>(*this);
        replace_simple("gxb_log", [this](Thread& t) {
            say(format(arg(t, 0), t.cpu.r[ESP] + 8));
            if (logged) logged(log.back());
            return 0;
        });
        replace_simple("gxb_fatal", [this](Thread& t) -> u32 {
            stopped = format(arg(t, 0), t.cpu.r[ESP] + 8);
            throw Stopped(stopped + "\n    " + where(t, kWhole));
        });
        replace("gxb_crash_guard", [this](Script& s) {
            s.t.name = string(s.arg(2));
            if (ticks) known(s.t, s.arg(2));
            if (!booted_) {
                booted_ = true;
                return boot(s);
            }
            return s.call(s.arg(0), {s.arg(1)});
        });
        // Without the guard its handler still goes on after the game's divisions by 0. What it would write a report about ends the run.
        last_handler = symbol("gxb::hw::(anonymous namespace)::on_exception");
        observe("gxb::hw::(anonymous namespace)::crash()", [this](Thread& t) {
            if (!t.raised.empty()) give_up(t);
        });
        divided = [this](u32 at) {
            if (divided_.insert(at).second) say("[divide] by 0 at " + name_of(at));
        };
        // No drive with a disc in it, no partitions.
        replace_simple("XapiVerifyMediaInDrive", [](Thread&) { return 0; });
        replace_simple("XapiValidateDiskPartitionEx", [](Thread&) { return 0; });
        replace_simple("XapiSetupPerTitleDriveLetters", [](Thread&) { return 0; });
        replace_simple("XMountUtilityDrive@4", [](Thread&) { return 1; }, 1);
        if (!gpu) {
            replace_simple("gxb::nv2a::device_start(unsigned int)", [](Thread&) { return 1; });  // the GX layer counts what it would draw
            // Direct3D's part of src/hw/video.cpp: pictures that nobody sees.
            replace_simple("gxb_video_next", [this](Thread&) { return ++pictures; });
            replace_simple("gxb_video_black", [](Thread&) { return 0; });
        }
        if (gpu) {
            for (const char* name : {"_D3DDevice_IsFencePending@4", "__ZN3D3D11BlockOnTimeEmm@8"}) {
                observe(name, [this](Thread& t) { gpu->asked(arg(t, 0)); });
            }
        }
        if (!own_saves) drive();
    }
    std::function<void(const std::string& line)> logged;  // by the game

    // A controller in port 1 that holds `buttons` (GXB_PAD_ bits, include/gxb/pad.h) and presses `pressure` (A first). Before power_on().
    u32 buttons = 0;
    u8 pressure[8] = {};
    int16_t sticks[4] = {};  // left x y, right x y
    std::function<void()> pad_asked;  // sets them, whenever the game looks
    void plug_in_pad() {
        replace_simple("XGetDevices@4", [](Thread&) { return 1; }, 1);
        replace_simple("XInputOpen@16", [](Thread&) { return 1; }, 4);
        replace_simple("XInputClose@4", [](Thread&) { return 0; }, 1);
        replace_simple("XInputSetState@8", [](Thread&) { return 0; }, 2);
        replace_simple("XInputGetDeviceDescription@8", [this](Thread& t) {
            const u16 about[3] = {0x045E, 0x0202, 0x0100};  // vendor, product, version: Microsoft's first controller
            memcpy(memory + arg(t, 1), about, sizeof about);
            return 0;
        }, 2);
        replace_simple("XInputGetState@8", [this](Thread& t) {
            if (pad_asked) pad_asked();
            const u32 state = arg(t, 1);
            memset(memory + state, 0, 22);
            store<u32>(state, ++pad_reads_);
            store<u16>(state + 4, static_cast<u16>(buttons));
            memcpy(memory + state + 6, pressure, sizeof pressure);
            memcpy(memory + state + 14, sticks, sizeof sticks);
            return 0;
        }, 2);
    }

    void power_on() {
        const u32 header = 0x10000;
        u32 entry = load<u32>(header + 0x128) ^ 0xA8FC57AB;  // the two keys that programs are made with
        if (entry - header > load<u32>(header + 0x10C)) entry = load<u32>(header + 0x128) ^ 0x94859D4B;
        start("start", [entry](Script& s) { return s.call(entry); });
    }

  private:
    // In the table of src/hw/crash.cpp, as the real guard does it
    void known(const Thread& t, u32 name) {
        u32 entry = symbol("gxb::hw::(anonymous namespace)::known");
        while (load<u32>(entry)) entry += 12;
        store<u32>(entry, t.object), store<u32>(entry + 4, name);
    }

    bool booted_ = false;
    u32 pad_reads_ = 0;
    std::set<u32> divided_;
    std::map<u32, std::string> opened_;

    // E: for the saves, in place of src/sdk/nand/disk_xbox.cpp and always in order. tests/nand has the drive that isn't.
    void drive() {
        enum : u32 { kOk, kMissing };
        const auto file = [this](u32 handle) -> std::vector<u8>& {
            const auto found = saves.find(opened_[handle]);
            if (found == saves.end()) throw Fault("a save's file that isn't open");
            return found->second;
        };
        replace_simple("gxb::save::disk_folder(char const*)", [](Thread&) { return kOk; });
        replace_simple("gxb::save::disk_room(unsigned int&)", [this](Thread& t) { return store<u32>(arg(t, 0), 1u << 30), kOk; });
        replace_simple("gxb::save::disk_make(char const*, unsigned int)", [this](Thread& t) { return saves[string(arg(t, 0))].assign(arg(t, 1), 0), kOk; });
        replace_simple("gxb::save::disk_put(char const*, void const*, unsigned int)", [this](Thread& t) {
            const u8* const from = memory + arg(t, 1);
            return saves[string(arg(t, 0))].assign(from, from + arg(t, 2)), kOk;
        });
        replace_simple("gxb::save::disk_remove(char const*)", [this](Thread& t) { return saves.erase(string(arg(t, 0))) ? kOk : kMissing; });
        replace_simple("gxb::save::disk_open(char const*, bool, void*&, unsigned int&)", [this](Thread& t) {
            const auto found = saves.find(string(arg(t, 0)));
            if (found == saves.end()) return kMissing;
            const u32 handle = 0x7000 + static_cast<u32>(opened_.size()) * 4;  // not one of the kernel's, so that closing it does nothing
            opened_[handle] = found->first;
            store<u32>(arg(t, 2), handle);
            store<u32>(arg(t, 3), static_cast<u32>(found->second.size()));
            return kOk;
        });
        replace_simple("gxb::save::disk_read(void*, unsigned int, void*, unsigned int)", [this, file](Thread& t) {
            std::vector<u8>& data = file(arg(t, 0));
            if (arg(t, 1) + arg(t, 3) > data.size()) throw Fault("a save is read past its end");
            return memcpy(memory + arg(t, 2), data.data() + arg(t, 1), arg(t, 3)), kOk;
        });
        replace_simple("gxb::save::disk_write(void*, unsigned int, void const*, unsigned int)", [this, file](Thread& t) {
            std::vector<u8>& data = file(arg(t, 0));
            if (arg(t, 1) + arg(t, 3) > data.size()) throw Fault("a save is written past its end");
            return memcpy(data.data() + arg(t, 1), memory + arg(t, 2), arg(t, 3)), kOk;
        });
    }

    u32 boot(Script& s) {
        s.t.name = "main";
        s.t.cpu.fcw = 0x027F;  // gxb_float_mode_set
        s.call("gxb_mem_hold");
        s.call("gxb_settings_load()");  // gxb_settings_apply() is inlined into main; the defaults are what everybody starts with
        if (counter) s.call("gxb_setting_set(int, int)", {GXB_SET_FPS_COUNTER, 1});
        if (debug) s.call("gxb_setting_set(int, int)", {GXB_SET_DEBUG_MODE, 1});
        if (language) s.call("gxb_setting_set(int, int)", {GXB_SET_LANGUAGE, static_cast<u32>(language)});
        if (music_volume != 100) s.call("gxb_volume_set(int, int, int)", {music_volume, 100, 100});
        if (gpu && !(s.call("gxb::video::open(bool)", {1}) & 0xFF)) throw Stopped("no video mode");
        if (has("gxb_autopad_start")) s.call("gxb_autopad_start");  // from gxb_pad_start(); a developer build
        if (files.count("prof.txt")) s.call("gxb_prof_start");
        if (!s.call("gxb_mem_arena_open")) throw Stopped("no memory for the game");
        const u32 screen = s.room(24);  // a GxbBootScreen
        store<u32>(screen + 20, 0);
        bool splash = false;
        store<u32>(screen, function([this](Script& t) {
            if (t.arg(2)) throw Stopped("boot: " + string(t.arg(2)));
            return 0;
        }));
        store<u32>(screen + 4, function([](Script&) { return 0; }));
        // The real loading screen, in both buffers as on a console: gxb_video_next() cleans above and below the game's pictures only
        // in the buffers that this screen was drawn into.
        if (gpu) {
            const u32 show = symbol("(anonymous namespace)::show_boot(char const*, int, char const*)");
            store<u32>(screen, function([show](Script& t) {
                if (t.arg(2)) throw Stopped("boot: " + t.m.string(t.arg(2)));
                return t.call(show, {t.arg(0), t.arg(1), t.arg(2)});
            }));
            store<u32>(screen + 4, symbol("(anonymous namespace)::boot_buttons()"));
            // The final loading screen (U05), or in an older program the first one, which main shows more than twice before the pack
            splash = has("gxb::splash::open(bool, char const*)") && (s.call("gxb::splash::open(bool, char const*)", {0, 0}) & 0xFF);
            if (splash) {
                store<u8>(symbol("(anonymous namespace)::splash"), 1);
                store<u32>(screen + 16, symbol("gxb::splash::damaged(int)"));
                if (has("(anonymous namespace)::may_ask()")) store<u32>(screen + 20, symbol("(anonymous namespace)::may_ask()"));
            }
            for (u32 i = 0; i < 2 && !splash; ++i) s.call(show, {s.string("READY"), 0, 0});
        }
        store<u32>(screen + 8, 1);
        store<u32>(screen + 12, splash);
        if (!s.call("gxb_boot_check", {screen})) throw Stopped("the pack can't be used");
        say("the pack is open");
        if (splash) s.call("gxb::splash::finish()", {function([](Script&) { return 0; })});
        if (gpu && !(s.call("gxb::nv2a::device_start(unsigned int)", {1740 * 1024}) & 0xFF)) throw Stopped("the driver didn't start");
        if (gpu) {  // which made Direct3D send the last of its own state
            s.call("_D3DDevice_KickPushBuffer@0");
            gpu->library_is_done();
            // Direct3D waits rarely, for a full push buffer. Once here, so that its callback always runs.
            s.call("__ZN3D3D21KickOffAndWaitForIdleEv@0");
        }
        s.call("gxb_os_init");
        // device_rest() itself is inlined into main.
        if (gpu) store<u32>(symbol("gxb::nv2a::(anonymous namespace)::rest"), symbol("gxb_frame_rest"));
        else screen_without_gpu();
        s.call("gxb_frame_start");
        s.call("gxb_options_install_game");
        in_game = true;
        s.call("gxb_run_game_ctors");
        say("constructors done");
        if (game) return game(s);
        return s.call("gxbGameMain()");
    }

    void screen_without_gpu() {
        const u32 mode = symbol("gxb::video::(anonymous namespace)::screen");
        store<u32>(mode, 640);
        store<u32>(mode + 4, 480);
        store<u32>(mode + 8, 60);
        store<u32>(mode + 12, 1);
        start("display", [this](Script& t) {
            const u32 data = t.room(12);  // D3DVBLANKDATA
            for (;;) {
                t.sleep_ms(1000 / 60);
                store<u32>(data, ++blanks);
                store<u32>(data + 4, pictures);
                store<u32>(data + 8, 0);
                t.call("gxb::video::(anonymous namespace)::on_vertical_blank(_D3DVBLANKDATA*)", {data});
            }
            return 0;
        }, 15);
    }
};

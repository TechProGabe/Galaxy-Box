// SPDX-License-Identifier: GPL-3.0-only
//
// Our program on the made-up console, started the way src/hw/main.cpp does it, but without a screen, pads and a GPU (card S06).
#pragma once

#include "xbox/machine.h"

struct Console : Machine {
    std::string stopped;  // what gxb_fatal said
    u32 blanks = 0, pictures = 0;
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
        // Metrowerks prints nothing for %s with a null pointer, and LayoutHolder and ResourceHolder count on it. RXDK prints "(null)".
        // Until src/sdk/clib.cpp has a printf that agrees: take that text out of the program.
        const u32 from = load<u32>(0x10104), size = load<u32>(0x1010C);
        for (u32 at = from; at < from + size - 7; ++at) {
            if (memcmp(memory + at, "(null)", 7) == 0) memory[at] = 0;
        }
        // G07's: layouts still ask for the Wii's kind of picture file, and TPLGet is a stub that gives none.
        replace_simple("nw4r::lyt::TexMap::ReplaceImage(TPLPalette*, unsigned long)", [](Thread&) { return 0; }, 2);
        // A02's and P10's: the pack has no sound yet, and the game can't make its sound system without. If it could, the sound thread,
        // which is above all others, would ask for ever whether the sound chip has started.
        replace_simple("AudSystemWrapper::createAudioSystem()", [](Thread&) { return 0; });
        for (const char* what : {"WaveDataAtSystemInit", "StaticWaveData", "StageWaveData", "ScenarioWaveData"}) {
            replace_simple(std::string("AudSystemWrapper::isLoadDone") + what + "() const", [](Thread&) { return 1; });
        }
        // Direct3D's part of src/hw/video.cpp: pictures that nobody sees.
        replace_simple("gxb_video_next", [this](Thread&) { return ++pictures; });
        replace_simple("gxb_video_black", [](Thread&) { return 0; });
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
        s.call("gxb_os_init");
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
        s.call("gxb_frame_start");
        in_game = true;
        s.call("gxb_run_game_ctors");
        say("constructors done");
        if (game) return game(s);
        return s.call("gxbGameMain()");
    }
};

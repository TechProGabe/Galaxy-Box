// SPDX-License-Identifier: GPL-3.0-only
//
// The start of the game (card S06): default.xbe from its entry point through gxbGameMain, the logo scene, the permanent archives and
// the title screen to the file select, on the made-up console. No part of the game is replaced, so it also runs the converted models,
// effects, layouts and saves of the made-up pack.
//
//   test_start <folder with default.xbe> <GALAXY.GXP> [trace | quit | silent | broken]
//
// quit: in the logo scene, hold the buttons that end the game, until it leaves.
// silent: a pack without sound files. broken: a sound chip that doesn't answer. All but silent need `gxfixture --size loud`.
// trace: print the log, and the first time each part of the start runs.
#include <algorithm>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <fstream>
#include <iterator>

#include "../audio/on_console.h"
#include "../console/console.h"

extern "C" void gxb_log(const char* format, ...) {  // the sound chip's model
    va_list words;
    va_start(words, format);
    vprintf(format, words);
    va_end(words);
    printf("\n");
}

namespace {

// In this order. The words are from the map.
const char* const steps[] = {
    "GameSystem::init()",
    "GameSystemObjHolder::init()",
    "NrvGameSystem::GameSystemInitializeAudio::execute(Spine*) const",
    "NrvGameSystem::GameSystemInitializeLogoScene::execute(Spine*) const",
    "GameSystemSceneController::initializeScene()",
    "LogoScene::LogoScene()",
    "LogoScene::init()",
    "GameSystemSceneController::startScene()",
    "NrvGameSystem::GameSystemLoadStationedArchive::execute(Spine*) const",
    "LogoScene::update()",
    "LogoScene::calcAnim()",
    "LogoScene::draw() const",
    "StageDataHolder::initPlacement()",
    "MarioActor::init(JMapInfoIter const&)",
    "FileSelector::init(JMapInfoIter const&)",
    "NrvFileSelector::FileSelectorNrvTitle::execute(Spine*) const",
    "(anonymous namespace)::TitleSequenceProductLogoDisplay::execute(Spine*) const",
    "NrvFileSelector::FileSelectorNrvTitleEnd::execute(Spine*) const",
    "NrvFileSelector::FileSelectorNrvFileSelect::execute(Spine*) const",
};

// The title's music is a stream with a tone on each side, and pressing the buttons there has a sound: those of the made-up
// archive (tests/fixtures/gen/src/wii/sound.rs).
void hear() {
    const auto first = std::find_if(chip.left.begin(), chip.left.end(), [](float x) { return x != 0.0f; });
    if (chip.left.end() - first < 48000) throw std::runtime_error("no sound");
    const long from = first - chip.left.begin();
    const auto tone = [from](const std::vector<float>& side) { return frequency({side.begin() + from, side.begin() + from + 40000}, 0); };
    const double left = tone(chip.left), right = tone(chip.right);
    GxbAudioStats stats;
    gxb_audio_stats(&stats);
    printf("the title's music: %.2f Hz on the left, %.2f Hz on the right, then %u notes and sounds\n", left, right, stats.started - 2);
    if (fabs(left / 320.0 - 1.0) > 0.0006 || fabs(right / 480.0 - 1.0) > 0.0006) throw std::runtime_error("it should be 320 and 480 Hz");  // a cent
    if (stats.started < 3 + 8 || stats.refused || stats.stuck) throw std::runtime_error("a voice is missing");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    int code = 1;
    size_t next = 0;
    std::string order;
    const std::string what = argc > 3 ? argv[3] : "";
    Console console(argv[1]);
    const auto once = [&](const std::string& name, std::function<void(Thread&)> then) {
        console.observe(name, [seen = false, then](Thread& t) mutable {
            if (!seen) then(t);
            seen = true;
        });
    };
    if (what == "trace") {
        console.print = true;
        for (const char* part : {"::execute(Spine*) const", "LogoScene", "HeapMemoryWatcher::", "Holder::init"}) {
            for (const std::string& name : console.names_with(part)) {
                if (std::find(std::begin(steps), std::end(steps), name) != std::end(steps)) continue;
                once(name, [&console, name](Thread& t) { console.say(name + "   on " + t.name); });
            }
        }
    }
    // The title waits for A and B together, and only a press counts.
    console.plug_in_pad();
    plug_in_sound(console);
    if (what == "broken") console.replace_simple("gxb_audio_open", [](Thread&) { return 0; });
    // A developer build's hint draws over the title by itself, and there is no screen here
    if (console.has("gxb_stage_list_install")) console.replace_simple("gxb_stage_list_install", [](Thread&) { return 0; });
    const auto press = [&console](u8 how_far) { console.pressure[0] = console.pressure[1] = how_far; };
    u64 selecting = 0;  // when the file select came up
    for (const char* step : steps) {
        if (what == "quit") break;  // the other run looks at these
        // GameSystem::init() may be inlined, and then there's nothing to watch.
        if (console.names_with(step).empty()) {
            order += std::string("  (inlined: ") + step + ")\n";
            continue;
        }
        once(step, [&, step](Thread& t) {
            console.say(std::string(step) + "   on " + t.name);
            while (next < std::size(steps) && console.names_with(steps[next]).empty()) ++next;
            if (next >= std::size(steps) || strcmp(steps[next], step) != 0) throw std::runtime_error(std::string(step) + " came too early");
            ++next;
            if (strstr(step, "LogoDisplay")) press(255);
            if (strstr(step, "TitleEnd")) press(0);
            if (next == std::size(steps)) selecting = console.now;
        });
    }
    // The file select's music has a second half with a rhythm (AudMultiBgm), which the made-up archive has not. It plays the sequence
    // there: four notes and four drums, from two tracks.
    console.observe("MR::startStageBGM(char const*, bool)", [&](Thread& t) {
        const char other[] = "BGM_MADE_MELODY";
        if (console.string(console.arg(t, 0)) != "MBGM_FILE_SELECT") return;
        for (u32 i = 0; i < sizeof(other); ++i) console.store<u8>(console.arg(t, 0) + i, static_cast<u8>(other[i]));
    });
    bool left = false;
    if (what == "quit") {
        console.replace("LogoScene::calcAnim()", [&](Script& s) { return s.call("gxbRemoteQuit()"); });
        console.replace("gxb_leave_game", [&](Script& s) {
            left = true;
            for (;;) s.sleep_ms(1000);
            return 0u;
        });
    }
    std::ifstream file(argv[2], std::ios::binary);
    console.files["GALAXY.GXP"] = {std::istreambuf_iterator<char>(file), {}};

    const auto lines = [&](const char* words) {
        return std::count_if(console.log.begin(), console.log.end(), [&](const std::string& line) { return line.find(words) != std::string::npos; });
    };
    try {
        console.power_on();
        if (what == "quit") {
            console.run([&] { return left || console.now > 20'000'000'000ull; });
            if (!left) throw std::runtime_error("the game didn't leave");
            printf("quit: the game left after %.1f s\n", static_cast<double>(console.now) / 1e9);
            fflush(stdout);
            _exit(0);
        }
        // Two more seconds of the file select: its camera, its numbers and the hand that shows how to point.
        console.run([&] { return console.now > 20'000'000'000ull || (selecting && console.now > selecting + 2'000'000'000ull); });
        if (next != std::size(steps)) throw std::runtime_error(std::string("the start never got to ") + steps[next]);
        if (!lines("Scenario.arc: ")) throw std::runtime_error("the start never got to the scenario data");
        if (!lines("the game's first picture")) throw std::runtime_error("no picture");
        // The pack's paths have no capitals; ScenarioDataParser.cpp gets them back from the list of zones.
        if (lines("so its capitals are unknown")) throw std::runtime_error("a galaxy's name has no capitals");
        for (const std::string& line : console.log) {
            if (line.find("isn't in the pack") != std::string::npos && line.find("/AudioRes/") == std::string::npos) throw std::runtime_error(line);
        }
        if (what == "silent" && !lines("The game is silent")) throw std::runtime_error("the log should say that there is no sound");
        if (what == "broken" && !chip.starts.empty()) throw std::runtime_error("a voice was started on a chip that isn't there");
        if (what != "silent" && what != "broken") hear();
        printf("%sthe start: the file select runs, %ld loads, %u pictures, %.1f s of the made-up console's time\n", order.c_str(),
               static_cast<long>(lines("[load] ")), console.pictures, static_cast<double>(console.now) / 1e9);
        code = 0;
    } catch (const std::exception& e) {
        printf("%.3f s: %s\n", static_cast<double>(console.now) / 1e9, e.what());
        if (what == "trace") printf("%s", console.all_threads().c_str());
    }
    fflush(stdout);
    _exit(code);  // threads of scripts may still wait
}

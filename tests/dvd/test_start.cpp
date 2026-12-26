// SPDX-License-Identifier: GPL-3.0-only
//
// The start of the game (card S06): default.xbe from its entry point through gxbGameMain to the logo scene, and on through the permanent
// archives to the first model (card G06), on the made-up console.
//
//   test_start <folder with default.xbe> <GALAXY.GXP> [trace | quit]
//
// quit: in the logo scene, hold the buttons that end the game, until it leaves.
// trace: print the log, and the first time each part of the start runs.
#include <algorithm>
#include <stdio.h>
#include <unistd.h>

#include <fstream>
#include <iterator>

#include "console.h"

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
};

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
        });
    }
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

    // Models are card G06's. In place of the first one, the thread does what comes after all of them: the game's own parser reads the
    // scenario data. The galaxy's name must have its capitals back, which the pack's paths don't have.
    std::string galaxy;
    console.replace("J3DModelLoaderDataBase::loadBinaryDisplayList(void const*, unsigned long)", [&](Script& s) {
        const u32 parser = s.room(0x200);  // a NameObj, then ScenarioData* [64]
        memset(s.m.memory + parser, 0, 0x200);
        s.call("ScenarioDataParser::ScenarioDataParser(char const*)", {s.string("parser")}, parser);
        const u32 first = s.m.load<u32>(parser + 0x0C);
        galaxy = first ? s.m.string(s.m.load<u32>(first + 4)) : "missing";
        for (;;) s.sleep_ms(1000);
        return 0u;
    });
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
        // The scenario data is the last thing that comes from the pack here, found through the list of /StageData's folders.
        console.run([&] { return console.now > 20'000'000'000ull || !galaxy.empty(); });
        if (next != std::size(steps)) throw std::runtime_error(std::string("the start never got to ") + steps[next]);
        if (!lines("Scenario.arc: ")) throw std::runtime_error("the start never got to the scenario data");
        if (!lines("the game's first picture")) throw std::runtime_error("no picture");
        if (galaxy != "FileSelect") throw std::runtime_error("the galaxy's name is '" + galaxy + "'");
        for (const std::string& line : console.log) {
            if (line.find("isn't in the pack") != std::string::npos && line.find("/AudioRes/") == std::string::npos) throw std::runtime_error(line);
        }
        printf("%sthe start: the logo scene runs, %ld loads, %u pictures, %.1f s of the made-up console's time\n", order.c_str(),
               static_cast<long>(lines("[load] ")), console.pictures, static_cast<double>(console.now) / 1e9);
        code = 0;
    } catch (const std::exception& e) {
        printf("%.3f s: %s\n", static_cast<double>(console.now) / 1e9, e.what());
        if (what == "trace") printf("%s", console.all_threads().c_str());
    }
    fflush(stdout);
    _exit(code);  // threads of scripts may still wait
}

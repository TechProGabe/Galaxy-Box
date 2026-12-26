// SPDX-License-Identifier: GPL-3.0-or-later
//
// The samples of a scene (src/sdk/ax/waves.cpp). The game's own AudSceneMgr goes from scene to scene and loads its banks; what is in
// them is made up, in three sizes, because nobody here has seen the real ones. Every block of every wave says which it is, and
// after each step the blocks under the chip's voices are checked: nobody ever plays what was overwritten.
#include <math.h>
#include <string.h>

#include <algorithm>
#include <deque>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <utility>

#include "stage.h"

namespace {

constexpr uint32_t kRoomBytes = GXB_MEM_ARAM_BYTES - 0x5000 - 2 * 20 * kStreamBlock;
constexpr uint32_t kAllFits = kRoomBytes - kRoomBytes / 32;  // up to here waves.cpp reads everything ahead: a little is lost between the waves
const int kStatic[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 11};
const char* const kStages[] = {
    "HellProminenceGalaxy", "OceanRingGalaxy", "OceanFloaterLandGalaxy", "OceanPhantomCaveGalaxy", "EggStarGalaxy", "StarDustGalaxy", "BattleShipGalaxy",
    "CannonFleetGalaxy", "PhantomGalaxy", "CosmosGardenGalaxy", "AstroDome", "IceVolcanoGalaxy", "HeavenlyBeachGalaxy", "KoopaBattleVs1Galaxy", "AstroGalaxy",
    "HoneyBeeKingdomGalaxy", "ReverseKingdomGalaxy", "FileSelect", "SurfingLv1Galaxy", "SandClockGalaxy", "TriLegLv1Galaxy", "TriLegLv2Galaxy",
    "KoopaJrShipLv1Galaxy", "KoopaJrDriverGalaxy", "FactoryGalaxy", "HoneyBeeExGalaxy", "TamakoroExLv1Galaxy", "TamakoroExLv2Galaxy", "HeavensDoorGalaxy",
    "FloaterOtaKingGalaxy", "TransformationExGalaxy", "LibraryRoom", "PeachCastleGardenGalaxy", "FishTunnelGalaxy", "TearDropGalaxy", "EpilogueDemoStage",
    "KoopaBattleVs3Galaxy", "DarkRoomGalaxy", "PeachCastleFinalGalaxy", "SkullSharkGalaxy", "SnowCapsuleGalaxy"};

struct MadeWave { uint32_t bytes; bool loop; int file; };
struct MadeBank {
    std::vector<std::vector<MadeWave>> files;
    Bytes bank;
    WaveSet waves;
    uint32_t bytes = 0;
};
std::deque<std::map<int, MadeBank>> all_banks;  // each with its own files: what is on a disc doesn't change
#define banks all_banks.back()
std::deque<std::string> names;
std::vector<TestFile> files;

// The library's own distributions and std::shuffle differ from one computer to the next, and so does the order in which the arguments of a
// call are worked out. So: these, and never two random numbers in one call.
double bell(std::mt19937& random) {
    double sum = -6.0;
    for (int i = 0; i < 12; ++i) sum += random() / 4294967296.0;
    return sum;
}
template <class T> void shuffle(std::vector<T>& list, std::mt19937& random) {
    for (size_t i = list.size(); i > 1; --i) std::swap(list[i - 1], list[random() % i]);
}

// A block: file, wave, place.
uint32_t mark(int file, uint32_t wave) { return static_cast<uint32_t>(file) << 16 | wave | 0x80000000u; }

// `each`: bytes in one file of a bank. Most sounds are short and a few are long, as in any such collection.
void make_banks(uint32_t each_static, uint32_t each_scene, uint32_t seed = 77) {
    std::mt19937 random(seed);
    for (int number = 0; number < 48; ++number) game_no_bank(number);
    all_banks.emplace_back();
    for (int number = 0; number < 48; ++number) {
        const bool always = std::find(std::begin(kStatic), std::end(kStatic), number) != std::end(kStatic);
        MadeBank& made = banks[number];
        std::vector<WaveGroup> groups;
        Bank bank;
        bank.oscillators = {{0, {{0, 0, 32767}, {14, 0, 0}}, {{0, 10, 0}, {15, 0, 0}}}};
        int id = 0;
        for (int file = 0; file < (number == 34 ? 3 : 1); ++file) {
            const uint32_t most = always ? each_static : each_scene;
            WaveGroup group;
            names.push_back("set" + std::to_string(all_banks.size()) + "bank" + std::to_string(number) + "_" + std::to_string(file) + ".aw");
            group.file = names.back();
            made.files.emplace_back();
            for (uint32_t bytes = 0; bytes < most && id < 230;) {
                const uint32_t blocks = static_cast<uint32_t>(std::min(std::max(exp(log(9000.0) + 1.1 * bell(random)), 400.0), 400000.0)) / 36;
                Wave wave = {id, 24000.0f, blocks, random() % 6 ? 0xFFFFFFFF : 0, 0, 60, nullptr};
                group.waves.push_back(wave);
                made.files.back().push_back({blocks * 36, wave.loop_block == 0, static_cast<int>(files.size()) + file});
                bytes += blocks * 36, made.bytes += blocks * 36;
                Instrument instrument;
                instrument.oscillators = {0};
                instrument.keys = {{127, {{127, id, 1.0f, 1.0f}}}};
                bank.instruments.push_back(instrument);
                ++id;
            }
            groups.push_back(group);
        }
        made.bank = make_bank(bank, static_cast<uint32_t>(number));
        made.waves = make_waves(groups, static_cast<uint32_t>(number));
        for (size_t file = 0; file < made.files.size(); ++file) {
            Bytes& bytes = made.waves.files[file];
            uint32_t at = 0;
            for (size_t w = 0; w < made.files[file].size(); ++w) {
                for (uint32_t block = 0; block < made.files[file][w].bytes / 36; ++block, at += 36) {
                    const uint32_t who = mark(static_cast<int>(files.size()), static_cast<uint32_t>(w));
                    memcpy(&bytes[at], &who, 4), memcpy(&bytes[at + 4], &block, 4);
                }
            }
            files.push_back({names[names.size() - made.files.size() + file].c_str(), bytes.data(), static_cast<unsigned>(bytes.size())});
        }
    }
    test_files = files.data(), test_file_count = static_cast<int>(files.size());
    for (auto& [number, made] : banks) CHECK(game_tables(number, made.bank.data(), made.waves.table.data()) == 3, "bank %d", number);
}

// --- what the chip plays --------------------------------------------------------------------------------------------------------------
struct Playing { uint32_t start = 0, who = 0; double place = 0.0; };
Playing playing[GXB_AUDIO_VOICES];
std::set<uint32_t> asked;
long long right_blocks, wrong_blocks;
void look() {
    for (int i = 0; i < GXB_AUDIO_VOICES; ++i) {
        const ChipModel::Voice& v = chip.voices[i];
        if (!v.on) {
            playing[i] = {};
            continue;
        }
        uint32_t who, block;
        const uint32_t cut = static_cast<uint32_t>(v.place) / 64;
        memcpy(&who, chip.samples + v.wave.start + cut * 36, 4), memcpy(&block, chip.samples + v.wave.start + cut * 36 + 4, 4);
        Playing& p = playing[i];
        const bool same = p.start == v.wave.start && p.who;
        const bool good = block == cut && asked.count(who) && (!same || p.who == who || v.place < p.place);
        ++(good ? right_blocks : wrong_blocks);
        p = {v.wave.start, who, v.place};
    }
}
GameWaves sum, last_seen;
void add_up() {  // the numbers begin again after each line in the log
    GameWaves w;
    game_waves_stats(&w);
    if (w.notes < last_seen.notes) last_seen = {};
    sum.notes += w.notes - last_seen.notes, sum.late += w.late - last_seen.late, sum.missed += w.missed - last_seen.missed;
    sum.read_kb += w.read_kb - last_seen.read_kb, sum.worst_ms = std::max(sum.worst_ms, w.worst_ms), sum.used = w.used;
    last_seen = w;
}
void steps(int count) {
    for (; count > 0; --count) {
        advance(1), look();
        if (chip.frames % 7 == 0) add_up();
    }
}
constexpr int kLongest = 14000;  // steps: longer than any wave

// --- playing ------------------------------------------------------------------------------------------------------------------------------
struct Player {
    std::mt19937 random{9};
    std::deque<std::pair<int, void*>> held;  // when to let go of a loop
    int clock = 0;

    // The banks that may be asked: as many notes from those that are always there as from the scene's.
    void play(const std::vector<int>& scene, int luigi, double s, double notes_a_second) {
        for (int i = static_cast<int>(s / kStep); i > 0; --i, ++clock) {
            while (!held.empty() && held.front().first <= clock) game_note_release(held.front().second, 0), held.pop_front();
            if (random() % 100000 < notes_a_second * kStep * 100000.0) {
                const int number = scene.empty() || random() % 2 ? kStatic[random() % std::size(kStatic)] : scene[random() % scene.size()];
                const MadeBank& bank = banks[number];
                const size_t file = number == 34 ? static_cast<size_t>(1 + luigi) : 0;
                size_t program = 0;
                for (size_t f = 0; f < file; ++f) program += bank.files[f].size();
                // Few sounds are heard often and most seldom: the nth about 1/n as often as the first.
                const std::vector<MadeWave>& waves = bank.files[file];
                const double u = static_cast<double>(random() % 100000) / 100000.0;
                const size_t rank = std::min(static_cast<size_t>(exp(u * log(static_cast<double>(waves.size()) + 1.0)) - 1.0), waves.size() - 1);
                const size_t wave = rank * 7919 % waves.size();
                asked.insert(mark(waves[wave].file, static_cast<uint32_t>(wave)));
                void* note = game_note(number, static_cast<int>(program + wave), 60, 100, 64, 0);
                CHECK(note, "bank %d, wave %zu", number, wave);
                if (note && waves[wave].loop) held.push_back({clock + 400, note});
            }
            steps(1);
        }
    }
    void end() {
        while (!held.empty()) steps(1), ++clock, held.front().first <= clock ? (game_note_release(held.front().second, 0), held.pop_front()) : void();
    }
};

// The game's tables, read from what AudSceneMgr did.
std::vector<int> scene_banks() {
    std::vector<int> found;
    for (int number = 0; number < 48; ++number) {
        if (std::find(std::begin(kStatic), std::end(kStatic), number) == std::end(kStatic) && game_bank_loaded(number)) found.push_back(number);
    }
    return found;
}

void go(const char* stage, int scenario, int luigi, unsigned& most_ms) {
    game_scene(stage, scenario, luigi);
    unsigned count = 0;
    while (game_scene_loading() && count < 40000) steps(1), ++count;
    CHECK(count < 40000, "%s never ended loading", stage);
    most_ms = std::max(most_ms, static_cast<unsigned>(count * kStep * 1000.0));
}

// `gxprep census` adds up the banks of each stage from a list of its own. The game loads every stage and scenario, and must agree.
void census_list() {
    game_reset();
    make_banks(4 << 10, 4 << 10);
    game_start_scenes();
    const std::string here = __FILE__;
    std::ifstream file(here.substr(0, here.find_last_of('/') + 1) + "../../prep/core/src/census/stages.txt");
    std::map<std::string, std::map<int, std::set<int>>> list;  // stage, scenario (0: all), banks
    std::string line;
    while (std::getline(file, line)) {
        std::istringstream words(line);
        std::string first, scenarios;
        if (line[0] == '#' || !(words >> first)) continue;
        std::set<int> numbers;
        if (first != "room" && first != "always" && first != "player") words >> scenarios;
        for (int n; words >> n;) numbers.insert(n);
        if (first == "room") CHECK(numbers == std::set<int>{static_cast<int>(kRoomBytes)}, "the census has another room");
        else if (first == "always") CHECK(numbers == std::set<int>(std::begin(kStatic), std::end(kStatic)), "the census has other banks that are always there");
        else if (first == "player") CHECK(numbers == (std::set<int>{34, 1, 2}), "the census has another player's bank");
        else if (scenarios == "*") list[first][0] = numbers;
        else for (char c : scenarios) if (c != ',') list[first][c - '0'] = numbers;
    }
    CHECK(list.size() == 51, "%zu stages in the census's list", list.size());
    for (const char* stage : kStages) CHECK(list.count(stage), "%s isn't in the census's list", stage);
    unsigned most = 0;
    for (auto& entry : list) {
        for (int scenario = 1; scenario <= 6; ++scenario) {
            go(entry.first.c_str(), scenario, 0, most);
            std::set<int> want = entry.second[0];
            if (entry.second.count(scenario)) want.insert(entry.second[scenario].begin(), entry.second[scenario].end());
            want.insert(34);
            const std::vector<int> loaded = scene_banks();
            CHECK(std::set<int>(loaded.begin(), loaded.end()) == want, "%s, scenario %d: the census has other banks", entry.first.c_str(), scenario);
        }
    }
    printf("census: the game loads what its list says, %zu stages with 6 scenarios\n", list.size());
}

// The bytes of a scene, and how many of the `held` waves aren't in it.
uint32_t scene_bytes(const std::vector<int>& loaded, int luigi, const std::set<uint32_t>& held, int& others) {
    std::set<int> there;
    uint32_t bytes = 0;
    const auto add = [&](const std::vector<MadeWave>& waves) {
        for (const MadeWave& wave : waves) bytes += wave.bytes, there.insert(wave.file);
    };
    for (int number : kStatic) add(banks[number].files[0]);
    for (int number : loaded) add(banks[number].files[number == 34 ? static_cast<size_t>(1 + luigi) : 0]);
    others = 0;
    for (uint32_t who : held) others += !there.count(static_cast<int>(who >> 16 & 0x7FFF));
    return bytes;
}
bool reading() {
    for (int number = 0; number < 48; ++number) {
        if (game_waves_busy(number)) return true;
    }
    return false;
}

// What is promised, for each scene and whatever came before it: once a scene that fits has been read, no note waits for the disk. With one
// exception: a wave that notes of the scene before still play can't be moved, and may leave no stretch that is long enough for another.
// `busy`: the game loads files of 4 MB from all over the disk the whole time, and every read is the worst that a disk can do.
void scenes(const char* what, uint32_t each_static, uint32_t each_scene, bool fit, double s, bool busy = false, uint32_t seed = 31) {
    game_reset();
    chip.keep = false;
    make_banks(each_static, each_scene, seed + 46);  // another disc each time
    asked.clear();
    std::unique_ptr<Loads> loads(busy ? new Loads(2, 4 << 20) : nullptr);
    drive.worst = busy;
    game_start_scenes();
    unsigned loading = 0;
    while (game_scene_loading()) steps(1);
    Player player;
    std::mt19937 random(seed);
    player.random.seed(seed + 1000);
    add_up();
    sum = {};
    uint32_t most = 0, least = 0xFFFFFFFF;
    int full = 0, all = 0, cut = 0;
    const char* largest = "";
    std::vector<const char*> stages(std::begin(kStages), std::end(kStages));
    shuffle(stages, random);
    int last = 0;
    for (const char* stage : stages) {
        const int luigi = random() % 5 == 0;
        // Notes go on playing while the files under them are dropped.
        player.play(scene_banks(), last, 0.2, 40.0);
        last = luigi;
        std::set<uint32_t> held;
        for (const Playing& p : playing) {
            if (p.who) held.insert(p.who);
        }
        go(stage, 1 + static_cast<int>(random() % 6), luigi, loading);
        std::vector<int> loaded = scene_banks();
        int others;
        const uint32_t bytes = scene_bytes(loaded, luigi, held, others);
        if (bytes > most) most = bytes, largest = stage;
        least = std::min(least, bytes);
        full += bytes <= kAllFits, ++all;
        // The game doesn't wait for banks that it has all the time, though they may have to be read again. And notes of the last scene
        // that still wait give up after half a second.
        for (int i = 0; i < 20000 && reading(); ++i) steps(1);
        CHECK(!reading(), "%s is read forever", stage);
        steps(250);
        add_up();
        const unsigned late = sum.late;
        player.play(loaded, luigi, s, 10.0);
        add_up();
        if (bytes > kAllFits) continue;
        GameWaves w;
        game_waves_stats(&w);
        cut += w.no_place > 0;
        CHECK(!w.no_place || others, "seed %u, %s: %u waves without a place, and nothing in the way", seed, stage, w.no_place);
        CHECK(w.no_place || sum.late == late, "seed %u, %s: %u notes late in a scene that fits, %u bytes", seed, stage, sum.late - late, bytes);
    }
    player.end();
    loads.reset();
    drive.worst = false;
    steps(kLongest);
    add_up();
    CHECK(!sum.used, "%u waves are still held", sum.used);
    CHECK(right_blocks > 0 && !wrong_blocks, "%lld wrong blocks of %lld", wrong_blocks, right_blocks);
    CHECK(!sum.missed, "%u notes missed", sum.missed);
    if (fit) CHECK(full * 2 >= all, "only %d of %d scenes fit", full, all);
    printf("%s: a scene has %.1f to %.1f MB (%s), %d of %d fit, %d of them had no place for a long wave; loading takes up to %.1f s\n", what, least / 1e6, most / 1e6, largest, full, all, cut, loading / 1000.0);
    printf("    %u notes: %.1f %% waited for the disk, %u ms at most, none missed; %.1f MB read in %.0f minutes\n", sum.notes,
           100.0 * sum.late / std::max(1u, sum.notes), sum.worst_ms, sum.read_kb / 1000.0, all * s / 60.0);
}

// Scenes that end before they are loaded, with notes from the first moment on: files are dropped while their waves come in.
void hurry(int changes) {
    game_reset();
    make_banks(400 << 10, 1500 << 10);
    asked.clear();
    game_start_scenes();
    Player player;
    std::mt19937 random(5);
    const long long wrong_before = wrong_blocks;
    for (int i = 0; i < changes; ++i) {
        const int luigi = random() % 2;
        const char* const stage = kStages[random() % std::size(kStages)];
        game_scene(stage, 1 + static_cast<int>(random() % 6), luigi);
        player.play(scene_banks(), luigi, random() % 200 / 1000.0, 100.0);
    }
    player.end();
    steps(kLongest);
    add_up();
    CHECK(wrong_blocks == wrong_before && !sum.used, "%lld wrong blocks, %u waves still held", wrong_blocks - wrong_before, sum.used);
    printf("hurry: %d scenes that ended before they were loaded: nobody played what was overwritten\n", changes);
}

// --- what goes wrong ------------------------------------------------------------------------------------------------------------------
void trouble() {
    game_reset();
    make_banks(100 << 10, 200 << 10);
    asked.clear();
    log_lines.clear();
    // Files that can't be read: silent, and the scene begins all the same. Eight lines a minute at most.
    drive.all_bad = true, drive.bad_ms = 100.0;
    game_start_scenes();
    int count = 0;
    while (game_scene_loading() && count < 20000) steps(1), ++count;
    CHECK(count < 20000, "the game waits forever");
    listen();
    CHECK(game_note(0, 0, 60, 127, 64, 0), "a note whose wave is broken");
    steps(400);
    CHECK(loudest(chip.left) == 0.0 && logged("can't be read") > 0 && logged("can't be read") <= 16, "%d lines", logged("can't be read"));
    // The drive is well again: the next note after ten seconds is heard.
    drive.all_bad = false, drive.bad_ms = 1000.0;
    steps(4100);
    asked.insert(mark(banks[0].files[0][0].file, 0));
    game_note(0, 0, 60, 127, 64, 0);
    const long long before = right_blocks;
    steps(60);
    CHECK(right_blocks > before, "heard again");
    // A voice that never turns off keeps its wave.
    steps(kLongest);
    void* note = game_note(0, 0, 60, 127, 64, 0);
    steps(4);
    for (ChipModel::Voice& v : chip.voices) v.jammed = v.on ? 1 << 30 : 0;
    if (note) game_note_release(note, 0);
    steps(4000);
    GameWaves w;
    game_waves_stats(&w);
    CHECK(w.used == 1, "%u waves held by a stuck voice", w.used);
    CHECK(!wrong_blocks, "%lld wrong blocks", wrong_blocks);
    printf("trouble: files that can't be read are silent and tried again later; a stuck voice keeps its wave\n");
}

}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    game_open();
    if (argc > 2) {  // looking for something: many seeds, only what fits
        for (uint32_t seed = 0; seed < static_cast<uint32_t>(atoi(argv[2])); ++seed) scenes("small files", 90 << 10, 240 << 10, true, 4.0, false, seed);
        return result();
    }
    const double s = argc > 1 && !strcmp(argv[1], "long") ? 60.0 : 4.0;
    // Each seed is another disc and another order. In some a scene is a little too big, and leaves the next one without waves that it needs.
    for (uint32_t seed : {31, 2, 29, 43, 60}) scenes("small files", 90 << 10, 240 << 10, true, s, false, seed);
    scenes("middling ones", 250 << 10, 600 << 10, false, s);
    scenes("as much as a Wii could hold", 400 << 10, 1500 << 10, false, s);
    scenes("the same with a busy drive", 400 << 10, 1500 << 10, false, s / 4.0, true);
    hurry(s > 10.0 ? 2000 : 200);
    trouble();
    census_list();
    return result();
}

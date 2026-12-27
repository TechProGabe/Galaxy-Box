// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game on the made-up console, with its pictures (card H02). tools/play.py is the front of it.
//
//   play <folder with default.xbe> <GALAXY.GXP> <until> <every> <script> [threads=N] [from=S] [mute=1] [compare=N] [judge=N,EVERY[,1]] [slow=N] [cpu=NS] [dirt=N] [stack=HEX] [poke=F,N,AT,X] [heaps=N] [less=ID:BYTES] [making=1] [freed=N] [held=N] [patience=S] [wall=S] [hand=1] [drive=DIR] [unguarded=1] [watch=1] [music=FILE] [disk=N] [volume=N] [language=N] [dashboard=N] [wbinvd=0] [costs=S]
//
// until, script: see docs/testing.md, "Pictures without a console". every: which pictures to send; 0 for none.
// compare: draw this picture also with tests/nv2a/picture.h, and say how much the two differ.
// judge: from `until` on, N pictures, one in EVERY. They are sent, and each pixel of theirs is also worked out as GX would (judge.h). The run ends
// after them. `judged`, `material` and `left` lines at the end. With ,1 those pictures show GX's result. A developer build only.
// slow: a chip that takes N times as long, so that the program has to wait for it. cpu: ns for
// an instruction, 2 without it; with more, more steps of the game go by undrawn. dirt: what is in all memory at the start.
// heaps: 1 prints `heap` lines at every change of scene and at the end (census.h); 2 also gives the game's heaps more room than there is.
// less: one heap gets this size, for tests; of scene.napa or scene.gddr so much is free when it is made. Needs heaps.
// making: `heap` lines also in the middle of making a heap, twice for each, as if another thread asked for memory then; and now and then in the
// middle of a change to a heap's list of free blocks, as if the run ended there.
// wbinvd=0: the processor never writes its cache back, for the test of written.h.
// freed: memory that the game gives back to its heaps is filled with this byte, and small blocks are held back for a while before the heap
// may give them out again. Whoever still uses one then fails, and not only now and then. held: how many of each heap, 64 without it. With 0
// the heaps are exactly as full as on a console.
// stack: this word, in hex, is written under the stack all the time. A console's interrupts leave theirs there, on the stack of whatever
// thread runs; this program has none. Only a local variable without a value sees it: with stack=47435000 it is 50,000 as a float, with
// stack=7fc00000 not a number.
// fresh: HEX[,FROM,TO[,AT,END]]. What the game's heaps give out is full of this word, for those that take a member for set that no
// constructor sets. Blocks are counted from 0; only those from FROM up to TO get it, and in these only the bytes from AT up to END. Everything
// else is full of dd. With a single block the log says what it is. keep: numbers of blocks that stay dd. tools/owner/check_heap.py uses them.
// costs: for the last S seconds, what each place in the program does with the processor (xbox/costs.h): `cost` and `under` lines, `counted`.
// patience: seconds of the console's time without getting to a new place, after which the run ends as failed, with every thread.
// wall: the same for this computer's time, of the whole run.
// hand: in a developer build too, the script is what a hand does with a controller, and the program hears of none. So its saves are on the
// drive as in play, and "quit" is a place too: the way back to the dashboard.
// drive: a folder with what is on E: at the start; at the end it gets everything that is there then. A file's name is its path with % for \,
// after "saves" for the game's (console.h) or "files" for the rest.
// unguarded: the list of stages doesn't switch the saves off. For the test that a save written then would be noticed.
// from: no picture is sent or drawn before this second, but for what is copied. mute: no sound at the end, and none is kept, for long runs.
// watch: looks once a second at what the program tells its watchdog, as that does on a console, and fails when it would report a hang.
// music: the loading screen's, as LOADING.GXM beside default.xbe. disk: how many KB a second the disk reads, 11,719 without it.
// volume: the settings' music volume, in percent. fps=1: with the FPS counter. debug=1: with debug mode, which `hand` needs for the list of stages; debug=file: with debugmode.txt beside the program instead. language: the row "Language", 1 English, 2 French, 3 Spanish.
// dashboard: its language as the kernel tells it, 1 English, 4 French, 5 Spanish; without it there is none.
// poke: at the Nth call of method F, changes the word at AT in its object by XOR with X. For the test of the state hash.
//
// Standard output is lines of text and pictures:
//   log SECONDS WORDS
//   point SECONDS NAME            the game got there
//   picture NUMBER SECONDS STEPS WORDS DRAWS PIXELS COPIES DRAWN    of every picture, and then, if it is one of those to send:
//   still NUMBER SECONDS          the screen changed while no picture came: the processor drew on it. Always followed by an image
//   image WIDTH HEIGHT            followed by the bytes, R8G8B8 from the top
//   sound RATE FRAMES             followed by 16-bit samples, left and right, from the start on; at the end, if the game opened the chip
//   voices STARTED REFUSED STUCK
//   loud SAMPLES DB SECONDS...   how many samples of the sound were over full scale, the loudest beside it, and when
//   note COUNT WORDS              something that the model can't draw, or that Direct3D or the driver shouldn't do
//   heap SCENE ID has= size= peak= peak_files= used= files= free= piece= blocks=
//                                 since the change of scene before. has: what it has on a console, piece: the largest free one
//   near PATH, byte N      when it failed: a file that the running thread has the address of. At most three
//   stage STARS NAME       every stage that the pack's tables have
//   late BYTES TIMES HEAP FUNCTION < FUNCTION...    asked of a heap that outlives the scenes, after the start; the innermost function first
//                                                    (HEAP/inner: of a heap that lies in it)
//   pool SCENE size= peak= count= full_size= full_peak= name=WORDS    all of a kind together, how many there are, and the fullest of them
//   methods NUMBER                how many different ones there were
//   states BYTES, and the bytes: what a developer build has in state.bin (src/port/autopad.cpp), to the last step
//   details BYTES, and the bytes: its state.txt
//   counters FROM TO, and the bytes: of a training build, what it counted (tools/pgo.py)
//   end SECONDS PICTURES | failed WORDS
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include <unistd.h>

#include "../audio/on_console.h"
#include "gxb/watchdog_core.h"
#include "census.h"
#include "judge.h"
#include "console.h"
#define GXB_DEVELOPER 1  // for the layout of a record
#include "gxb/autopad.h"
#include "gxb/pad_script.h"
#include "painter.h"
#include "second.h"
#include "written.h"

static Console* the_console;

// For freed=: JKRHeap, as in census.cpp, and the head of a block of a JKRExpHeap: 'HM' while it's in use, its size at 4.
enum : u32 { kStart = 0x30, kEnd = 0x34, kBlock = 16, kInUse = 0x484D };
constexpr u32 kHeldBytes = 1024;  // no bigger block is held back

extern "C" void gxb_log(const char* format, ...) {  // of the sound chip's model
    char words[300];
    va_list values;
    va_start(values, format);
    vsnprintf(words, sizeof words, format, values);
    va_end(values);
    the_console->say(words);
}

namespace {

// Where the game gets to, by a function that first runs then.
const struct { const char *name, *symbol; } kPoints[] = {
    {"logo", "LogoScene::init()"},
    {"file-select-loads", "FileSelector::init(JMapInfoIter const&)"},
    {"title", "(anonymous namespace)::TitleSequenceProductLogoDisplay::execute(Spine*) const"},
    {"title-end", "NrvFileSelector::FileSelectorNrvTitleEnd::execute(Spine*) const"},
    {"file-select", "NrvFileSelector::FileSelectorNrvFileSelect::execute(Spine*) const"},
    {"quit", "gxb_leave_game"},
};

bool has_symbol(const std::string& build, const std::string& name) {
    std::ifstream map(build + "/default.map");
    for (std::string line; std::getline(map, line);) {
        if (line.size() > name.size() && !line.compare(line.size() - name.size(), name.size(), name)) return true;
    }
    return false;
}

std::string printable(std::string line) {
    std::replace(line.begin(), line.end(), '\n', '|');
    return line;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 6) return 2;
    unsigned threads = std::min(std::max(std::thread::hardware_concurrency(), 1u), 8u);
    u32 compare = 0, slow = 1;
    bool forgets = false;
    int heaps = 0, making = 0, hand = 0, unguarded = 0, watch = 0, mute = 0;
    double from_second = 0;
    std::string drive;
    double patience = 0, wall = 0, costs_for = 0;
    std::string less;
    int freed = -1;
    size_t held_most = 64;
    unsigned judged = 0, judge_every = 1, judge_draws = 0;
    std::string poke, prof, music;
    u32 disk = 0, volume = 100;
    bool counter = false, debug = false, debug_file = false;
    int language = 0;
    u32 dashboard = 0;
    u32 fresh = 0, fresh_from = 0, fresh_to = ~0u, fresh_at = 0, fresh_end = ~0u, blocks = 0;
    bool fills = false;
    std::set<u32> keep;
    for (int i = 6; i < argc; ++i) {
        if (!strncmp(argv[i], "threads=", 8)) threads = static_cast<unsigned>(atoi(argv[i] + 8));
        if (!strncmp(argv[i], "compare=", 8)) compare = static_cast<u32>(atoi(argv[i] + 8));
        if (!strncmp(argv[i], "cpu=", 4)) Machine::instruction_ns = static_cast<u32>(atoi(argv[i] + 4));
        if (!strncmp(argv[i], "stack=", 6)) Machine::interrupted_stack = static_cast<u32>(strtoul(argv[i] + 6, nullptr, 16));
        if (!strncmp(argv[i], "dirt=", 5)) Machine::dirt = atoi(argv[i] + 5);
        if (!strncmp(argv[i], "poke=", 5)) poke = argv[i] + 5;
        if (!strncmp(argv[i], "judge=", 6)) sscanf(argv[i] + 6, "%u,%u,%u", &judged, &judge_every, &judge_draws);
        if (!strncmp(argv[i], "prof=", 5)) prof = argv[i] + 5;
        if (!strncmp(argv[i], "music=", 6)) music = argv[i] + 6;
        if (!strcmp(argv[i], "fps=1")) counter = true;
        if (!strcmp(argv[i], "debug=1")) debug = true;
        if (!strcmp(argv[i], "debug=file")) debug_file = true;
        if (!strncmp(argv[i], "language=", 9)) language = atoi(argv[i] + 9);
        if (!strncmp(argv[i], "dashboard=", 10)) dashboard = static_cast<u32>(atoi(argv[i] + 10));
        if (!strncmp(argv[i], "volume=", 7)) volume = static_cast<u32>(atoi(argv[i] + 7));
        if (!strncmp(argv[i], "disk=", 5)) disk = static_cast<u32>(atoi(argv[i] + 5));
        if (!strncmp(argv[i], "heaps=", 6)) heaps = atoi(argv[i] + 6);
        if (!strncmp(argv[i], "making=", 7)) making = atoi(argv[i] + 7);
        if (!strncmp(argv[i], "less=", 5)) less = argv[i] + 5;
        if (!strncmp(argv[i], "freed=", 6)) freed = atoi(argv[i] + 6) & 255;
        if (!strncmp(argv[i], "fresh=", 6)) fills = sscanf(argv[i] + 6, "%x,%u,%u,%u,%u", &fresh, &fresh_from, &fresh_to, &fresh_at, &fresh_end) > 0;
        if (!strncmp(argv[i], "keep=", 5)) {
            for (const char* p = argv[i] + 4; p && p[1]; p = strchr(p + 1, ',')) keep.insert(static_cast<u32>(atoi(p + 1)));
        }
        if (!strncmp(argv[i], "held=", 5)) held_most = static_cast<size_t>(atoi(argv[i] + 5));
        if (!strncmp(argv[i], "patience=", 9)) patience = atof(argv[i] + 9);
        if (!strncmp(argv[i], "wall=", 5)) wall = atof(argv[i] + 5);
        if (!strcmp(argv[i], "wbinvd=0")) forgets = true;
        if (!strncmp(argv[i], "costs=", 6)) costs_for = atof(argv[i] + 6);
        if (!strncmp(argv[i], "slow=", 5)) slow = static_cast<u32>(atoi(argv[i] + 5));
        if (!strncmp(argv[i], "hand=", 5)) hand = atoi(argv[i] + 5);
        if (!strncmp(argv[i], "mute=", 5)) mute = atoi(argv[i] + 5);
        if (!strncmp(argv[i], "from=", 5)) from_second = atof(argv[i] + 5);
        if (!strncmp(argv[i], "watch=", 6)) watch = atoi(argv[i] + 6);
        if (!strncmp(argv[i], "drive=", 6)) drive = argv[i] + 6;
        if (!strncmp(argv[i], "unguarded=", 10)) unguarded = atoi(argv[i] + 10);
    }
    const u32 every = static_cast<u32>(atoi(argv[4]));
    std::map<std::string, std::pair<double, int>> points;  // seconds, and the number of the read of the pad
    const auto reached = [&points](const char* name) {
        const auto found = points.find(name);
        return found == points.end() ? -1.0 : found->second.first;
    };
    // A developer build plays the script itself (src/port/autopad.cpp), and says where it is.
    const bool developer = has_symbol(argv[1], "_gxb_autopad_start"), plays = developer && !hand;
    pad_script::When until;
    static pad_script::Script<1000> script;
    // A stage is a place too, by its name. Refused rather than waited for: a run to a place that never comes has no end
    const auto known = [&](const char* name) {
        if (!*name || std::any_of(std::begin(kPoints), std::end(kPoints), [&](const auto& p) { return !strcmp(p.name, name); })) return true;
        for (int i = 0; i < script.count; ++i) {
            if (script.lines[i].what == pad_script::Line::STAGE && (!strcmp(name, "stage") || !strcmp(name, script.lines[i].stage))) return plays;
            // The game that plays by itself (src/port/roam.cpp) may get to any. Give such a run patience=
            if (script.lines[i].what == pad_script::Line::ROAM && strstr(name, "Galaxy")) return plays;
        }
        // Of the list of stages (src/port/stage_list.cpp): the times it opened, and the stages that came from it
        for (const char* again : {"list", "visit", "demo-end", "demo"}) {
            const size_t n = strlen(again);
            if (!strncmp(name, again, n) && isdigit(static_cast<unsigned char>(name[n]))) return developer || !strncmp(again, "list", 4) || !strncmp(again, "visit", 5);
        }
        return false;
    };
    std::ifstream file_of_script(argv[5], std::ios::binary);
    const std::string words{std::istreambuf_iterator<char>(file_of_script), {}};
    if (!script.read(words.c_str())) return printf("failed line %d of the script can't be understood\n", script.bad), 2;
    for (int i = 0; i < script.count; ++i) {
        if (!known(script.lines[i].when.point)) return printf("failed the script waits for %s, which nobody knows\n", script.lines[i].when.point), 2;
        if (script.lines[i].what >= pad_script::Line::STAGE && !plays) return printf("failed only a developer build can start a stage or tell its state\n"), 2;
    }

    if (!until.read(argv[3]) || !known(until.point)) return printf("failed --until %s: no such time or place\n", argv[3]), 2;

    if (heaps > 1) Machine::ram = Census::kBigger;
    Console k(argv[1], true, plays);
    std::unique_ptr<Census> census;  // made below
    if (plays) k.files["script.txt"].assign(words.begin(), words.end());
    if (!prof.empty() && !plays) return printf("failed only a developer build has the profiler\n"), 2;
    if (!prof.empty()) k.files["prof.txt"].assign(prof.begin(), prof.end()), k.ticks = true;
    // The first part, and those after it beside it: .001, .002 (docs/prep-tool.md, "Files and parts")
    const auto part = [&k](const std::string& path, const std::string& name) { return k.map_file(path, name); };
    const std::string first = argv[2];
    if (!part(first, "GALAXY.GXP")) return printf("failed there's no pack at %s\n", argv[2]), 2;
    for (int i = 1; i < 1000 && first.size() > 4; ++i) {
        char end[8];
        snprintf(end, sizeof end, ".%03d", i);
        if (!part(first.substr(0, first.size() - 4) + end, std::string("GALAXY") + end)) break;
    }
    if (!music.empty() && !part(music, "LOADING.GXM")) return printf("failed there's no music at %s\n", music.c_str()), 2;
    k.music_volume = volume;
    k.counter = counter;
    k.debug = debug;
    if (debug_file) k.files["debugmode.txt"] = {'o', 'n'};
    k.language = language;
    if (dashboard) k.settings[7] = dashboard;  // XC_LANGUAGE
    if (disk) k.bytes_per_second = disk * 1024ull;
    the_console = &k;
    if (!drive.empty()) {
        for (const auto& entry : std::filesystem::directory_iterator(drive)) {
            std::string name = entry.path().filename().string();
            std::replace(name.begin(), name.end(), '%', '\\');
            std::ifstream file(entry.path(), std::ios::binary);
            (name[0] == 's' ? k.saves : k.files)[name.substr(5)].assign(std::istreambuf_iterator<char>(file), {});
        }
    }
    if (unguarded) k.replace_simple("gxb_save_off", [](Thread&) { return 0; });
    k.plug_in_pad();
    plug_in_sound(k);
    const auto seconds = [&k] { return static_cast<double>(k.now) / 1e9; };
    int reads = 0;
    double last_point = 0;
    const auto is_time = [&] {
        const double from = until.point[0] ? reached(until.point) : 0;
        return from >= 0 && seconds() >= from + until.seconds;
    };
    const auto point = [&](const std::string& name) {
        if (!points.emplace(name, std::pair(seconds(), reads)).second) return;
        last_point = seconds();
        printf("point %.3f %s\n", seconds(), name.c_str());
    };
    for (const auto& p : kPoints) {
        // The program doesn't tell these two: one isn't on the way of somebody who plays, the other is the end
        if (!plays || !strcmp(p.name, "file-select-loads") || !strcmp(p.name, "quit")) k.observe(p.symbol, [&, name = p.name](Thread&) { point(name); });
    }
    std::string no_stage;
    int lists = 0;
    k.logged = [&](const std::string& line) {
        if (!line.compare(0, 15, "[script] place ")) point(line.substr(15));
        if (!line.compare(0, 26, "[script] there is no stage")) no_stage = line.substr(9);
        if (!line.compare(0, 7, "[roam] ")) last_point = seconds();  // it reports every 10 seconds as long as the game goes on
        if (plays || line.compare(0, 9, "[stages] ")) return;
        // Without a script the program tells no places
        if (line.find(" the list is open") != std::string::npos) point("list" + std::to_string(++lists));
        if (line.find(" plays after ") != std::string::npos) point("visit" + std::to_string(atoi(line.c_str() + 9)));
    };
    std::string states;
    if (plays) {
        k.observe("gxb_autopad_record", [&](Thread& t) {
            states.append(reinterpret_cast<const char*>(k.memory + k.load<u32>(t.cpu.r[ESP] + 4)), sizeof(GxbStateRecord));
        });
    }
    std::map<Thread*, std::vector<u32>> emptying;  // heaps, the innermost last
    std::set<u32> emptied_at;
    std::map<u32, std::deque<u32>> held;  // of each heap, the oldest first
    if (freed >= 0) {
        k.observe("JKRExpHeap::do_free(void*)", [&](Thread& t) {
            const u32 heap = t.cpu.r[ECX], at = Machine::arg(t, 0);
            if (at < k.load<u32>(heap + kStart) + kBlock || at >= k.load<u32>(heap + kEnd) || k.load<u16>(at - kBlock) != kInUse) return;
            const u32 bytes = k.load<u32>(at - kBlock + 4);
            if (census) census->forget_tables(at, at + bytes);
            memset(k.memory + at, freed, bytes);
            if (bytes > kHeldBytes) return;
            // The heap gets the block that has waited longest instead, or null, which it ignores.
            std::deque<u32>& waits = held[heap];
            u32 instead = 0;
            if (std::find(waits.begin(), waits.end(), at) == waits.end()) waits.push_back(at);  // else it was given back twice
            if (waits.size() > held_most) instead = waits.front(), waits.pop_front();
            k.store<u32>(t.cpu.r[ESP] + 4, instead);
        });
        // When it's done: before that it calls the destructors of what lies in the heap.
        for (const auto& [name, head] : {std::pair<const char*, u32>{"JKRExpHeap::do_freeAll()", kBlock}, {"JKRSolidHeap::do_freeAll()", 0}}) {
            k.observe(name, [&, head = head](Thread& t) {
                emptying[&t].push_back(t.cpu.r[ECX]);
                for (auto one = held.begin(); one != held.end();) {  // its own, and those of heaps that lie in it
                    const bool in = one->first == t.cpu.r[ECX] || (one->first >= k.load<u32>(t.cpu.r[ECX] + kStart) && one->first < k.load<u32>(t.cpu.r[ECX] + kEnd));
                    one = in ? held.erase(one) : std::next(one);
                }
                const u32 back = k.load<u32>(t.cpu.r[ESP]);
                if (!emptied_at.insert(back).second) return;
                k.observe_at(back, [&, head](Thread& s) {
                    std::vector<u32>& heaps = emptying[&s];
                    if (heaps.empty()) return;
                    const u32 start = k.load<u32>(heaps.back() + kStart) + head, end = k.load<u32>(heaps.back() + kEnd);
                    heaps.pop_back();
                    if (start < end) memset(k.memory + start, freed, end - start);
                });
            });
        }
    }
    struct Asked {
        u32 heap, bytes, back, stack;
    };
    std::map<Thread*, std::vector<Asked>> asking;  // the innermost last
    std::set<u32> given_at;
    if (fills) {
        for (const char* name : {"JKRExpHeap::do_alloc(unsigned long, int)", "JKRSolidHeap::do_alloc(unsigned long, int)"}) {
            k.observe(name, [&](Thread& t) {
                const u32 back = k.load<u32>(t.cpu.r[ESP]);
                asking[&t].push_back({t.cpu.r[ECX], Machine::arg(t, 0), back, t.cpu.r[ESP]});
                if (!given_at.insert(back).second) return;
                k.observe_at(back, [&, back](Thread& s) {
                    std::vector<Asked>& all = asking[&s];
                    if (all.empty() || all.back().back != back || s.cpu.r[ESP] <= all.back().stack) return;
                    const Asked one = all.back();
                    all.pop_back();
                    const u32 at = s.cpu.r[EAX], number = blocks++, bytes = one.bytes & ~3u;
                    if (!at) return;
                    memset(k.memory + at, 0xDD, one.bytes);
                    if (number < fresh_from || number >= fresh_to || keep.count(number)) return;
                    for (u32 i = fresh_at & ~3u; i < std::min(bytes, fresh_end); i += 4) k.store<u32>(at + i, fresh);
                    if (fresh_to - fresh_from == 1) k.say("[fresh] block " + std::to_string(number) + ", " + std::to_string(one.bytes) + " bytes, from " + k.where(s));
                });
            });
        }
    }
    // After `freed` and `fresh`: what the heap frees may be another block than the one it was asked to, and all three look at the same functions
    if (heaps) census = std::make_unique<Census>(k, heaps > 1, less);
    std::set<u32> makers;
    if (census && making) {
        k.observe_too("JKRHeap::JKRHeap(void*, unsigned long, JKRHeap*, bool)", [&](Thread& t) {
            census->print("making");
            const u32 back = k.load<u32>(t.cpu.r[ESP]);
            if (makers.insert(back).second) k.observe_at_too(back, [&](Thread&) { census->print("making"); });
        });
        // Deep in JKRExpHeap::do_alloc and do_free. Not each time: that would be thousands
        for (const char* name : {"JKRExpHeap::removeFreeBlock(JKRExpHeap::CMemBlock*)", "JKRExpHeap::joinTwoBlocks(JKRExpHeap::CMemBlock*)",
                                 "JKRExpHeap::recycleFreeBlock(JKRExpHeap::CMemBlock*)", "JKRExpHeap::appendUsedList(JKRExpHeap::CMemBlock*)",
                                 "JKRExpHeap::CMemBlock::initiate(JKRExpHeap::CMemBlock*, JKRExpHeap::CMemBlock*, unsigned long, unsigned char, unsigned char)"}) {
            if (!k.has(name)) continue;
            k.observe_too(name, [&, calls = 0u](Thread& t) mutable {
                if (calls++ % 11) return;
                census->print("changing", false);
                const u32 back = k.load<u32>(t.cpu.r[ESP]);
                if (makers.insert(back).second) k.observe_at_too(back, [&, returns = 0u](Thread&) mutable { if (returns++ % 11 == 0) census->print("changing", false); });
            });
        }
    }
    if (!poke.empty()) {
        const size_t at = poke.rfind(',', poke.rfind(',', poke.rfind(',') - 1) - 1);  // a method's name has commas too
        unsigned call = 0, where = 0, bits = 0;
        if (at == std::string::npos || sscanf(poke.c_str() + at, ",%u,%u,%u", &call, &where, &bits) != 3) return 2;
        k.observe_too(poke.substr(0, at), [&k, call, where, bits](Thread& t) mutable {
            if (--call == 0) k.store<u32>(t.cpu.r[ECX] + where, k.load<u32>(t.cpu.r[ECX] + where) ^ bits);
        });
    }
    // The game's own steps since the last picture
    u32 steps = 0, all_steps = 0, costs_flips = 0, costs_steps = 0;
    std::set<u32> callers;
    k.observe("gxb_frame_steps", [&](Thread& t) {
        const u32 back = k.load<u32>(t.cpu.r[ESP]);
        if (callers.insert(back).second) k.observe_at(back, [&](Thread& s) { steps += s.cpu.r[EAX], all_steps += s.cpu.r[EAX]; });
    });
    k.pad_asked = [&] {
        if (plays) return;
        const pad_script::Pad pad = script.at(reads++, [&](const char* name) {
            const auto found = points.find(name);
            return found == points.end() ? -1 : found->second.second;
        }, [](const char*, int) { return false; }, [] {}, [] {}, [] {}, [] {}, [] {});
        k.buttons = pad.buttons & 0xFFFF;
        for (int i = 0; i < 8; ++i) k.pressure[i] = pad.buttons >> (16 + i) & 1 ? 255 : 0;
        for (int i = 0; i < 4; ++i) k.sticks[i] = static_cast<int16_t>(pad.stick[i / 2][i % 2] * 32767);
    };

    painter::Painter painter(k.memory + 0x80000000u, Machine::ram, threads);
    look_for_unwritten(k, painter);
    painter::GxJudge judge;
    u32 judge_from = 0;                 // the first picture for it
    if (judged) {
        if (!k.has("gxb_gx_told") || !judge_every) return printf("failed only a developer build tells about its draws\n"), 2;
        painter.judge = &judge, judge.draws = judge_draws != 0;
        k.observe("gxb_gx_told", [&, at = k.symbol("gxb_gx_draw")](Thread&) {
            GxbGxTold draw;
            memcpy(&draw, k.memory + at, sizeof draw);
            judge.told(draw);
        });
    }
    k.cache.forgets = forgets;
    std::unique_ptr<Second> second;
    if (compare) second = std::make_unique<Second>(k.memory + 0x80000000u);
    Gpu& gpu = *k.gpu;
    gpu.ns_word *= slow, gpu.ns_draw *= slow, gpu.ns_picture *= slow;
    u32 sent = 0;                       // words
    bool copies = false, drawn = true;  // of the picture so far
    size_t said = 0;
    const auto judges = [&](u32 number) { return judge_from && number >= judge_from && (number - judge_from) % judge_every == 0 && (number - judge_from) / judge_every < judged; };
    const auto wanted = [&](u32 number) { return (every && number % every == 0 && seconds() >= from_second) || number == compare || judges(number); };
    const auto log = [&] {
        for (; said < k.log.size(); ++said) printf("log %s\n", printable(k.log[said]).c_str());
    };
    gpu.work_begins = [&](const Gpu::Work& w) {
        // A picture that nobody asked for still matters where it copies the screen into a texture: later ones may use it. While it
        // isn't pushed to its end, nobody knows yet.
        if (judged && !judge_from && is_time()) {
            k.store<u32>(k.symbol("gxb_gx_tells"), 1);
            judge_from = gpu.flips + 4;  // a picture or two are pushed already, and the first words after this may be late
        }
        painter.judging = judges(gpu.flips + 1);
        painter.drawing = wanted(gpu.flips + 1) || w.copies || !w.whole;
        painter.depths = w.counts;
        drawn = drawn && painter.drawing, copies = copies || w.copies;
        sent += w.words;
        if (second && gpu.flips + 1 == compare && !second->is_on()) second->begin();
    };
    gpu.counted = [&] {
        if (second && second->is_on()) second->counted(static_cast<u32>(painter.counted));
        return static_cast<u32>(painter.counted);
    };
    gpu.method = [&](u32 at, u32 v) {
        painter.method(at, v, !gpu.library_done);
        if (second) second->method(at, v, !gpu.library_done);
    };
    u32 flips_seen = 0;
    std::map<u32, u64> shown;           // the sum of each surface's bytes, as last seen
    const auto image = [&k](u32 surface) {
        const u32 width = 640, height = 480;
        std::vector<u8> bytes(width * height * 3);
        const u8* from = k.memory + 0x80000000u + surface;
        for (size_t i = 0; i < width * height; ++i, from += 4) bytes[i * 3] = from[2], bytes[i * 3 + 1] = from[1], bytes[i * 3 + 2] = from[0];
        printf("image %u %u\n", width, height);
        fwrite(bytes.data(), 1, bytes.size(), stdout);
        fflush(stdout);
    };
    const auto sum = [&k](u32 surface) {
        u64 h = 0, v;
        for (u32 at = 0; at < 640 * 480 * 4; at += 8) memcpy(&v, k.memory + 0x80000000u + surface + at, 8), h = (h ^ v) * 0x9E3779B97F4A7C15ull, h ^= h >> 29;
        return h;
    };
    gpu.flipped = [&](u32 surface) {
        log();
        if (mute) chip.left.clear(), chip.right.clear();
        printf("picture %u %.3f %u %u %u %llu %d %d\n", gpu.flips, seconds(), steps, sent, painter.draws, static_cast<unsigned long long>(painter.pixels),
               copies, drawn);
        steps = sent = painter.draws = 0, painter.pixels = 0, copies = false, drawn = true;
        if (second && second->is_on()) printf("compare %s\n", second->end(surface).c_str());
        shown[surface] = sum(surface);
        if (!wanted(gpu.flips) || gpu.flips == compare) return;
        image(surface);
    };
    // While the options screen is up the game stands still, and the processor draws on the picture that is shown.
    u32 blanks = 0;
    gxb::core::HangCheck watchdog;
    const auto told = [&k](const char* what) { return k.symbol(std::string("gxb::hw::(anonymous namespace)::") + what); };
    const u32 frames = watch ? told("frames") : 0, progress = watch ? told("progress") : 0, loading = watch ? told("loading") : 0;
    double looked = 0;
    gpu.blank = [&] {
        if (watch && seconds() - looked >= 1) {
            looked = seconds();
            const u32 count = k.load<u32>(frames);
            const bool loads = static_cast<int32_t>(k.load<u32>(loading)) > 0 || !count;
            if (watchdog.step(k.now, count, k.load<u32>(progress), loads) != watchdog.kFine) throw Fault("the watchdog would report a hang");
        }
        if (gpu.flips != flips_seen) flips_seen = gpu.flips, blanks = 0;
        if (++blanks < 6 || !gpu.flips) return;
        const u32 front = gpu.reg(0x600800) & 0x03FFFFFF;
        const u64 now = sum(front);
        if (now == std::exchange(shown[front], now)) return;
        log();
        printf("still %u %.3f\n", gpu.flips, seconds());
        if (every) image(front);
    };

    int code = 0;
    std::string failed;
    std::unique_ptr<Costs> costs;
    if (costs_for > 0) {
        costs = std::make_unique<Costs>(16u << 20), Cpu::costs = costs.get();  // the program lies below that
    }
    try {
        k.power_on();
        const auto started = std::chrono::steady_clock::now();
        k.run([&] {
            if (!no_stage.empty()) return true;
            if (costs && !costs->on) {
                const double from = until.point[0] ? reached(until.point) : 0;
                if (from >= 0 && seconds() >= from + until.seconds - costs_for) costs->on = true, costs_flips = gpu.flips, costs_steps = all_steps;
            }
            if (is_time()) {
                if (!judged || (judge_from && gpu.flips >= judge_from + (judged - 1) * judge_every)) return true;
                if (seconds() > last_point + until.seconds + 60 + judged * judge_every / 10.0) throw Fault("the pictures to judge don't come");
            } else if (patience > 0 && seconds() > last_point + patience) throw Fault("nothing new for too long");
            if (wall > 0 && std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() > wall) throw Fault("this computer's time is up");
            return false;
        }, patience > 0 ? 1ull << 62 : 600'000'000'000ull);
    } catch (const std::exception& e) {
        if (strcmp(until.point, "quit") || reached("quit") < 0) code = 1, failed = e.what();
    }
    if (!drive.empty()) {
        const auto keep = [&](std::string name, const std::vector<u8>& bytes) {
            std::replace(name.begin(), name.end(), '\\', '%');
            std::ofstream(drive + "/" + name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        };
        for (const auto& [name, bytes] : k.saves) keep("saves" + name, bytes);
        for (const auto& [name, bytes] : k.files) {
            if (!name.compare(0, 2, "E:")) keep("files" + name, bytes);
        }
    }
    log();
    if (costs) {
        Cpu::costs = nullptr;
        for (u32 at = 0; at < costs->places.size(); ++at) {
            const Costs::At& c = costs->places[at];
            if (c.instructions) printf("cost %x %u %u %u %u\n", at, c.instructions, c.slow, c.near, c.far);
        }
        for (const auto& [function, looks] : costs->under) printf("under %x %.6f\n", function, static_cast<double>(looks) / static_cast<double>(costs->looks));
        printf("counted %u %u\n", gpu.flips - costs_flips, all_steps - costs_steps);
    }
    if (judged) judge.print();
    if (census) census->print("now", false), census->print_stages(), census->print_late();
    if (census && code) census->print_near();
    for (const auto& [words_of, times] : painter.notes) printf("note %u %s\n", times, words_of.c_str());
    if (gxb_audio_is_open() && !mute) {
        const u64 frames = k.now * 48 / 1000000 / ChipModel::kFrame;
        if (frames > chip.frames) chip.run(static_cast<int>(frames - chip.frames));
        const size_t whole = static_cast<size_t>(chip.frames) * ChipModel::kFrame, first = whole - chip.left.size();  // before: not open yet
        std::vector<int16_t> samples(whole * 2);
        const auto sample = [](float x) { return static_cast<int16_t>(std::lround(std::min(std::max(x, -1.0f), 1.0f) * 32767)); };
        size_t over = 0, last_second = ~size_t{0};
        float most = 0;
        std::string when;
        for (size_t i = 0; i < chip.left.size(); ++i) {
            const float loud = std::max(std::fabs(chip.left[i]), std::fabs(chip.right[i]));
            most = std::max(most, loud);
            if (loud > 1) {
                const size_t second = (first + i) / 48000;
                if (second != last_second && when.size() < 200) when += " " + std::to_string(second);
                ++over, last_second = second;
            }
            samples[(first + i) * 2] = sample(chip.left[i]), samples[(first + i) * 2 + 1] = sample(chip.right[i]);
        }
        printf("loud %zu %.1f%s\n", over, 20 * std::log10(std::max(most, 1e-5f)), when.c_str());
        printf("sound 48000 %zu\n", whole);
        fwrite(samples.data(), 2, samples.size(), stdout);
        GxbAudioStats stats;
        gxb_audio_stats(&stats);
        printf("voices %u %u %u\n", stats.started, stats.refused, stats.stuck);
    }
    for (const char* const name : {"states", "details", "profile"}) {
        const std::string end = *name == 's' ? "\\state.bin" : *name == 'd' ? "\\state.txt" : "\\prof.bin";  // in GXB_DATA_DIR on E:
        const auto file = std::find_if(k.files.begin(), k.files.end(), [&end](const auto& f) {
            return f.first.size() > end.size() && !f.first.compare(f.first.size() - end.size(), end.size(), end);
        });
        if (file == k.files.end()) continue;
        std::string bytes(file->second.begin(), file->second.end());
        if (*name == 's') {
            if (bytes.size() < 16 || states.compare(0, bytes.size() - 16, bytes, 16)) code = 1, failed = "state.bin isn't what the program hashed";
            bytes = bytes.substr(0, 16) + states;
        }
        printf("%s %zu\n", name, bytes.size());
        fwrite(bytes.data(), 1, bytes.size(), stdout);
    }
    if (has_symbol(argv[1], "_gxb_pgo_first")) {  // a training build: from behind its first mark up to the last one
        const u32 from = k.symbol("gxb_pgo_first") + 8, to = k.symbol("gxb_pgo_last");
        printf("counters %u %u\n", from, to);
        for (u32 at = from; at < to; ++at) putchar(k.load<u8>(at));
    }
    for (const auto& t : k.threads) {
        if (t->stack_high - t->stack_low > 64) printf("stack %u %u %s\n", k.stack_used(*t), t->stack_high - t->stack_low, printable(t->name).c_str());
    }
    printf("methods %zu\n", painter.methods.size());
    if (!code && !no_stage.empty()) code = 1, failed = no_stage;
    if (fills) printf("log [fresh] %u blocks\n", blocks);
    if (code) printf("failed %.3f s: %s\n", seconds(), printable(failed).c_str());
    else printf("end %.3f %u\n", seconds(), gpu.flips);
    fflush(stdout);
    _exit(code);  // threads of scripts may still wait
}

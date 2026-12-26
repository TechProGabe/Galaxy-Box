// SPDX-License-Identifier: GPL-3.0-or-later
//
// Made-up movies on the made-up console, through the game's own MoviePlayingSequence and MoviePlayerSimple (card G15). run.py starts it.
//
//   movie <folder with default.xbe> <GALAXY.GXP of gxfixture, stage or loud> [out=FOLDER]
//
// At the file select the game is told to play one after the other. Of each: are sound and pictures together as they come out of the
// machine, are the colors right, does the story go on after it, and is nothing left over. The movies have numbers in their pictures and a
// beep in each second. With out=, some pictures as PPM.
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <thread>
#include <utility>

#include <unistd.h>

#include "../audio/on_console.h"
#include "../thp/make_thp.h"
#include "console.h"
#include "gxb/pad.h"
#include "gxb/watchdog_core.h"
#include "painter.h"

static Console* the_console;
extern "C" void gxb_log(const char* format, ...) {
    char words[300];
    va_list values;
    va_start(values, format);
    vsnprintf(words, sizeof words, format, values);
    va_end(values);
    the_console->say(words);
}

namespace {

int problems;
void check(bool good, const std::string& words) {
    if (!good) printf("FAILED: %s\n", words.c_str()), ++problems;
}

// --- the movies -------------------------------------------------------------------------------------------------------------------------

constexpr int kBars[4][3] = {{180, 128, 128}, {110, 90, 200}, {120, 60, 90}, {80, 200, 110}};  // brightness, blue, red

// 16 squares of 24 x 32 for a number, below them four bars of one color each
make_thp::Image numbered(int n) {
    make_thp::Image m(640, 368);
    std::fill(m.y.begin(), m.y.end(), static_cast<u8>(40));
    std::fill(m.u.begin(), m.u.end(), static_cast<u8>(128)), std::fill(m.v.begin(), m.v.end(), static_cast<u8>(128));
    for (int y = 32; y < 64; ++y)
        for (int x = 128; x < 512; ++x) m.y[static_cast<size_t>(y * 640 + x)] = n >> ((x - 128) / 24) & 1 ? 235 : 40;
    for (int y = 176; y < 304; ++y)
        for (int x = 128; x < 512; ++x) {
            const int* const bar = kBars[(x - 128) / 96];
            m.y[static_cast<size_t>(y * 640 + x)] = static_cast<u8>(bar[0]);
            const size_t color = static_cast<size_t>(y / 2 * 320 + x / 2);
            m.u[color] = static_cast<u8>(bar[1]), m.v[color] = static_cast<u8>(bar[2]);
        }
    return m;
}

int beep(int sample, int hertz) {
    const int at = sample % hertz;
    return at < hertz * 6 / 100 ? static_cast<int>(12000 * std::sin(at * 2 * M_PI * 1000 / hertz)) : 0;
}

make_thp::Bytes big(int frames) {
    make_thp::Plan p;
    p.frames = frames, p.picture = numbered, p.sound = [](int n, int) { return beep(n, 32000); };
    return movie(p);
}
// Some of its pictures are damaged
make_thp::Bytes little(int frames, float rate) {
    make_thp::Plan p;
    p.w = 64, p.h = 32, p.frames = frames, p.rate = rate, p.channels = 1, p.hertz = 16000;
    p.picture = [](int n) {
        make_thp::Image m(64, 32);
        std::fill(m.y.begin(), m.y.end(), static_cast<u8>(60 + n % 100)), std::fill(m.u.begin(), m.u.end(), static_cast<u8>(128)), m.v = m.u;
        return m;
    };
    p.sound = [](int n, int) { return beep(n, 16000); };
    make_thp::Layout at;
    make_thp::Bytes b = movie(p, &at);
    for (size_t i = 20; i < at.at.size(); i += 31) std::fill_n(b.begin() + at.at[i] + at.bytes[i] - 300, 60, static_cast<u8>(0xFF));  // damaged pictures
    return b;
}

// --- what comes out ---------------------------------------------------------------------------------------------------------------------

enum { kFinalBattle = 2, kEpilogueA, kEndingA = 5, kEndingB };  // MoviePlayingSequence::MovieType

// When Start has been held for long enough: at an exact moment, which a button can't be sure to hit
enum When { kNever, kOpening, kFirstPicture, kLastPicture, kInWipe, kInSubtitle };

struct Shown { double at; int number; };
struct Part {                       // one movie
    const char* name;
    double takes;                   // seconds, with the time before and after it that the story has
    std::vector<const char*> says;  // in the log
    int type;
    const char* path;
    make_thp::Bytes data;
    u32 slow = 1;                   // the graphics chip
    double silent_from = -1, silent_for = 0;  // seconds since its first picture, when the drive stops
    double press = -1;              // and when somebody presses A
    When when = kNever;             // or it is skipped
    double start = -1;              // or when somebody begins to hold Start, for two seconds
    bool numbers = make_thp::get32(data, 48 + 20) == 640;  // big()
    double from = 0, first = 0, to = 0, longest = 0, gone = 0;
    std::vector<Shown> shown = {};
    std::vector<std::string> log = {};
    std::vector<int> subtitles = {};
    std::vector<std::string> rumble = {};
    int stops = 0, ends = 0, voices[2] = {};
    double skipped = 0;
    u32 free = 0;                   // of the movie's heap, afterwards
    bool read = false, kept = false;  // stopped while a read was under way; then its memory stays taken until the next movie
};

// The color of a place in the movie as it is on the screen: 640 wide becomes 832, with 96 cut off on both sides
struct Screen {
    const u8* pixels;
    const u8* at(double x, double y) const {
        const int column = static_cast<int>(x * 1.3 - 96), row = static_cast<int>(y + 56);
        return pixels + (row * 640 + column) * 4;
    }
    int number() const {
        int n = 0;
        for (int i = 0; i < 16; ++i) n |= (at(140 + i * 24, 48)[1] > 128) << i;
        return n;
    }
};

std::vector<double> beeps(double from, double to) {
    std::vector<double> found;
    const size_t whole = static_cast<size_t>(chip.frames) * ChipModel::kFrame, first = whole - chip.left.size();
    const int window = 240;         // 5 ms
    double last = -1;
    for (size_t i = static_cast<size_t>(from * 48000); i + window < std::min(whole, static_cast<size_t>(to * 48000)); i += 48) {
        double a = 0, b = 0;
        if (i < first) continue;
        for (int k = 0; k < window; ++k) {
            const double w = 2 * M_PI * 1000 * k / 48000, x = chip.left[i - first + static_cast<size_t>(k)];
            a += x * std::cos(w), b += x * std::sin(w);
        }
        const double loud = 2 * std::sqrt(a * a + b * b) / window, at = static_cast<double>(i + window / 2) / 48000;
        if (loud < 0.1) continue;
        if (at - last > 0.3) found.push_back(at);
        last = at;
    }
    return found;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    const std::string out = argc > 3 && !strncmp(argv[3], "out=", 4) ? argv[3] + 4 : "";
    std::vector<Part> parts = {
        {"a movie", 11.9, {"over after picture 199: dropped=2 held=0 waits=0 bad=0 bad_sound=0"}, kEndingB, "/MovieData/EndingB.thp", big(200)},
        {"a graphics chip that is 8 times as slow", 9.9, {"over after picture 139: dropped=2 held=0 waits=0 bad=0 bad_sound=0"}, kEndingB,
         "/MovieData/EndingB.thp", big(140), 8},
        {"the drive says nothing any more", 18.1, {"the drive says nothing for 10 s", "waits=1 bad=0"}, kEndingB, "/MovieData/EndingB.thp", big(200), 1, 2.5, 13},
        {"60 pictures a second, some damaged, with subtitles and rumble", 14.6, {"over after picture 55", "logged once"}, kEndingB, "/MovieData/EndingB.thp",
         little(560, 59.94f)},
        {"a file that isn't a movie", 0.1, {"it isn't a movie"}, kEndingA, "/MovieData/EndingA.thp", make_thp::Bytes(96, 0x55)},
        {"a white wipe before the end", 9.2, {"over after picture 209"}, kEpilogueA, "/MovieData/EpilogueA.thp", little(210, 29.97f)},
        // Skipped with Start (U10). What a movie leaves behind is only certain after the next one, so none of them is the last
        {"skipped while it opens, from a slow drive", 5.5, {}, kEndingB, "/MovieData/EndingB.thp", big(60), 1, -1, 0, -1, kOpening},
        {"Start held, while the drive says nothing", 7.1, {"over after picture 5", "[skip] Start was held"}, kEndingB, "/MovieData/EndingB.thp", big(200), 1, 1.5, 4, -1, kNever, 1},
        {"skipped at the first picture", 5.1, {"over after picture "}, kEndingB, "/MovieData/EndingB.thp", big(60), 1, -1, 0, -1, kFirstPicture},
        {"skipped at the last picture", 7.1, {"over after picture 59"}, kEndingB, "/MovieData/EndingB.thp", big(60), 1, -1, 0, -1, kLastPicture},
        {"skipped in the wipe before the end", 3.8, {"over after picture 5"}, kEpilogueA, "/MovieData/EpilogueA.thp", little(210, 29.97f), 1, -1, 0, -1, kInWipe},
        {"skipped with a subtitle on the screen", 13.5, {"over after picture 5"}, kEndingB, "/MovieData/EndingB.thp", little(560, 59.94f), 1, -1, 0, -1, kInSubtitle},
        {"skipped while the drive says nothing", 4.1, {"over after picture 7"}, kFinalBattle, "/MovieData/FinalBattle.thp", little(600, 29.97f), 1, 2, 20, 3.5},
    };

    Console k(argv[1], true);
    std::ifstream file(argv[2], std::ios::binary);
    std::vector<u8>& pack = k.files["GALAXY.GXP"];
    pack.assign(std::istreambuf_iterator<char>(file), {});
    if (pack.empty()) return printf("there's no pack at %s\n", argv[2]), 2;
    the_console = &k;
    k.plug_in_pad();
    plug_in_sound(k);
    const auto seconds = [&k] { return static_cast<double>(k.now) / 1e9; };
    painter::Painter painter(k.memory + 0x80000000u, 64u << 20, std::min(std::max(std::thread::hardware_concurrency(), 1u), 8u));
    Gpu& gpu = *k.gpu;
    const u64 word = gpu.ns_word, draw = gpu.ns_draw, picture = gpu.ns_picture, seek = k.seek_ns;
    painter.drawing = true;
    // The console's graphics chip may not see what is still in the processor's cache. So a picture must be written back between the end of
    // decode() and the draw that shows it.
    bool in_cache = false, decoding = false;
    int decoded = -1;               // the movie's last picture
    u32 pictures_drawn = 0, drawn_too_early = 0, brightness[4] = {};  // of unit 0: place, format, -, is it on
    Cpu::written_back = [&] { in_cache = false; };
    std::set<u32> decode_ends;
    k.observe("gxb::thp::Player::decode(int)", [&](Thread& t) {  // it first waits until the chip is done with the last picture
        decoding = true;
        decoded = static_cast<int>(k.arg(t, 0));
        const u32 back = k.load<u32>(t.cpu.r[ESP]);
        if (!decode_ends.insert(back).second) return;
        k.observe_at(back, [&](Thread&) {  // the program also comes by here when no new picture is due
            if (std::exchange(decoding, false)) in_cache = true;
        });
    });
    gpu.method = [&](u32 at, u32 v) {
        painter.method(at, v, !gpu.library_done);
        if (at >= 0x1B00 && at < 0x1B10) brightness[(at - 0x1B00) / 4] = v;
        if (at != 0x17FC || !v || brightness[1] != 0x00011B29u || !(brightness[3] >> 30 & 1)) return;  // set_textures() in player.cpp
        ++pictures_drawn, drawn_too_early += in_cache;
    };

    int now = -1;                   // the movie that runs
    size_t said = 0, saved = 0;
    bool over = false, press = false, start = false;
    double ready = -1, last_flip = 0;
    const auto part = [&]() -> Part* { return now >= 0 && !over ? &parts[static_cast<size_t>(now)] : nullptr; };
    k.pad_asked = [&] {
        const bool title = ready < 0 && seconds() - std::floor(seconds() / 2) * 2 < 1;  // A and B, let go again and again until the file select
        k.buttons = 0;
        for (int i = 0; i < 8; ++i) k.pressure[i] = i < 2 && title ? 255 : 0;
        if (press) k.pressure[0] = 255;
        if (start) k.buttons |= GXB_PAD_START;
    };
    k.observe("NrvFileSelector::FileSelectorNrvFileSelect::execute(Spine*) const", [&](Thread&) { if (ready < 0) ready = seconds() + 0.5; });
    std::set<u32> subtitles;
    k.observe("MovieSubtitles::appear()", [&](Thread& t) {
        if (Part* const p = part()) p->subtitles.push_back(static_cast<int>(k.load<u32>(t.cpu.r[ECX] + 0x24)));
        subtitles.insert(t.cpu.r[ECX]);
    });
    const u32 player = k.symbol("gxb::thp::player"), due = k.symbol("gxb::skip_due"), reading = k.symbol("gxb::thp::(anonymous namespace)::reading");  // the player's state comes first; 1: it opens, 3: it plays
    u32 simple = 0;  // the game's MoviePlayerSimple
    k.observe("gxb::thp::Player::open(char const*)", [&](Thread&) { decoded = -1; });
    k.observe("MoviePlayerSimple::startMovie(char const*, bool)", [&](Thread& t) { simple = t.cpu.r[ECX]; });
    k.observe("gxb::thp::Player::stop()", [&](Thread&) {
        if (Part* const p = part()) ++p->stops, p->read = k.memory[reading];
    });
    k.observe("MR::permitSE()", [&](Thread&) { if (Part* const p = part()) ++p->ends; });  // MoviePlayingSequence::exeEndWait()
    k.observe("isSkipped(MoviePlayingInfo const*, MovieSubtitles**, MovieSubtitles**)", [&](Thread&) {
        Part* const p = part();
        if (!p || p->when == kNever || p->skipped) return;
        const bool plays = k.load<u32>(player) == 3 && decoded >= 0;
        const int last = static_cast<int>(make_thp::get32(p->data, 20)) - 1;
        const bool now_is_it = p->when == kOpening ? seconds() - p->from > 4.4 : p->when == kFirstPicture ? plays : p->when == kLastPicture ? plays && decoded == last
            : p->when == kInWipe ? decoded == 50 : p->subtitles.size() == 1;
        if (!now_is_it) return;
        p->skipped = seconds();
        k.memory[due] = 1;
    });
    const auto free_bytes = [&k, &simple] {  // JKRExpHeap: the list of what is free
        u32 bytes = 0;
        for (u32 block = simple ? k.load<u32>(k.load<u32>(simple + 0x3C) + 0x78) : 0; block; block = k.load<u32>(block + 12)) bytes += k.load<u32>(block + 4);
        return bytes;
    };
    const auto voices_on = [] { return static_cast<int>(std::count_if(std::begin(chip.voices), std::end(chip.voices), [](const auto& v) { return v.on; })); };
    k.replace_simple("WPadRumble::vibratePatternIfNotExist(void const*, char const*)", [&](Thread& t) {  // the pack's names are none that the game knows
        if (Part* const p = part()) p->rumble.push_back(k.string(k.arg(t, 1)));
        return 1u;
    }, 2);
    k.replace_simple("MR::isAlreadyVisitedStage(char const*)", [](Thread&) { return 1u; });  // or no movie can be skipped

    const auto begin = [&](Script& s, Part& p) {
        const u32 info = s.room(0x3C), entry = s.call("DVDConvertPathToEntrynum", {s.string(p.path)});
        if (!s.call("DVDFastOpen", {entry, info})) throw Stopped(std::string("the pack has no ") + p.path);
        const u32 sector = k.load<u32>(info + 0x30), bytes = k.load<u32>(info + 0x34);
        if (bytes < p.data.size()) throw Stopped(text("%s has %u bytes, %zu are needed", p.path, bytes, p.data.size()));
        std::copy(p.data.begin(), p.data.end(), pack.begin() + 4096 + sector * 2048);
        gpu.ns_word = word * p.slow, gpu.ns_draw = draw * p.slow, gpu.ns_picture = picture * p.slow;
        const u32 table = k.symbol("(anonymous namespace)::sSubtitlesInfo") + kEndingB * 64;
        if (k.string(k.load<u32>(table)) != "/MovieData/EndingB.thp") throw Stopped("the table of subtitles is another");
        for (u32 i = 0; i < 2; ++i) k.store<u32>(table + 8 + i * 12, 500 + i);  // sooner, and in one picture of the screen
        p.from = last_flip = seconds(), p.voices[0] = voices_on();
        s.call("MR::startMovie(int)", {static_cast<u32>(p.type)});
    };

    // A cdecl function of the game's, with at most one argument, with something before it. Only for one that a single thread calls.
    const auto before = [&k](const char* name, std::function<void(Script&)> what) {
        const u32 at = k.symbol(name);
        const u8 original = k.memory[at];
        k.replace(name, [&k, at, original, what](Script& s) {
            what(s);
            const u8 trap = std::exchange(k.memory[at], original);
            const u32 result = s.call(at, {s.arg(0)});
            k.memory[at] = trap;
            return result;
        });
    };
    // Where GameScene makes MoviePlayingSequenceHolder when a story needs one
    const u32 create = k.symbol("MR::createSceneObj(int)");
    before("MR::createSceneObj(int)", [&k, create, original = k.memory[create], done = false](Script& s) mutable {
        if (done || s.arg(0) != 0x74) return;
        done = true;
        const u8 trap = std::exchange(k.memory[create], original);
        s.call(create, {0x78});
        k.memory[create] = trap;
    });
    // Between two pictures
    before("gxb_frame_steps", [&](Script& s) {
        if (ready < 0 || seconds() < ready || over) return;
        if (now >= 0) {
            if (s.call("MR::isMoviePlayingOnSequence()") & 0xFF) return;
            Part& p = parts[static_cast<size_t>(now)];
            p.to = seconds(), p.free = free_bytes(), p.voices[1] = voices_on();
            p.kept = simple && k.load<u32>(k.load<u32>(simple + 0x38) + 0x10);  // Movie::mBuffer
            if (p.when != kNever || p.start >= 0) for (u32 at : subtitles) check(k.memory[at + 0x1C], text("%s: a subtitle stays on the screen", p.name));  // LayoutActorFlag::mIsDead
        }
        if (now + 1 == static_cast<int>(parts.size())) over = true;
        else begin(s, parts[static_cast<size_t>(++now)]);
    });

    gxb::core::HangCheck watchdog;
    double looked = 0;
    gpu.flipped = [&](u32 surface) {
        for (; said < k.log.size(); ++said) if (Part* const p = part()) p->log.push_back(k.log[said]);
        Part* const p = part();
        if (!p) return;
        const Screen screen{k.memory + 0x80000000u + surface};
        p->longest = std::max(p->longest, seconds() - last_flip), last_flip = seconds();
        if (k.load<u32>(player) == 3) {
            if (!p->first) p->first = seconds();
            p->shown.push_back({seconds(), screen.number()});
        } else if (p->first && !p->gone) {
            p->gone = seconds();
        }
        const double since = p->first ? seconds() - p->first : -1;
        k.seek_ns = p->silent_from >= 0 && since >= p->silent_from && since < p->silent_from + p->silent_for ? static_cast<u64>((p->silent_from + p->silent_for - since) * 1e9) : seek;
        if (p->when == kOpening) k.seek_ns = 2000000000;  // the next movie begins while this one's first read is under way
        press = p->press >= 0 && since >= p->press;
        start = p->start >= 0 && since >= p->start && since < p->start + 2;
        if (!out.empty() && p->shown.size() % 90 == 75) {
            std::ofstream image(out + "/" + std::to_string(++saved) + ".ppm", std::ios::binary);
            image << "P6 640 480 255\n";
            for (int i = 0; i < 640 * 480; ++i) for (int c = 2; c >= 0; --c) image.put(static_cast<char>(screen.pixels[i * 4 + c]));
        }
        if (!p->numbers || p->shown.size() != 125) return;
        for (int i = 0; i < 4; ++i) {
            const u8* const is = screen.at(128 + 48 + i * 96, 240);
            const double y = kBars[i][0], u = kBars[i][1] - 128, v = kBars[i][2] - 128;
            const double should[3] = {y + 1.772 * u, y - 0.344 * u - 0.714 * v, y + 1.402 * v};
            for (int c = 0; c < 3; ++c) check(std::fabs(is[c] - should[c]) < 8, text("%s: bar %d has %d instead of %.0f in color %d", p->name, i, is[c], should[c], 2 - c));
        }
    };
    gpu.blank = [&] {
        if (seconds() - looked < 1) return;
        looked = seconds();
        const auto result = watchdog.step(k.now, gpu.flips, 0, !part());
        if (result != watchdog.kFine) throw Stopped("the watchdog reports a hang\n" + k.all_threads());
    };

    std::string failed;
    try {
        k.power_on();
        k.run([&] { 
            const Part& last = parts.back();  // the game would go on to a stage that isn't in the pack
            return over || (last.first && seconds() > last.first + last.press + 0.6);
        });
    } catch (const std::exception& e) {
        failed = e.what();
    }
    if (!out.empty()) {
        std::ofstream sound(out + "/sound.raw", std::ios::binary);
        const size_t whole = static_cast<size_t>(chip.frames) * ChipModel::kFrame;
        printf("sound.raw: floats at 48,000 Hz from %.3f s on\n", static_cast<double>(whole - chip.left.size()) / 48000);
        sound.write(reinterpret_cast<const char*>(chip.left.data()), static_cast<std::streamsize>(chip.left.size() * 4));
    }
    if (!failed.empty()) {
        for (size_t i = k.log.size() > 20 ? k.log.size() - 20 : 0; i < k.log.size(); ++i) printf("  %s\n", k.log[i].c_str());
        printf("FAILED: %.3f s: %s\n", seconds(), failed.c_str()), fflush(stdout);
        _exit(1);
    }
    printf("%u of %u draws of a picture came while it was still in the processor's cache\n", drawn_too_early, pictures_drawn);
    check(pictures_drawn > 100 && !drawn_too_early, "the graphics chip draws pictures that the processor hasn't written back");
    for (const auto& [words, times] : painter.notes) check(false, words + text(" (%u times)", times));
    if (!parts.back().to) parts.back().to = seconds();
    for (const Part& p : parts) {
        printf("%s: %.1f s, %zu pictures, at most %.0f ms without one\n", p.name, p.to - p.from, p.shown.size(), p.longest * 1000);
        std::string log;
        for (const std::string& line : p.log) if (line.starts_with("[movie]") || line.starts_with("[skip]")) log += "    " + line + "\n";
        printf("%s", log.c_str());
        check(std::fabs(p.to - p.from - p.takes) < 0.3, text("that should take %.1f s", p.takes));
        check(p.longest < 0.06, "the game stood still");
        for (const char* words : p.says) check(log.find(words) != log.npos, text("the log doesn't say '%s'", words));
        if (p.type == kEndingB && !p.numbers && p.when == kNever) {
            check(p.subtitles == std::vector<int>{134, 275}, text("%zu subtitles came, not each once", p.subtitles.size()));
            check(p.rumble == std::vector<std::string>{"Weak", "Middle", "Strong"}, text("it rumbled %zu times, not each once", p.rumble.size()));
        }
        if (&p != &parts.back()) {
            check(p.stops == 1 && p.ends == 1, text("the movie was stopped %d times, and what follows it came %d times", p.stops, p.ends));
            check(p.voices[1] == p.voices[0], text("%d voices of the sound chip are on, %d before it", p.voices[1], p.voices[0]));
            check(p.kept || p.free == parts[0].free, text("%u bytes of the movies' memory are free, not %u", p.free, parts[0].free));
            check(!p.kept || p.read, "its memory isn't given back");
        }
        if (p.when != kNever) check(p.skipped && (p.when == kOpening ? !p.first : p.gone && p.gone - p.skipped < 0.1), text("it ended %.2f s after it was skipped", p.gone - p.skipped));
        if (p.start >= 0) check(p.gone && std::fabs(p.gone - p.first - p.start - 1) < 0.1, text("it ended %.2f s after Start went down", p.gone - p.first - p.start));
        if (p.press >= 0) check(p.gone && p.gone - p.first - p.press < 0.1, text("it was gone %.2f s after the button", p.gone - p.first - p.press));
        if (!p.numbers || p.when != kNever || p.start >= 0) continue;
        double worst = 0;
        int heard = 0;
        for (double b : beeps(p.from, p.to)) {
            size_t i = 0;
            while (i < p.shown.size() && p.shown[i].at <= b) ++i;
            if (!i || i == p.shown.size() || b < p.first + 1.5 || (p.silent_from >= 0 && b > p.first + p.silent_from)) continue;  // before, the wipe is in front of the numbers
            const double middle = (p.shown[i - 1].at + p.shown[i].at) / 2, place = (p.shown[i - 1].number + 0.5) / 29.97 + b - middle, off = place - std::round(place);
            worst = std::fabs(off) > std::fabs(worst) ? off : worst, ++heard;
        }
        printf("    %d beeps, sound and pictures are %+.1f ms apart at worst\n", heard, worst * 1000);
        check(heard >= (p.silent_from < 0 ? 3 : 1) && std::fabs(worst) < 0.03, "sound and pictures aren't together");
    }
    printf(problems ? "%d checks failed\n" : "movies: all ok\n", problems);
    fflush(stdout);
    _exit(problems != 0);
}

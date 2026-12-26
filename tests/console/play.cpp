// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game on the made-up console, with its pictures (card H02). tools/play.py is the front of it.
//
//   play <folder with default.xbe> <GALAXY.GXP> <until> <every> <script> [threads=N] [compare=N] [slow=N]
//
// until, script: see docs/testing.md, "Pictures without a console". every: which pictures to send; 0 for none.
// compare: draw this picture also with tests/nv2a/picture.h, and say how much the two differ.
// slow: a chip that takes N times as long, so that the program has to wait for it.
//
// Standard output is lines of text and pictures:
//   log SECONDS WORDS
//   point SECONDS NAME            the game got there
//   picture NUMBER SECONDS STEPS WORDS DRAWS PIXELS COPIES DRAWN    of every picture, and then, if it is one of those to send:
//   still NUMBER SECONDS          the screen changed while no picture came: the processor drew on it. Always followed by an image
//   image WIDTH HEIGHT            followed by the bytes, R8G8B8 from the top
//   sound RATE FRAMES             followed by 16-bit samples, left and right, from the start on; at the end, if the game opened the chip
//   voices STARTED REFUSED STUCK
//   note COUNT WORDS              something that the model can't draw, or that Direct3D or the driver shouldn't do
//   methods NUMBER                how many different ones there were
//   end SECONDS PICTURES | failed WORDS
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <thread>
#include <utility>

#include <unistd.h>

#include "../audio/on_console.h"
#include "console.h"
#include "pad_script.h"
#include "painter.h"
#include "second.h"

static Console* the_console;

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
};

std::string printable(std::string line) {
    std::replace(line.begin(), line.end(), '\n', '|');
    return line;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 6) return 2;
    unsigned threads = std::min(std::max(std::thread::hardware_concurrency(), 1u), 8u);
    u32 compare = 0, slow = 1;
    for (int i = 6; i < argc; ++i) {
        if (!strncmp(argv[i], "threads=", 8)) threads = static_cast<unsigned>(atoi(argv[i] + 8));
        if (!strncmp(argv[i], "compare=", 8)) compare = static_cast<u32>(atoi(argv[i] + 8));
        if (!strncmp(argv[i], "slow=", 5)) slow = static_cast<u32>(atoi(argv[i] + 5));
    }
    const u32 every = static_cast<u32>(atoi(argv[4]));
    std::map<std::string, double> points;
    const auto reached = [&points](const char* name) {
        const auto found = points.find(name);
        return found == points.end() ? -1.0 : found->second;
    };
    const auto known = [](const char* name) {
        return !*name || std::any_of(std::begin(kPoints), std::end(kPoints), [&](const auto& p) { return !strcmp(p.name, name); });
    };
    pad_script::When until;
    static pad_script::Script<1000> script;
    if (!until.read(argv[3]) || !known(until.point)) return printf("failed --until %s: no such time or place\n", argv[3]), 2;
    std::ifstream words(argv[5], std::ios::binary);
    if (!script.read(std::string{std::istreambuf_iterator<char>(words), {}}.c_str())) return printf("failed line %d of the script can't be understood\n", script.bad), 2;
    for (int i = 0; i < script.count; ++i) {
        if (!known(script.lines[i].when.point)) return printf("failed the script waits for %s, which nobody knows\n", script.lines[i].when.point), 2;
    }

    Console k(argv[1], true);
    // The first part, and those after it beside it: .001, .002 (docs/prep-tool.md, "Files and parts")
    const auto part = [&k](const std::string& path, const std::string& name) {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file) return false;
        std::vector<u8>& data = k.files[name];
        data.resize(static_cast<size_t>(file.tellg()));
        file.seekg(0);
        return static_cast<bool>(file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())));
    };
    const std::string first = argv[2];
    if (!part(first, "GALAXY.GXP")) return printf("failed there's no pack at %s\n", argv[2]), 2;
    for (int i = 1; i < 1000 && first.size() > 4; ++i) {
        char end[8];
        snprintf(end, sizeof end, ".%03d", i);
        if (!part(first.substr(0, first.size() - 4) + end, std::string("GALAXY") + end)) break;
    }
    the_console = &k;
    k.plug_in_pad();
    plug_in_sound(k);
    const auto seconds = [&k] { return static_cast<double>(k.now) / 1e9; };
    for (const auto& p : kPoints) {
        k.observe(p.symbol, [&, name = p.name](Thread&) {
            if (points.emplace(name, seconds()).second) printf("point %.3f %s\n", seconds(), name);
        });
    }
    // The game's own steps since the last picture
    u32 steps = 0;
    std::set<u32> callers;
    k.observe("gxb_frame_steps", [&](Thread& t) {
        const u32 back = k.load<u32>(t.cpu.r[ESP]);
        if (callers.insert(back).second) k.observe_at(back, [&steps](Thread& s) { steps += s.cpu.r[EAX]; });
    });
    k.pad_asked = [&] {
        const pad_script::Pad pad = script.at(seconds(), reached);
        k.buttons = pad.buttons & 0xFFFF;
        for (int i = 0; i < 8; ++i) k.pressure[i] = pad.buttons >> (16 + i) & 1 ? 255 : 0;
        for (int i = 0; i < 4; ++i) k.sticks[i] = static_cast<int16_t>(pad.stick[i / 2][i % 2] * 32767);
    };

    painter::Painter painter(k.memory + 0x80000000u, 64u << 20, threads);
    std::unique_ptr<Second> second;
    if (compare) second = std::make_unique<Second>(k.memory + 0x80000000u);
    Gpu& gpu = *k.gpu;
    gpu.ns_word *= slow, gpu.ns_draw *= slow, gpu.ns_picture *= slow;
    u32 sent = 0;                       // words
    bool copies = false, drawn = true;  // of the picture so far
    size_t said = 0;
    const auto wanted = [&](u32 number) { return (every && number % every == 0) || number == compare; };
    const auto log = [&] {
        for (; said < k.log.size(); ++said) printf("log %s\n", printable(k.log[said]).c_str());
    };
    gpu.work_begins = [&](const Gpu::Work& w) {
        // A picture that nobody asked for still matters where it copies the screen into a texture: later ones may use it. While it
        // isn't pushed to its end, nobody knows yet.
        painter.drawing = wanted(gpu.flips + 1) || w.copies || !w.whole;
        drawn = drawn && painter.drawing, copies = copies || w.copies;
        sent += w.words;
        if (second && gpu.flips + 1 == compare && !second->is_on()) second->begin();
        painter.whole_only = second && second->is_on();
    };
    gpu.method = [&](u32 at, u32 v) {
        painter.method(at, v, !gpu.library_done);
        if (second) second->leave_out(painter.left_out), second->method(at, v, !gpu.library_done);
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
    gpu.blank = [&] {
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
    try {
        k.power_on();
        k.run([&] {
            const double from = until.point[0] ? reached(until.point) : 0;
            return from >= 0 && seconds() >= from + until.seconds;
        });
    } catch (const std::exception& e) {
        code = 1, failed = e.what();
    }
    log();
    for (const auto& [words_of, times] : painter.notes) printf("note %u %s\n", times, words_of.c_str());
    if (gxb_audio_is_open()) {
        const u64 frames = k.now * 48 / 1000000 / ChipModel::kFrame;
        if (frames > chip.frames) chip.run(static_cast<int>(frames - chip.frames));
        const size_t whole = static_cast<size_t>(chip.frames) * ChipModel::kFrame, first = whole - chip.left.size();  // before: not open yet
        std::vector<int16_t> samples(whole * 2);
        const auto sample = [](float x) { return static_cast<int16_t>(std::lround(std::min(std::max(x, -1.0f), 1.0f) * 32767)); };
        for (size_t i = 0; i < chip.left.size(); ++i) {
            samples[(first + i) * 2] = sample(chip.left[i]), samples[(first + i) * 2 + 1] = sample(chip.right[i]);
        }
        printf("sound 48000 %zu\n", whole);
        fwrite(samples.data(), 2, samples.size(), stdout);
        GxbAudioStats stats;
        gxb_audio_stats(&stats);
        printf("voices %u %u %u\n", stats.started, stats.refused, stats.stuck);
    }
    printf("methods %zu\n", painter.methods.size());
    if (code) printf("failed %.3f s: %s\n", seconds(), printable(failed).c_str());
    else printf("end %.3f %u\n", seconds(), gpu.flips);
    fflush(stdout);
    _exit(code);  // threads of scripts may still wait
}

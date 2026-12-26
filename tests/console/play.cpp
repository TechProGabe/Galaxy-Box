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
//   image WIDTH HEIGHT            followed by the bytes, R8G8B8 from the top
//   note COUNT WORDS              something that the model can't draw, or that Direct3D or the driver shouldn't do
//   methods NUMBER                how many different ones there were
//   end SECONDS PICTURES | failed WORDS
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <thread>

#include <unistd.h>

#include "../nv2a/picture.h"
#include "console.h"
#include "pad_script.h"
#include "painter.h"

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

// Both draw the same picture, from the same memory.
class Second {
  public:
    explicit Second(Console& k) : k_(k), chip_(1024, 4096), memory_(64u << 20) {
        chip_.check_twice = false;
        chip_.m.regions = {{0, memory_.data(), 64u << 20}};
        chip_.m.on_draw = [this](const rec::Nv& nv, const rec::DrawCall& d) { if (on) screen_.draw(chip_, nv, d); };
        chip_.on_immediate = [this](chip::Chip& c) { if (on) screen_.quad(c); };
        chip_.m.on_clear = [this](const rec::Nv& nv) { if (on) screen_.clear(chip_, nv); };
    }
    bool on = false;
    void begin() {
        memcpy(memory_.data(), k_.memory + 0x80000000u, memory_.size());
        on = true;
    }
    void method(u32 at, u32 v, bool library) {
        if (!library || (at >= 0x0B00 && at < 0x0C00) || at == 0x1E9C || at == 0x1EA4 || at == 0x1EA0) return chip_.method(at, v);
        chip_.own[at / 4] = chip_.m.nv.reg[at / 4] = v;
        chip_.m.nv.set[at / 4] = true;
    }
    void end(u32 surface) {
        on = false;
        u32 differ = 0, most = 0;
        for (u32 i = 0; i < 640 * 480 * 4; ++i) {
            if (i % 4 == 3) continue;  // nobody sees the alpha
            const u32 a = memory_[surface + i], b = k_.memory[0x80000000u + surface + i], d = a > b ? a - b : b - a;
            differ += d > 2, most = std::max(most, d);
        }
        printf("compare %u of 921600 bytes differ by more than 2, the most by %u\n", differ, most);
    }

  private:
    Console& k_;
    chip::Chip chip_;
    picture::Screen screen_;
    std::vector<u8> memory_;
};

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
    k.plug_in_pad();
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
    if (compare) second = std::make_unique<Second>(k);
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
        if (second && gpu.flips + 1 == compare && !second->on) second->begin();
    };
    gpu.method = [&](u32 at, u32 v) {
        painter.method(at, v, !gpu.library_done);
        if (second) second->method(at, v, !gpu.library_done);
    };
    gpu.flipped = [&](u32 surface) {
        log();
        printf("picture %u %.3f %u %u %u %llu %d %d\n", gpu.flips, seconds(), steps, sent, painter.draws, static_cast<unsigned long long>(painter.pixels),
               copies, drawn);
        steps = sent = painter.draws = 0, painter.pixels = 0, copies = false, drawn = true;
        if (second && second->on) second->end(surface);
        if (!wanted(gpu.flips) || gpu.flips == compare) return;
        const u32 width = 640, height = 480;
        std::vector<u8> image(width * height * 3);
        const u8* from = k.memory + 0x80000000u + surface;
        for (size_t i = 0; i < width * height; ++i, from += 4) image[i * 3] = from[2], image[i * 3 + 1] = from[1], image[i * 3 + 2] = from[0];
        printf("image %u %u\n", width, height);
        fwrite(image.data(), 1, image.size(), stdout);
        fflush(stdout);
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
    for (const std::string& fault : k.faults) printf("note 1 %s\n", fault.c_str());
    printf("methods %zu\n", painter.methods.size());
    if (code) printf("failed %.3f s: %s\n", seconds(), printable(failed).c_str());
    else printf("end %.3f %u\n", seconds(), gpu.flips);
    fflush(stdout);
    _exit(code);  // threads of scripts may still wait
}

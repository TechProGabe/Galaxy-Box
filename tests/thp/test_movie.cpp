// SPDX-License-Identifier: GPL-3.0-or-later
//
// Made-up movies through src/sdk/thp/ with the models of the sound chip and of the drive from tests/audio: do sound and pictures belong
// together, and does it end well whatever happens? The game's loop is a few lines here: a picture, then the steps that were due.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "gxb/audio_core.h"
#include "../audio/bridge.h"
#include "../audio/chip.h"
#include "../audio/drive.h"
#include "gxb/game_audio.h"
#include "make_thp.h"
#include "sdk/ax/aram.h"
#include "sdk/gx/backend.h"
#include "sdk/thp/player.h"
#include "sdk/thp/sound.h"

using gxb::thp::player;
using gxb::thp::State;
using make_thp::Bytes;
using make_thp::Plan;

// --- the console ----------------------------------------------------------------------------------------------------------------------

unsigned long long test_now;
unsigned test_look_ns;
const TestFile* test_files;
int test_file_count;
float gxbMasterLevel = 3.6f;
GxbVolumes gxbVolumes = {1, 1, 1};

static int failures;
static std::vector<std::string> lines;
#define CHECK(ok, ...)                                                               \
    do {                                                                             \
        if (!(ok)) ++failures, printf("%s:%d: %s: ", __FILE__, __LINE__, #ok), printf(__VA_ARGS__), printf("\n"); \
    } while (0)

static std::vector<unsigned char> aram(GXB_ARAM_RESERVED);
void gxbAramWrite(unsigned at, const void* from, unsigned bytes) { memcpy(aram.data() + at, from, bytes); }
void gxbAramRead(unsigned at, void* to, unsigned bytes) { memcpy(to, aram.data() + at, bytes); }
void gxbAramClear(unsigned at, unsigned bytes) { memset(aram.data() + at, 0, bytes); }

static int interrupts_off;
static double crystal = 1.0, chip_ahead, chip_start;
static unsigned long long next_round;
static bool audio_thread = true, chip_stands;
constexpr double kStep = 1001.0 / 60000, kRound = 80.0 / 32028.47;

static void pass(double seconds) {
    const unsigned long long end = test_now + static_cast<unsigned long long>(seconds * 1e9);
    while (next_round <= end) {
        test_now = std::max(test_now, next_round);
        next_round += static_cast<unsigned long long>(kRound * 1e9);
        drive.run(static_cast<double>(test_now) / 1e6);
        if (audio_thread) gxb_audio_work(), gxb::thp::poll(), gxb::thp::sound_round();
        chip_ahead += kRound * crystal * 48000.0 / ChipModel::kFrame;
        const int frames = static_cast<int>(chip_ahead);
        chip_ahead -= frames;
        if (!chip_stands) chip.run(frames);
    }
    test_now = std::max(test_now, end);
}

extern "C" {
uint64_t gxb_time_ns(void) { return test_now; }
void gxb_log(const char* format, ...) {
    char text[400];
    va_list values;
    va_start(values, format);
    vsnprintf(text, sizeof text, format, values);
    va_end(values);
    lines.push_back(text);
}
int OSDisableInterrupts(void) { return !interrupts_off++; }
int OSRestoreInterrupts(int on) {
    CHECK(interrupts_off == 1 && on, "interrupts nested %d", interrupts_off);
    return --interrupts_off;
}
void gxb_frame_rest(void) {
    CHECK(!interrupts_off, "sleeps with interrupts off");
    pass(0.0005);
}
static TestFile file;
int gxb_pack_find(const char* path, GxbPackFile* found) {
    if (!file.name || strcmp(path, file.name)) return 0;
    *found = GxbPackFile();
    found->sector = 0, found->size = file.bytes;
    return 1;
}
}

// The graphics chip: how long a picture takes, and whether anybody writes where it reads
static double chip_ms = 1.0;
static unsigned long long drawn_until;
static bool torn;
static unsigned let_go;
static bool in_cache;  // where the chip doesn't see it
extern "C" void DCStoreRange(void*, unsigned long) { torn |= drawn_until > test_now, in_cache = true; }
extern "C" void gxb_gpu_let_go(const void*, long) {
    while (drawn_until > test_now) gxb_frame_rest();
    ++let_go;
}
namespace gxb::gx {
LetGo gx_let_go(const void*, uint32_t, uint32_t, uint32_t* fence) { return *fence = 1, drawn_until > test_now ? LET_GO_WAIT : LET_GO_FREE; }
bool gx_passed(uint32_t) { return drawn_until <= test_now; }
void gx_data_written() { in_cache = false; }
}  // namespace gxb::gx

// --- the game ----------------------------------------------------------------------------------------------------------------------------

// Scene loads: one after another without a pause, all over the disk
struct Loads {
    struct One { GxbPackRead read = {}; std::vector<uint8_t> to; Loads* all = nullptr; };
    std::vector<std::unique_ptr<One>> ones;
    std::mt19937 random{5};
    bool on = true;
    double bytes = 0;
    Loads(int count, uint32_t size) {
        for (int i = 0; i < count; ++i) {
            ones.push_back(std::make_unique<One>());
            One& one = *ones.back();
            one.to.resize(size), one.all = this, one.read.user = &one;
            one.read.done = [](GxbPackRead* read) {
                One& o = *static_cast<One*>(read->user);
                o.all->bytes += read->size;
                if (o.all->on) o.all->next(o);
            };
            next(one);
        }
    }
    void next(One& one) {
        one.read.sector = TEST_FILE_SECTORS / 2 + random() % 0x7000;
        one.read.to = one.to.data(), one.read.size = static_cast<unsigned>(one.to.size()), one.read.priority = GXB_PACK_LOAD;
        drive.submit(&one.read);
    }
    ~Loads() {
        on = false;
        for (auto& one : ones) while (one->read.state == GXB_PACK_WAITING) pass(0.001);
    }
};

struct Shown { double at; int frame, number; };
struct Game {
    Bytes data;
    std::unique_ptr<unsigned char[]> memory;
    std::vector<Shown> shown;       // when each picture came on the screen
    double due = 0;                 // steps
    double decode_ms = 8;
    std::vector<double> late = {0}; // what the pictures take longer than they should, one after the other
    size_t loops = 0;
    int width = 0;
    double begun = 0;

    static double now() { return static_cast<double>(test_now) / 1e9; }

    explicit Game(Bytes b, int w = 256) : data(std::move(b)), width(w) {
        file = {"/MovieData/Made.thp", data.data(), static_cast<unsigned>(data.size())};
        test_files = &file, test_file_count = 1;
        shown.clear(), lines.clear();
        torn = false;
        begun = now();
        CHECK(player.open("/MovieData/Made.thp"), "it didn't open");
    }
    ~Game() { stop(); }
    void stop() {
        const unsigned long long before = test_now;
        player.stop();
        CHECK(test_now - before < 50000000ull, "stop() took %.1f ms", static_cast<double>(test_now - before) / 1e6);
        while (player.reads()) pass(0.001);
        memory.reset();             // the address sanitizer sees who still reads there
        CHECK(!torn, "a picture was written while the chip read it");
    }
    bool over() const { return player.state == State::kGone; }
    // One picture and its steps
    void loop() {
        const double from = now(), extra = late[loops++ % late.size()];
        int frame = -1, number = -1;
        if (player.state == State::kPlaying) {
            const int next = player.due(test_now, 2 * static_cast<float>(kStep));
            if (next >= 0) {
                player.decode(next);
                CHECK(!in_cache, "a picture is drawn while some of it is still in the processor's cache");
                pass(decode_ms / 1000);
            }
            if (player.picture() >= 0) {
                frame = player.picture();
                number = make_thp::number_of(reinterpret_cast<const unsigned char*>(player.textures()) - pixels(), (width + 63) & ~63);
                drawn_until = test_now + static_cast<unsigned long long>(chip_ms * 1e6);
            }
        }
        due += (2 * kStep + extra) / kStep;
        for (int n = 0; due >= 1; due -= 1) {
            if (++n > 4) {          // as the game's pacing: more is given up
                due = 0;
                break;
            }
            player.step(test_now);
            if (player.state == State::kOpen) {
                memory.reset(new unsigned char[player.memory() + 32]);
                player.begin(memory.get() + (-reinterpret_cast<uintptr_t>(memory.get()) & 31));
            }
        }
        const double rest = from + 2 * kStep + extra - now();
        if (rest > 0) pass(rest);
        if (frame >= 0) shown.push_back({now(), frame, number});
    }
    static size_t pixels() {
        const auto& i = player.info();
        const auto up = [](int n) { return static_cast<size_t>((n + 63) & ~63); };
        return up(i.width) * static_cast<size_t>(i.height) + up(i.width / 2) * static_cast<size_t>(i.height);
    }
    double run(double most) {       // seconds that it took
        const double from = now();
        while (!over() && now() - from < most) loop();
        return now() - from;
    }
};

constexpr double kBeep = 0.06;      // seconds, at each whole second
int beep(int sample, int, int hertz) {
    const int at = sample % hertz;
    return at < hertz * kBeep ? static_cast<int>(9000 * sin(at * 2 * M_PI * 1000 / hertz)) : 0;
}
Plan small(int frames, float rate = 29.97f, int hertz = 32000) {
    Plan p;
    p.w = 256, p.h = 16, p.frames = frames, p.rate = rate, p.hertz = hertz;
    p.picture = [](int n) { return make_thp::scene(256, 16, n, 0); };
    p.sound = [hertz](int sample, int side) { return beep(sample, side, hertz); };
    return p;
}

void console() {
    if (player.state != State::kNone) player.stop();
    while (player.reads()) pass(0.001);
    audio_thread = true, chip_stands = chip_broken = false, crystal = 1.0;
    pass(0.1);                      // the voices of the last test end
    drive.reset();
    gxb_audio_close();
    gxb_audio_open(aram.data(), static_cast<unsigned>(aram.size()));
    gxb_audio_master(static_cast<unsigned short>(gxbMasterLevel * 4096));
    chip.keep = true;
    chip_start = static_cast<double>(test_now) / 1e9;
    chip_ms = 1.0;
    gxb::thp::sound.volume = 1.0f, gxb::thp::sound.mono = false;
}

// Seconds between a beep and the picture that belongs to it. Positive: the picture is early.
struct Match { double worst = 0, first = 0, last = 0; int beeps = 0; };
Match match(const Game& g, double rate, double after = 0) {
    Match m;
    size_t quiet = 48000;
    for (size_t i = 0; i < chip.left.size(); ++i) {
        if (fabs(chip.left[i]) < 0.02) {
            ++quiet;
            continue;
        }
        if (quiet < 48000 / 3) {
            quiet = 0;
            continue;
        }
        quiet = 0;
        const double heard = chip_start + static_cast<double>(i) / 48000 / crystal;
        const auto next = std::upper_bound(g.shown.begin(), g.shown.end(), heard, [](double t, const Shown& s) { return t < s.at; });
        if (next == g.shown.begin() || next == g.shown.end() || heard - g.begun < after) continue;
        const Shown& s = *std::prev(next);
        // The middle of the time that the picture stands, against the middle of its time in the movie
        const double place = (s.frame + 0.5) / rate + heard - (s.at + next->at) / 2, off = place - round(place);
        if (getenv("TALK")) printf("    beep at %.3f: frame %d, %.1f ms\n", heard - g.begun, s.frame, off * 1000);
        if (!m.beeps++) m.first = off;
        m.last = off;
        if (fabs(off) > fabs(m.worst)) m.worst = off;
    }
    return m;
}
void in_sync(const Game& g, const char* what, double rate, int beeps, double most = 0.045, double after = 0) {
    const Match m = match(g, rate, after);
    printf("  %-44s %3d beeps, off by %+5.1f ms at first, %+5.1f at the end, %+5.1f at worst; dropped %u, held %u, waits %u\n", what, m.beeps, m.first * 1000,
           m.last * 1000, m.worst * 1000, player.movie.counts.dropped, player.movie.counts.held, player.movie.counts.waits);
    CHECK(m.beeps >= beeps, "%s: only %d of %d beeps were heard", what, m.beeps, beeps);
    CHECK(fabs(m.worst) <= most, "%s: %.1f ms apart", what, m.worst * 1000);
    int wrong = 0, back = 0;
    for (size_t i = 0; i < g.shown.size(); ++i) wrong += g.shown[i].number != g.shown[i].frame, back += i && g.shown[i].frame < g.shown[i - 1].frame;
    CHECK(!wrong && !back, "%s: %d pictures were others than they should be, %d went back", what, wrong, back);
}
int logged(const char* part) { return static_cast<int>(std::count_if(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != l.npos; })); }

// --- the tests ------------------------------------------------------------------------------------------------------------------------------

void plays() {
    const struct { const char* name; float rate; int hertz, channels, frames; double crystal, decode; } kinds[] = {
        {"29.97, 32,000 Hz", 29.97f, 32000, 2, 900, 1, 8},     {"59.94, 32,000 Hz: every second one", 59.94f, 32000, 2, 1200, 1, 8},
        {"29.97, 48,000 Hz, mono", 29.97f, 48000, 1, 600, 1, 8}, {"24, 22,050 Hz", 24, 22050, 2, 480, 1, 8},
        {"a chip whose crystal is 0.05 % fast", 29.97f, 32000, 2, 1800, 1.0005, 8}, {"decoding takes 28 ms", 29.97f, 32000, 2, 600, 1, 28}};
    for (const auto& k : kinds) {
        console();
        crystal = k.crystal;
        Plan p = small(k.frames, k.rate, k.hertz);
        p.channels = k.channels;
        Game g(movie(p));
        g.decode_ms = k.decode;
        const double took = g.run(1000), length = k.frames / static_cast<double>(k.rate);
        in_sync(g, k.name, k.rate, static_cast<int>(length) - 1);
        CHECK(fabs(took - length) < 0.35, "%s: it took %.2f s, not %.2f", k.name, took, length);
        CHECK(g.shown.back().frame >= k.frames - 1 - (k.rate > 30), "%s: the last picture is %d of %d", k.name, g.shown.back().frame, k.frames);
        if (k.rate < 30) CHECK(player.movie.counts.dropped + player.movie.counts.held < 6, "%s: %u dropped, %u held", k.name, player.movie.counts.dropped, player.movie.counts.held);
        CHECK(chip.waits == 0 && !player.movie.counts.bad_sound, "%u waits for the sound chip, %u frames without sound", chip.waits, player.movie.counts.bad_sound);
    }
    CHECK(!logged("damaged"), "a good movie is called damaged");
}

void five_minutes() {
    console();
    crystal = 1.0001;
    Game g(movie(small(8992)));
    g.run(1000);
    in_sync(g, "five minutes", 29.97, 298, 0.04);
    CHECK(gxb::thp::sound_restarts() == 0, "the ring and the chip lost each other %u times", gxb::thp::sound_restarts());
}

void late() {
    console();
    Game g(movie(small(1800)));
    std::mt19937 random(3);
    g.late.clear();
    for (int i = 0; i < 997; ++i) {
        const unsigned dice = random();
        g.late.push_back(dice % 4 ? 0 : dice / 4 % 60 / 1000.0);  // a quarter of the pictures take up to 60 ms more
    }
    g.run(1000);
    // Nobody can know beforehand that a picture will be late, so it is, and stands twice as long.
    in_sync(g, "a quarter of the pictures late by up to 60 ms", 29.97, 58, 0.12);
    CHECK(player.movie.counts.dropped > 100, "nothing was dropped");
}

void slow_drive() {
    console();
    drive.worst = true;
    {
        Game g(movie(small(900)));
        g.run(1000);
        in_sync(g, "a drive that needs 37 ms for each read", 29.97, 28, 0.06);
        CHECK(player.movie.counts.waits && player.movie.counts.waits < 8, "that is more than a frame has: %u waits", player.movie.counts.waits);
    }
    console();
    {
        Loads loads(2, 1 << 20);    // the drive has more to do than it can, and streams only go first
        Game g(movie(small(900)));
        g.run(1000);
        in_sync(g, "scenes are loaded all the time", 29.97, 28);
        CHECK(!player.movie.counts.waits, "it stood still");
        printf("    %.1f MB/s for the loads\n", loads.bytes / 30e6);
    }
    console();
    {
        Game g(movie(small(900)));
        g.run(3);
        drive.stopped_until = static_cast<double>(test_now) / 1e6 + 5000;
        g.run(1);
        g.stop();                    // it checks that this doesn't wait; player.cpp still reads into the old memory
    }
    console();
    {
        const Bytes data = movie(small(60));
        Game g(data);
        g.run(1);
        drive.stopped_until = static_cast<double>(test_now) / 1e6 + 3000;
        g.run(0.5);
        player.stop();
        CHECK(player.reads(), "nothing is under way");
        const auto old = std::move(g.memory);
        g.shown.clear();
        CHECK(player.open("/MovieData/Made.thp") && player.state == State::kOpening, "the next one doesn't open");
        const double took = g.run(100);
        CHECK(took > 4 && took < 5.2 && g.shown.back().frame >= 58, "the next one: %.2f s, up to %d", took, g.shown.back().frame);
    }
    console();
    {
        Game g(movie(small(900)));
        g.run(6);
        drive.stopped_until = static_cast<double>(test_now) / 1e6 + 4000;
        const size_t before = g.shown.size();
        g.run(5);
        CHECK(g.shown.size() - before > 140, "only %zu pictures while the drive stood still", g.shown.size() - before);
        CHECK(player.movie.counts.waits == 1, "%u waits", player.movie.counts.waits);
        const double took = g.run(1000) + 11;
        in_sync(g, "a drive that says nothing for 4 s", 29.97, 28);
        CHECK(took > 32 && took < 34.2, "it took %.1f s", took);
    }
    console();
    {
        Game g(movie(small(900)));
        g.run(3);
        drive.stopped_until = static_cast<double>(test_now) / 1e6 + 30000;
        const double took = g.run(1000);
        CHECK(took > 9.9 && took < 11.2 && logged("the drive says nothing for 10 s") == 1, "a drive that is gone: it took %.1f s", took);
        drive.stopped_until = static_cast<double>(test_now) / 1e6 + 500;
    }
    console();
    {
        drive.stopped_until = static_cast<double>(test_now) / 1e6 + 11000;
        Game g(movie(small(30)));
        const double took = g.run(1000);
        CHECK(took > 9.9 && took < 10.2 && logged("the drive says nothing"), "a drive that is gone from the start: %.1f s", took);
    }
    console();
    {
        make_thp::Layout at;
        const Bytes data = movie(small(300), &at);
        drive.bad_from = at.at[150] / 2048, drive.bad_to = drive.bad_from + 1;
        Game g(data);
        const double took = g.run(1000);
        const int last = g.shown.back().frame;
        CHECK(took < 6 && last > 130 && last < 151 && logged("damaged from here on"), "a sector that can't be read: %.1f s, up to %d", took, last);
    }
    printf("  drives: slow, silent, gone, with a bad sector\n");
}

void pause() {
    console();
    Game g(movie(small(900)));
    g.run(5.3);
    const size_t from = chip.left.size();
    const int before = player.picture();
    pass(3.0);  // no pictures and no steps
    const size_t quiet = from + 48000 / 3;
    double loud = 0;
    for (size_t i = quiet; i < chip.left.size(); ++i) loud = std::max(loud, fabs(static_cast<double>(chip.left[i])));
    CHECK(loud < 1e-3, "the sound goes on without the game: %f", loud);
    g.loop(), g.loop();
    CHECK(player.picture() - before < 14, "it went from picture %d to %d", before, player.picture());
    g.run(1000);
    in_sync(g, "after a pause of 3 s", 29.97, 27, 0.05);
}

// Skipping, in every state, with everything that can be under way
void skip() {
    const Bytes data = movie(small(120));
    std::mt19937 random(11);
    int states[5] = {};
    for (int i = 0; i < 400; ++i) {
        console();
        chip.keep = false;
        if (i & 1) drive.worst = true;
        if (i % 7 == 0) drive.stopped_until = static_cast<double>(test_now) / 1e6 + 300;
        chip_ms = i % 5 == 0 ? 20 : 1;
        Game g(data);
        pass(random() % 1000 / 1e5);
        for (int n = static_cast<int>(random() % (i % 3 ? 24 : 140)); n > 0; --n) g.loop();
        pass(random() % 1000 / 1e5);
        ++states[static_cast<int>(player.state)];
        g.stop();
        CHECK(player.state == State::kNone, "it isn't over");
        pass(random() % 3 / 100.0);  // sometimes at once
    }
    int busy = 0;
    pass(0.2);
    for (int i = 0; i < GXB_AUDIO_VOICES; ++i) busy += chip.voices[i].on;
    CHECK(!busy, "%d voices still play", busy);
    CHECK(states[1] && states[3] && states[4], "not every state was met: %d %d %d", states[1], states[3], states[4]);
    printf("  skipped 400 times: %d while it opened, %d while it played, %d after its end\n", states[1] + states[2], states[3], states[4]);
}

void no_sound() {
    const auto time = [](const char* what, const Plan& p) {
        Game g(movie(p));
        const double took = g.run(100), length = p.frames / static_cast<double>(p.rate);
        CHECK(fabs(took - length) < 0.8, "%s: it took %.2f s, not %.2f", what, took, length);
        CHECK(g.shown.back().frame >= p.frames - 2 && player.movie.counts.dropped < 40, "%s: the last picture is %d, %u dropped", what, g.shown.back().frame, player.movie.counts.dropped);
    };
    console();
    Plan p = small(300);
    p.channels = 0;
    time("a movie without sound", p);
    p.channels = 2;
    chip_broken = true;
    gxb_audio_close(), gxb_audio_open(aram.data(), static_cast<unsigned>(aram.size()));
    time("without a chip", p);
    console();
    audio_thread = false;
    time("without the audio thread", p);
    console();
    chip_stands = true;
    time("a chip that stands still", p);
    CHECK(logged("the sound chip doesn't move") == 1, "nothing in the log");
    console();
    std::vector<int> taken;
    const GxbWave wave = {0, 36 * 16, 0, 0, 36 * 16};
    const GxbSound sound = {4096, 0, 0, 0};
    for (int v; (v = gxb_audio_start(&wave, &sound)) >= 0;) taken.push_back(v);
    time("no voice is free", p);
    {
        Game g(movie(small(600)));
        g.run(5);
        for (int v : taken) gxb_audio_stop(v);
        g.run(100);
        in_sync(g, "a voice is free after 5 s", 29.97, 13);
    }
    printf("  no sound track, no chip, no audio thread, a stuck chip, no free voice\n");
}

void is_the_sound() {
    console();
    Plan p = small(200);
    p.sound = [](int n, int side) { return static_cast<int>((side ? 5000 : 10000) * sin(n * 2 * M_PI * (side ? 600 : 440) / 32000)); };
    Game g(movie(p));
    g.run(100);
    const std::vector<float> middle[2] = {{chip.left.begin() + 48000, chip.left.begin() + 6 * 48000}, {chip.right.begin() + 48000, chip.right.begin() + 6 * 48000}};
    for (int side = 0; side < 2; ++side) {
        const double hz = side ? 600 : 440, top = side ? 5000 : 10000;
        double a = 0, b = 0, all = 0;
        const std::vector<float>& x = middle[side];
        const double heard = frequency(x, 0);
        for (size_t i = 0; i < x.size(); ++i) all += x[i] * x[i];
        const size_t part = 24000;  // the frequency is only nearly right, so in pieces
        double rest = 0;
        for (size_t from = 0; from + part <= x.size(); from += part) {
            a = b = 0;
            double sum = 0;
            for (size_t i = 0; i < part; ++i) {
                const double w = 2 * M_PI * heard * static_cast<double>(i) / 48000;
                a += x[from + i] * sin(w), b += x[from + i] * cos(w), sum += x[from + i] * x[from + i];
            }
            rest += sum - 2 * (a * a + b * b) / part;
        }
        const double loud = sqrt(2 * all / static_cast<double>(x.size())) * 32768, noise = 10 * log10(all / rest);
        printf("  %s: %.2f Hz of %.0f, as loud as %.0f of %.0f, %.1f dB above what isn't it\n", side ? "right" : "left", heard, hz, loud, top, noise);
        CHECK(fabs(heard / hz - 1) < 5e-4 && fabs(loud / top / pow(10, -gxb::core::kRoom / 2000.0) - 1) < 0.03 && noise > 30, "the sound is another");
    }
}

// Whatever is in the file: it ends, in about its time, and nobody reads or writes where they shouldn't
void damage() {
    Plan p = small(40);
    p.style.interval = 5;
    make_thp::Layout at;
    const Bytes good = movie(p, &at);
    std::mt19937 random(23);
    int played = 0, refused = 0, cut = 0;
    for (int i = 0; i < 1500; ++i) {
        console();
        chip.keep = false;
        Bytes bad = good;
        const unsigned kind = random() % 5, dice = random();
        if (kind == 0) bad.resize(dice % bad.size());
        else if (kind == 1) for (int k = 0; k < 4; ++k) { const unsigned where = random() % 144, bit = random(); bad[where] ^= static_cast<unsigned char>(1u << (bit & 7)); }
        else if (kind == 2) { const size_t f = dice % at.at.size(); const unsigned where = random() % 100; bad[at.at[f] + where] = static_cast<unsigned char>(random()); }
        else if (kind == 3) for (int k = 0; k < 20; ++k) { const unsigned where = random() % bad.size(); bad[where] = static_cast<unsigned char>(random()); }
        else { const unsigned where = random() % bad.size(), n = random() % 4000; for (unsigned k = where; k < where + n && k < bad.size(); ++k) bad[k] = dice & 1 ? 0xFF : 0; }
        Game g(bad);
        g.decode_ms = 1;
        const double took = g.run(60);
        CHECK(g.over() && took < 45, "file %d, kind %u: after %.1f s it isn't over", i, kind, took);
        g.shown.empty() ? ++refused : ++played;
        cut += player.movie.cut();
    }
    CHECK(played > 600 && refused > 100 && cut > 100, "played %d, refused %d, cut %d", played, refused, cut);
    printf("  1,500 damaged files: %d refused, %d played, %d of those cut short\n", refused, played, cut);
    console();
    {
        Game g(good);
        file.name = nullptr;
        g.run(5), g.stop();
        CHECK(player.open("/MovieData/None.thp") && player.state == State::kGone && player.memory(), "a file that isn't there");
    }
}

void waits_for_the_chip() {
    for (double ms : {1.0, 15.0, 40.0}) {
        console();
        chip_ms = ms;
        Game g(movie(small(300)));
        g.run(100);
        const std::string what = "a graphics chip that draws for " + std::to_string(static_cast<int>(ms)) + " ms";
        in_sync(g, what.c_str(), 29.97, 8, 0.06);
        g.stop();
        const int waited = logged("waited for the graphics chip");
        CHECK(waited == (ms > 34), "%s: %d lines", what.c_str(), waited);
        if (waited) printf("    %s\n", lines.back().c_str());
    }
}

int main() {
    test_now = 5000000000ull, next_round = test_now;
    plays();
    five_minutes();
    late();
    slow_drive();
    pause();
    no_sound();
    is_the_sound();
    waits_for_the_chip();
    skip();
    damage();
    if (failures) printf("%d checks failed\n", failures);
    else printf("movies: all good\n");
    return failures != 0;
}

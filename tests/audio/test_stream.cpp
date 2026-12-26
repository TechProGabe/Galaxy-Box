// SPDX-License-Identifier: GPL-3.0-or-later
//
// Streamed music (src/sdk/ax/stream.cpp) with a drive that is busy, slow, broken or stopped, and a chip whose crystal is off. A
// watch looks after every step at the block that the chip plays and compares it with the one that belongs there.
#include <math.h>
#include <string.h>

#include <memory>

#include "stage.h"

namespace {

constexpr double kStreamRate = 32000.0;
constexpr uint32_t kRowBlocks = kStreamSamples / 64;

std::vector<Bytes> data;
std::vector<TestFile> files;
int add_file(const char* name, Bytes bytes) {
    data.push_back(std::move(bytes));
    files.push_back({name, data.back().data(), static_cast<unsigned>(data.back().size())});
    test_files = files.data(), test_file_count = static_cast<int>(files.size());
    return test_file_count - 1;
}

// Every 36 bytes of it are different from all others, and none are silence.
struct Music {
    int file, channels, rows, loop_row;  // loop_row -1: none
    double seconds() const { return rows * kStreamSamples / kStreamRate; }
};
void number(uint8_t* block, int row, int side, uint32_t at) {
    memset(block, 0x11, 36);
    block[0] = static_cast<uint8_t>(row), block[1] = static_cast<uint8_t>(1 + side);
    block[4] = static_cast<uint8_t>(at), block[5] = static_cast<uint8_t>(at >> 8), block[6] = static_cast<uint8_t>(row >> 8);
}
Music make_music(const char* name, int channels, int rows, int loop_row) {
    Bytes bytes = make_stream(static_cast<uint32_t>(channels), static_cast<uint32_t>(rows), loop_row, 32000, [](uint32_t, uint32_t) { return 0; });
    const size_t stride = (0x20 + kStreamBlock * static_cast<size_t>(channels) + 2047) / 2048 * 2048;
    for (int row = 0; row < rows; ++row) {
        for (int side = 0; side < channels; ++side) {
            for (uint32_t i = 0; i < kRowBlocks; ++i) {
                number(&bytes[2048 + stride * static_cast<size_t>(row) + 0x20 + kStreamBlock * static_cast<size_t>(side) + i * 36], row, side, i);
            }
        }
    }
    return {add_file(name, std::move(bytes)), channels, rows, loop_row};
}

// A stream and what the chip makes of it.
struct Watch {
    Music music;
    int ring;
    void* stream;
    int voice[4] = {-1, -1, -1, -1};
    double run[4] = {}, last[4] = {};  // samples that the chip has played, and its place
    long long right = 0, silent = 0, wrong = 0, apart = 0, held = 0;
    double off_low = 0.0, off_high = 0.0;  // our place less the chip's, samples

    Watch(const Music& m, int where) : music(m), ring(where), stream(game_stream(m.file, where)) {}
    uint32_t ring_start() const { return (3200u * 1024 - static_cast<uint32_t>(ring + 1) * TEST_RING_BLOCKS * kStreamBlock) & ~31u; }
    int in_file(int row) const { return row < music.rows ? row : music.loop_row < 0 ? -1 : music.loop_row + (row - music.rows) % (music.rows - music.loop_row); }
    double told() const {
        unsigned loops;
        const unsigned place = game_stream_place(stream, &loops);
        return place + static_cast<double>(loops) * (music.rows - music.loop_row) * kStreamSamples;
    }

    void look() {
        const uint32_t side_bytes = static_cast<uint32_t>(TEST_RING_BLOCKS / music.channels) * kStreamBlock;
        const double round = side_bytes / 36 * 64;
        bool on[4] = {};
        for (int i = 0; i < GXB_AUDIO_VOICES; ++i) {
            const ChipModel::Voice& v = chip.voices[i];
            if (!v.on || v.wave.start < ring_start() || v.wave.start >= ring_start() + TEST_RING_BLOCKS * kStreamBlock) continue;
            const uint32_t side = (v.wave.start - ring_start()) / side_bytes;
            if (voice[side] != i) voice[side] = i, run[side] = last[side] = 0.0;
            run[side] += fmod(v.place - last[side] + round, round);
            last[side] = v.place;
            on[side] = true;
            if (v.held || v.waiting) {
                ++held;
                continue;
            }
            if (v.gain[0] + v.gain[1] == 0.0) continue;
            const uint32_t block = static_cast<uint32_t>(v.place) / 64;
            const uint8_t* const plays = chip.samples + v.wave.start + block * 36;
            const int row = in_file(static_cast<int>(lround((run[side] - fmod(v.place, kStreamSamples)) / kStreamSamples)));
            uint8_t wanted[36] = {}, silence[36] = {};
            if (row >= 0) number(wanted, row, static_cast<int>(side), block % kRowBlocks);
            if (!memcmp(plays, wanted, 36)) ++right;
            else if (!memcmp(plays, silence, 36)) ++silent;
            else ++wrong;
        }
        for (int side = 1; side < music.channels; ++side) apart += on[side] && on[0] && run[side] != run[0];
        if (on[0] && run[0] > 2000.0 && !game_stream_over(stream)) {
            // The chip was run up to the next step, and that is where the game's place is.
            const double off = told() - run[0];
            off_low = fmin(off_low, off), off_high = fmax(off_high, off);
        }
    }
    void clear() { right = silent = wrong = apart = held = 0, off_low = off_high = 0.0; }
};

void watch(double s, std::vector<Watch*> all) {
    for (int i = static_cast<int>(s / kStep); i > 0; --i) {
        advance(1);
        for (Watch* w : all) w->look();
    }
}
// How long until it is ready, in ms; then it is started.
double get_ready(Watch& w, std::vector<Watch*> others = {}) {
    int steps = 0;
    while (!game_stream_ready(w.stream) && steps < 20000) {
        advance(1), ++steps;
        for (Watch* other : others) other->look();
    }
    CHECK(game_stream_start(w.stream), "it never got ready");
    return steps * kStep * 1000.0;
}
double until_over(Watch& w, double most) {
    int steps = 0;
    while (!game_stream_over(w.stream) && steps * kStep < most) advance(1), w.look(), ++steps;
    CHECK(game_stream_over(w.stream), "it never ended");
    return steps * kStep;
}
void stop(Watch& w) {
    game_stream_stop(w.stream, 10);
    advance(40);
    CHECK(game_stream_over(w.stream), "stopped");
}
void quiet() {
    drive.worst = drive.all_bad = false;
    drive.bad_from = drive.bad_to = 0;
    advance(1200);  // what still reads, ends
    log_lines.clear();
    game_streams_seen();
}

// Scene loads: `count` reads at a time, one after another without a pause, all over the disk.
struct Loads {
    struct One {
        GxbPackRead read = {};
        std::vector<uint8_t> to;
        Loads* all = nullptr;
    };
    std::vector<std::unique_ptr<One>> ones;
    std::mt19937 random{5};
    uint32_t size;
    bool on = true;
    double bytes = 0.0;

    Loads(int count, uint32_t each) : size(each) {
        for (int i = 0; i < count; ++i) {
            ones.push_back(std::make_unique<One>());
            One& one = *ones.back();
            one.to.resize(size), one.all = this;
            one.read.user = &one;
            one.read.done = [](GxbPackRead* read) { static_cast<One*>(read->user)->all->again(*static_cast<One*>(read->user)); };
            next(one);
        }
    }
    void next(One& one) {
        one.read.sector = random() % static_cast<uint32_t>(test_file_count) * TEST_FILE_SECTORS + random() % 0x8000;
        one.read.to = one.to.data(), one.read.size = size, one.read.priority = GXB_PACK_LOAD;
        drive.submit(&one.read);
    }
    void again(One& one) {
        bytes += size;
        if (on) next(one);
    }
    ~Loads() {
        on = false;
        for (auto& one : ones) {
            while (one->read.state == GXB_PACK_WAITING) advance(1);
        }
    }
};

double loud(double s) {
    listen();
    seconds(s);
    return loudest(chip.left);
}

// --- as it sounds -------------------------------------------------------------------------------------------------------------------
void sounds() {
    const auto tone = [](uint32_t channel, uint32_t i) { return static_cast<int>(lround(sin(i * 2.0 * kPi * 20.0 / 640.0) * kLevel * (channel ? 0.5 : 1.0))); };
    const int looped = add_file("loop.ast", make_stream(2, 5, 2, 32000, tone)), short_one = add_file("once.ast", make_stream(2, 5, -1, 32000, tone));
    const int long_one = add_file("long.ast", make_stream(2, 42, -1, 32000, tone));
    Bytes disc = data[static_cast<size_t>(short_one)];
    disc[8] = 0, disc[9] = 1;
    const int foreign = add_file("disc.ast", disc);
    const double top = kLevel / 32768.0 * kLoudest, hz = kStreamRate * 20.0 / 640.0;
    const auto clean = [&](const char* what) { CHECK(smooth(chip.left, 0, loudest(chip.left), hz), "%s: a jump, %f", what, sharpest(chip.left, 0)); };

    // Five blocks, the last three round and round. The tones fit blocks, so a wrong or a late block is a jump.
    void* loop = game_stream(looped, 0);
    advance(300);
    CHECK(loop && game_stream_start(loop), "a stream is ready");
    advance(10);
    listen();
    seconds(12.0);
    CHECK(!game_stream_over(loop), "a loop has no end");
    CHECK(fabs(1200.0 * log2(frequency(chip.left, 0) / hz)) < 1.0, "%f Hz, not %f", frequency(chip.left, 0), hz);
    CHECK(loudest(chip.left) > 0.2 * top, "%f", loudest(chip.left));
    clean("12 seconds");
    const double at = game_stream_seconds(loop);
    CHECK(fabs(at - 12.02) < 0.01, "it says %f s", at);
    // A pause, and on from there: the first half second has the tone and nothing else.
    game_stream_pause(loop, 1);
    advance(10);
    CHECK(loud(20.0) == 0.0 && fabs(game_stream_seconds(loop) - at) < 0.03, "a pause of 20 s");
    CHECK(game_stream_held(loop) == 1, "held by the game");
    game_stream_pause(loop, 0);
    advance(10);
    CHECK(loud(1.0) > 0.2 * top, "and on");
    clean("after the pause");
    // Louder and softer in small steps, as JAIStream fades, and at another pitch.
    const double before = loudest(chip.left);
    listen();
    for (int i = 0; i < 200; ++i) game_stream_sound(loop, 1.0f - static_cast<float>(i) / 400.0f, 1.0f), advance(1);
    clean("a fade");
    CHECK(fabs(loud(0.1) / before - 0.5) < 0.01, "half as loud: %f of %f", loudest(chip.left), before);
    game_stream_sound(loop, 1.0f, 1.25f);
    advance(10);
    loud(1.0);
    CHECK(fabs(1200.0 * log2(frequency(chip.left, 0) / (hz * 1.25))) < 1.0, "%f Hz at a pitch of 1.25", frequency(chip.left, 0));
    game_stream_stop(loop, 0);
    advance(100);
    CHECK(game_stream_over(loop) && loud(0.1) == 0.0, "stopped");

    for (const int file : {short_one, long_one}) {  // shorter than the ring in memory, and longer
        const double length = (file == short_one ? 5.0 : 42.0) * kStreamSamples / kStreamRate;
        void* once = game_stream(file, 0);
        advance(300);
        CHECK(once && game_stream_start(once), "a stream without a loop");
        listen();
        int steps = 0;
        while (steps < 12000 && !game_stream_over(once)) advance(1), ++steps;
        CHECK(fabs(steps * kStep - length) < 0.05, "over after %f s, not %f", steps * kStep, length);
        size_t last = chip.left.size(), first = 0;
        while (last && chip.left[last - 1] == 0.0f) --last;
        while (first < last && chip.left[first] == 0.0f) ++first;
        const double heard = static_cast<double>(last - first) / 48000.0;
        CHECK(fabs(heard - length) < 0.01, "heard for %f s, not %f", heard, length);
        chip.left.resize(last - 400), chip.left.erase(chip.left.begin(), chip.left.begin() + static_cast<int64_t>(first) + 400);
        clean("one that ends");
    }
    CHECK(!logged("isn't in the pack's format"), "all were good");
    void* bad = game_stream(foreign, 0);
    advance(300);
    CHECK(bad && !game_stream_start(bad) && game_stream_over(bad) && logged("isn't in the pack's format") == 1, "a stream of the disc's format");
    printf("streams: a loop, a pause, a fade, another pitch and the end, without a jump\n");
}

// --- orders at any time ----------------------------------------------------------------------------------------------------------------
void orders(const Music& four, const Music& two, const Music& once) {
    quiet();
    chip.restless = true;  // the voices of a stream are started and held at different moments
    std::mt19937 random(23);
    Loads loads(2, 1 << 20);
    long long right = 0;
    for (int round = 0; round < 60; ++round) {
        Watch a(round % 2 ? four : once, 0), b(two, 1);
        CHECK(a.stream && b.stream, "two at a time");
        if (round % 5 == 0) {  // given up while the first rows come in; the next one gets the same memory at once
            advance(static_cast<int>(random() % 60));
            game_stream_cancel(a.stream), game_stream_cancel(b.stream);
            advance(2);
            CHECK(game_stream_over(a.stream) && game_stream_over(b.stream), "cancelled");
            continue;
        }
        get_ready(a, {&b}), get_ready(b, {&a});
        for (int i = 0; i < 12; ++i) {
            Watch& w = random() % 2 ? a : b;
            const bool pause = random() % 2;
            game_stream_pause(w.stream, pause);
            if (random() % 4 == 0) game_stream_sound(w.stream, 1.0f, 0.5f + static_cast<float>(random() % 100) / 100.0f);
            watch(0.01 * (random() % 60), {&a, &b});
        }
        for (Watch* w : {&a, &b}) {
            game_stream_stop(w->stream, static_cast<int>(random() % 20));
            advance(40);
            CHECK(game_stream_over(w->stream), "stopped, also in a pause");
            CHECK(!w->wrong && !w->apart && (!w->silent || w == &a), "%lld wrong, %lld apart, %lld silent in round %d", w->wrong, w->apart, w->silent, round);
            CHECK(w->off_low > -400.0 && w->off_high < 400.0, "the place is off by %f to %f samples", w->off_low, w->off_high);
            right += w->right;
        }
    }
    CHECK(right > 50000, "only %lld blocks heard", right);
    chip.restless = false;
    printf("orders: 60 pairs of streams, started, paused, bent, stopped and cancelled at any time: %lld blocks, all right; left and right together\n", right);
}

// --- a chip with another crystal ------------------------------------------------------------------------------------------------------------
void drift(const Music& four, double ppm, double hours) {
    quiet();
    chip.keep = false;
    crystal = 1.0 + ppm / 1e6;
    Watch w(four, 0);
    get_ready(w);
    watch(5.0, {&w});
    w.clear();
    const double from = w.run[0];
    watch(hours * 3600.0, {&w});
    const double alone = hours * 3600.0 * ppm / 1e6 * 1000.0;
    CHECK(!w.wrong && !w.silent && !w.apart && w.right > 0, "%lld wrong, %lld silent, %lld apart", w.wrong, w.silent, w.apart);
    CHECK(w.off_low > -200.0 && w.off_high < 200.0, "%+.0f ppm: off by %f to %f samples", ppm, w.off_low, w.off_high);
    printf("drift: %+5.0f ppm for %.1f h, %.0f samples: the place is %.1f to %.1f ms off, not %+.0f\n", ppm, hours, w.run[0] - from, w.off_low / 32.0,
           w.off_high / 32.0, -alone);
    stop(w);
    crystal = 1.0;
}

// --- a busy drive ------------------------------------------------------------------------------------------------------------------------------
void busy(const Music& four, const Music& two, double minutes) {
    struct { const char* what; int reads; uint32_t each; bool worst; } const cases[] = {
        {"files of 4 MB", 2, 4 << 20, false}, {"files of 32 KB, 8 at a time", 8, 32 << 10, false}, {"files of 4 MB, each read the worst possible", 2, 4 << 20, true},
    };
    for (const auto& c : cases) {
        quiet();
        chip.keep = false;
        drive.worst = c.worst;
        const unsigned dry = game_streams_dry();
        Loads loads(c.reads, c.each);
        advance(100);
        Watch a(four, 0);
        const double first = get_ready(a);
        watch(1.0, {&a});
        Watch b(two, 1);
        const double second = get_ready(b, {&a});
        loads.bytes = 0.0;
        watch(minutes * 60.0, {&a, &b});
        const double rate = loads.bytes / 1e6 / (minutes * 60.0);
        CHECK(game_streams_dry() == dry, "%s: ran dry %u times", c.what, game_streams_dry() - dry);
        for (const Watch* w : {&a, &b}) CHECK(!w->wrong && !w->silent && !w->held && w->right > 0, "%s: %lld wrong, %lld silent", c.what, w->wrong, w->silent);
        printf("busy: %s, for %.0f min: no gap; ready after %.0f and %.0f ms, a row took up to %u ms, the loads still get %.1f MB/s\n", c.what, minutes, first, second,
               game_streams_worst(), rate);
        stop(a), stop(b);
    }
}

// --- a drive that fails ----------------------------------------------------------------------------------------------------------------------------
void broken(const Music& four, const Music& once) {
    // It stops for a while.
    for (const double length : {1.0, 2.0, 20.0}) {
        quiet();
        chip.keep = false;
        Watch w(four, 0);
        get_ready(w);
        watch(10.0, {&w});
        const unsigned dry = game_streams_dry();
        drive.stopped_until = static_cast<double>(test_now) / 1e6 + length * 1000.0;
        watch(length, {&w});
        int steps = 0;
        while (game_stream_held(w.stream) && steps < 4000) watch(kStep * 1.5, {&w}), ++steps;
        watch(10.0, {&w});
        CHECK(!w.wrong && !w.silent && !w.apart, "%lld wrong, %lld silent", w.wrong, w.silent);
        CHECK(game_streams_dry() - dry == (length > 5.0), "%u times dry in a stop of %.0f s", game_streams_dry() - dry, length);
        CHECK(fabs(w.told() - w.run[0]) < 200.0, "goes on where it was");
        printf("stopped drive: %.0f s: %s\n", length, length > 5.0 ? "" : "not heard");
        if (length > 5.0) printf("    silent for %.1f s, goes on %.0f ms after the drive, without a wrong block\n", static_cast<double>(w.held) / 4 * kStep, steps * kStep * 1000.0);
        stop(w);
    }

    // One bad place, over which a loop comes twice.
    {
        quiet();
        chip.keep = false;
        Watch w(four, 0);
        get_ready(w);
        const uint32_t stride = 40960 / 2048, sector = static_cast<uint32_t>(four.file) * TEST_FILE_SECTORS + 1 + 20 * stride;
        drive.bad_from = sector + 3, drive.bad_to = sector + 4;
        watch(four.seconds() * 1.9, {&w});
        CHECK(!w.wrong && !w.apart && !game_stream_over(w.stream), "%lld wrong", w.wrong);
        const double gap = static_cast<double>(w.silent) / 4 * kStep;
        CHECK(gap > 0.5 && gap < 1.2, "silent for %f s", gap);
        CHECK(logged("can't be read: silence") >= 1, "a line in the log");
        printf("a bad place: %.2f s of silence, held for %.1f s, then on\n", gap, static_cast<double>(w.held) / 4 * kStep);
        stop(w);
    }
    // Everything fails.
    for (const bool looped : {true, false}) {
        quiet();
        chip.keep = false;
        Watch w(looped ? four : once, 0);
        get_ready(w);
        watch(3.0, {&w});
        drive.all_bad = true;
        const double end = until_over(w, 120.0);
        CHECK(!w.wrong && loud(0.2) == 0.0, "%lld wrong", w.wrong);
        printf("a dead drive: over after %.0f s\n", end);
    }
    {
        quiet();
        drive.all_bad = true;
        Watch w(four, 0);
        const double end = until_over(w, 30.0);
        CHECK(!game_stream_ready(w.stream) && logged("can't be read. Not played") == 1, "never ready");
        printf("a dead drive at the start: given up after %.0f s\n", end);
    }
    // And all is as before.
    quiet();
    Watch w(once, 0);
    get_ready(w);
    until_over(w, 60.0);
    CHECK(w.right > 0 && !w.wrong, "the next stream plays");
}

// --- a program that stands still ---------------------------------------------------------------------------------------------------------------
void stands_still(const Music& four) {
    quiet();
    chip.keep = false;
    Watch w(four, 0);
    get_ready(w);
    for (const double s : {0.05, 0.5, 2.0, 4.0}) {
        watch(6.0, {&w});
        w.clear();
        hold(s);
        watch(3.0, {&w});
        CHECK(!w.wrong && fabs(w.told() - w.run[0]) < 200.0, "after %.2f s: %lld wrong, off by %f", s, w.wrong, w.told() - w.run[0]);
    }
    // A chip that always says the same.
    const double before = w.told();
    chip.always_at = 36 * 100;
    watch(20.0, {&w});
    chip.always_at = 0;
    CHECK(fabs((w.told() - before) / kStreamRate - 20.0) < 0.2, "20 s, not %f", (w.told() - before) / kStreamRate);
    stop(w);
    printf("a program that stands still for up to 4 s: the stream finds the chip again\n");
}

}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    data.reserve(32);
    const Music four = make_music("four.ast", 4, 37, 5), two = make_music("two.ast", 2, 61, 0), once = make_music("one.ast", 2, 30, -1);
    game_open();
    if (argc > 1 && !strcmp(argv[1], "long")) {
        for (const double ppm : {200.0, -200.0, 0.0}) drift(four, ppm, 2.0);
        busy(four, two, 20.0);
    } else {
        sounds();
        orders(four, two, once);
        drift(four, 200.0, 0.1);
        broken(four, once);
        stands_still(four);
        busy(four, two, 1.0);
    }
    return result();
}

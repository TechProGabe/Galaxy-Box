// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's own sequencer, banks, channels and streams play made-up music, through src/sdk/ax/ and gxb/audio_core.h, on the
// model of the sound chip. What comes out is compared with what the Wii's mixer computes from the same numbers.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

#include "bridge.h"
#include "chip.h"
#include "sound_data.h"

extern "C" {
unsigned long long test_now = 5000000000ull;
const TestFile* test_files;
int test_file_count;
bool test_read_fails;
unsigned test_disc_steps = 8;  // 20 ms
unsigned char test_memory[4 << 20];
}
static int failures;
static std::vector<std::string> log_lines;
void test_log(const char* line) { log_lines.push_back(line); }

#define CHECK(ok, ...)                                         \
    do {                                                       \
        if (!(ok)) {                                           \
            ++failures;                                        \
            printf("%s:%d: %s: ", __FILE__, __LINE__, #ok);    \
            printf(__VA_ARGS__);                               \
            printf("\n");                                      \
        }                                                      \
    } while (0)

namespace {

constexpr double kRate = 3202847.0 / 100.0, kStep = 80.0 / kRate;  // a step in seconds
constexpr double kLoudest = 12000.0 / 65536.0 * 0x3999 / 4096.0;    // the game's loudest voice, of full scale
constexpr int kLevel = 14000;                                       // of the made-up waves
constexpr double kPi = 3.14159265358979;

int logged(const char* part) {
    int n = 0;
    for (const std::string& line : log_lines) n += line.find(part) != std::string::npos;
    return n;
}

// --- time: one step after the other, and the chip in between -----------------------------------------------------------------------------
double steps_done;
double chip_ahead;
void advance(int steps) {
    for (int i = 0; i < steps; ++i) {
        steps_done += 1.0;
        test_now = 5000000000ull + static_cast<unsigned long long>(ceil(steps_done * kStep * 1e9));
        game_round();
        chip_ahead += kStep * 48000.0 / ChipModel::kFrame;
        const int frames = static_cast<int>(chip_ahead);
        chip.run(frames);
        chip_ahead -= frames;
    }
}
void seconds(double s) { advance(static_cast<int>(s / kStep)); }
void listen() { chip.left.clear(), chip.right.clear(), chip.keep = true; }

// --- the made-up sounds ---------------------------------------------------------------------------------------------------------------------
int sine(uint32_t i, int cycles) { return static_cast<int>(lround(sin(i * 2.0 * kPi * cycles / 4096.0) * kLevel)); }
constexpr float kToneRate = 22050.0f;
double tone_hz(double key) { return kToneRate * 56.0 / 4096.0 * exp2((key - 60.0) / 12.0); }

const std::vector<Point> kHold = {{0, 0, 32767}, {14, 0, 0}}, kFade = {{0, 30, 0}, {15, 0, 0}};
const std::vector<Point> kShape = {{0, 60, 32767}, {1, 90, 20000}, {2, 120, 26000}, {3, 150, 8000}, {0, 60, 8000}, {14, 0, 0}};
enum Program { kTone, kFlat, kOnce, kShaped, kSiren, kLayers, kDrums };

Bank made_up_bank() {
    Bank bank;
    bank.oscillators = {{0, kHold, kFade}, {0, kShape, {{0, 120, 0}, {15, 0, 0}}}, {1, {{0, 0, 0}, {0, 300, 32767}, {0, 300, 0}, {13, 0, 1}}, kHold, 0.5f, 1.0f}};
    const auto simple = [](std::vector<int> oscillators, int wave) {
        Instrument i;
        i.oscillators = oscillators;
        i.keys = {{127, {{127, wave, 1.0f, 1.0f}}}};
        return i;
    };
    Instrument layers = simple({0}, 1);
    layers.keys = {{59, {{63, 1, 0.5f, 1.0f}, {127, 1, 1.0f, 1.0f}}}, {127, {{127, 1, 1.0f, 2.0f}}}};
    layers.volume = 0.5f;
    bank.instruments = {simple({0}, 1), simple({0}, 2), simple({0}, 3), simple({1}, 2), simple({0, 2}, 1), layers};
    bank.drums = {{36, {127, 3, 1.0f, 1.0f}, 0, 0}, {38, {127, 2, 1.0f, 1.0f}, 127, 40}};
    return bank;
}

std::vector<WaveGroup> made_up_waves() {
    return {{"tones.aw", {{1, kToneRate, 64, 0, 0, 60, [](uint32_t i) { return sine(i, 56); }}, {2, 32028.47f, 8, 0, 0, 60, [](uint32_t) { return kLevel; }}}},
            {"once.aw", {{3, 32028.47f, 100, 0xFFFFFFFF, 0, 60, [](uint32_t i) { return sine(i, 128); }}}}};
}

Bytes bank_bytes;
WaveSet waves;
std::vector<TestFile> files;
Bytes stream_loop, stream_once, stream_long, stream_disc;

void open() {
    game_reset();
    advance(60);
    chip.keep = true;
    CHECK(game_bank(0, bank_bytes.data(), waves.table.data()) == 3, "the made-up bank: %s", log_lines.empty() ? "" : log_lines.back().c_str());
    advance(20);
}

// To the start of MEM1, as only there a sequence may be.
void* start(const Sequence& sequence) {
    static uint32_t at = 0;
    if (at + sequence.at() > sizeof test_memory) at = 0;
    memcpy(test_memory + at, sequence.bytes.data(), sequence.at());
    void* track = game_start(test_memory + at, 0);
    at += (sequence.at() + 31) & ~31u;
    return track;
}

double loudest(const std::vector<float>& x, size_t from = 0) {
    double most = 0.0;
    for (size_t i = from; i < x.size(); ++i) most = fmax(most, fabs(x[i]));
    return most;
}
// How sharp the sharpest corner is: a click has one that a sine of this size and frequency doesn't.
double sharpest(const std::vector<float>& x, size_t from) {
    double most = 0.0;
    for (size_t i = from + 2; i < x.size(); ++i) most = fmax(most, fabs(x[i] - 2.0 * x[i - 1] + x[i - 2]));
    return most;
}
bool smooth(const std::vector<float>& x, size_t from, double top, double hz) {
    const double turn = 2.0 * kPi * hz / 48000.0;
    return sharpest(x, from) < top * turn * turn * 1.1 + top * 0.03;
}

// The frequency near `hz` that a wave of any shape has most of.
double strongest(const std::vector<float>& x, double hz) {
    double best = 0.0, found = 0.0;
    for (int cents = -40; cents <= 40; ++cents) {
        const double f = hz * exp2(cents / 1200.0), turn = 2.0 * kPi * f / 48000.0;
        double re = 0.0, im = 0.0;
        for (size_t i = 0; i < x.size(); ++i) re += x[i] * cos(turn * static_cast<double>(i)), im += x[i] * sin(turn * static_cast<double>(i));
        if (re * re + im * im > best) best = re * re + im * im, found = f;
    }
    return found;
}

// --- pitch ------------------------------------------------------------------------------------------------------------------------------------
void pitch() {
    open();
    double worst = 0.0, worst_true = 0.0;
    const auto measure = [&](double wanted, const char* what) {
        // The Wii's mixer cuts the pitch to 1/4096.
        const double unit = kToneRate * 56.0 / 4096.0 / (kToneRate / kRate) / 4096.0, mixer = floor(wanted / unit + 1e-3) * unit;
        advance(20);
        listen();
        seconds(2.0);
        const double hz = frequency(chip.left, 0), cents = fabs(1200.0 * log2(hz / mixer));
        CHECK(cents < 1.0, "%s: %f Hz, not %f", what, hz, mixer);
        CHECK(smooth(chip.left, 0, kLevel / 32768.0 * kLoudest * sqrt(0.5), hz), "%s: a click", what);
        worst = fmax(worst, cents), worst_true = fmax(worst_true, fabs(1200.0 * log2(hz / wanted)));
    };
    for (int key : {36, 43, 48, 55, 60, 61, 69, 72, 84}) {
        Sequence s;
        s.program(0, kTone).on(1, key).wait(10000).end();
        void* track = start(s);
        measure(tone_hz(key), "a note");
        game_stop(track);
    }
    // Bend, transpose and the sound's own pitch, together.
    Sequence s;
    s.program(0, kTone).reg(0x64, 2).reg(0x63, 5).parameter(1, 8192).on(1, 60).wait(10000).end();
    void* track = start(s);
    game_params(track, 1.0f, 1.25f, 0.5f, 0.0f);
    measure(tone_hz(65) * 1.25 * exp2(8192 / 32767.0 * 2 / 3.0), "bent");
    game_stop(track);
    Sequence layers;
    layers.program(0, kLayers).on(1, 72).wait(10000).end();
    track = start(layers);
    measure(tone_hz(84), "the second key region");
    game_stop(track);
    // The mixer's own waves: 32 samples a turn, so C an octave higher.
    for (int kind : {0, 1, 3, 4, 7, 10, 11, 12}) {
        Sequence own;
        own.reg(0x68, 0xF0 + kind).on(1, 60).wait(10000).end();
        track = start(own);
        advance(20);
        listen();
        seconds(1.0);
        const double wanted = floor(16736.016 / kRate * 4096.0) / 4096.0 * kRate / 32.0, hz = strongest(chip.left, wanted);
        CHECK(loudest(chip.left) > 0.04 * kLoudest && fabs(1200.0 * log2(hz / wanted)) < 3.0, "oscillator %d: %f Hz, not %f, %f loud", kind, hz, wanted,
              loudest(chip.left));
        game_stop(track);
        advance(20);
    }
    Sequence nothing;
    nothing.reg(0x68, 0xF0 + 9).on(1, 60).wait(10000).end();
    track = start(nothing);
    advance(20);
    listen();
    advance(20);
    CHECK(loudest(chip.left) == 0.0 && game_track_channels(track) == 0, "an oscillator that doesn't exist");
    game_stop(track);
    printf("pitch: within %.2f cents of the Wii's mixer, %.2f of the true note\n", worst, worst_true);
}

// --- volume and place ---------------------------------------------------------------------------------------------------------------------------
double at_end(const std::vector<float>& x) { return x.empty() ? 0.0 : x.back(); }

void mixing() {
    open();
    const double top = kLevel / 32768.0 * kLoudest;
    double worst = 0.0;
    const auto compare = [&](double left, double right, const char* what) {
        listen();
        advance(4);
        for (int side = 0; side < 2; ++side) {
            const double heard = at_end(side ? chip.right : chip.left), wanted = (side ? right : left) * top;
            const double off = fabs(heard - wanted) / top;
            CHECK(off < 0.004, "%s, %s: %f, not %f", what, side ? "right" : "left", heard / top, wanted / top);
            worst = fmax(worst, off);
        }
    };
    Sequence s;
    s.program(0, kFlat).on(1, 60).wait(10000).end();
    void* track = start(s);
    advance(20);
    for (int i = 0; i <= 8; ++i) {
        const float pan = static_cast<float>(i) / 8.0f;
        game_params(track, 1.0f, 1.0f, pan, 0.0f);
        advance(3);
        compare(sin((1.0 - pan) * kPi / 2.0), sin(pan * kPi / 2.0), "pan");
    }
    game_params(track, 0.3f, 1.0f, 0.5f, 0.0f);
    advance(3);
    compare(0.3 * sqrt(0.5), 0.3 * sqrt(0.5), "volume");
    game_stop(track);
    advance(60);
    listen();
    advance(4);
    CHECK(loudest(chip.left) == 0.0, "silence after the end");

    Sequence soft;  // velocity and the track's volume are squared
    soft.program(0, kFlat).parameter(0, 16384).on(1, 60, 64).wait(10000).end();
    track = start(soft);
    advance(20);
    const double wanted = 0.25 * (64.0 / 127.0) * (64.0 / 127.0) * sqrt(0.5);
    compare(wanted, wanted, "velocity");
    game_stop(track);
    advance(60);

    Sequence two;  // two voices add up
    two.program(0, kFlat).on(1, 60).on(2, 67).wait(10000).end();
    track = start(two);
    game_params(track, 0.4f, 1.0f, 0.25f, 0.0f);
    advance(20);
    compare(0.8 * sin(0.75 * kPi / 2.0), 0.8 * sin(0.25 * kPi / 2.0), "two voices");
    game_stop(track);
    advance(60);

    // The four mix buses: front as it is, back 3 dB down, the effect lines not at all (A05).
    const struct { int bus; double left, right; } buses[] = {{1, 1.0, 0.0}, {2, 0.0, 1.0}, {7, 0.0, sqrt(0.5)}, {8, sqrt(0.5), 0.0}, {3, 0.0, 0.0}, {9, 0.0, 0.0}, {200, 0.0, 0.0}};
    game_output_mode(2);
    for (const auto& bus : buses) {
        Sequence b;
        b.program(0, kFlat);
        for (int i = 0; i < 6; ++i) b.bus(i, i ? 0 : bus.bus << 8);
        b.on(1, 60).wait(10000).end();
        track = start(b);
        advance(20);
        char what[32];
        snprintf(what, sizeof what, "bus %d", bus.bus);
        compare(bus.left, bus.right, what);
        game_stop(track);
        advance(60);
    }
    printf("volume, pan, buses: within %.2f %% of the loudest voice\n", worst * 100.0);
}

// --- envelopes ----------------------------------------------------------------------------------------------------------------------------------
// Its value `units` after the start; there are 600 in a second.
double envelope(const std::vector<Point>& points, double units) {
    double from = 0.0;
    for (const Point& p : points) {
        if (p.kind >= 14) return p.kind == 14 ? from : 0.0;
        const double to = p.value / 32768.0;
        if (units < p.time) {
            const double x = units / p.time * 16.0;
            const int i = static_cast<int>(x);
            const float* curve = game_curve(p.kind);
            const double down = curve[i] + (curve[i + 1] - static_cast<double>(curve[i])) * (x - i);
            return from * down + to * (1.0 - down);
        }
        units -= p.time;
        from = to;
    }
    return from;
}

void envelopes() {
    open();
    // The oscillator itself, on numbers of either order.
    Table little;
    write_envelope(little, kShape);
    Sequence big;
    big.points(kShape);
    memcpy(test_memory, big.bytes.data(), big.at());
    float a[400], b[400];
    game_envelope(little.bytes.data(), 0, a, 400);
    game_envelope(test_memory, 1, b, 400);
    double worst = 0.0;
    for (int i = 0; i < 400; ++i) worst = fmax(worst, fabs(a[i] - envelope(kShape, i * 48000.0 / kRate)));
    CHECK(worst < 0.001, "%f off", worst);
    CHECK(!memcmp(a, b, sizeof a), "an envelope in a sequence isn't the same");

    // What is heard, against the mixer: it goes from one step's volume to the next in a line. The chip gets the next at once.
    const double top = kLevel / 32768.0 * kLoudest * sqrt(0.5);
    double worst_heard = 0.0;
    const auto compare = [&](const std::vector<Point>& points, const char* what) {
        size_t begin = 0;
        while (begin < chip.left.size() && chip.left[begin] == 0.0f) ++begin;
        const double unit = 600.0 / 48000.0, step = 600.0 * kStep;
        for (size_t i = begin; i < chip.left.size(); ++i) {
            const double t = static_cast<double>(i - begin) * unit;
            double low = 1.0, high = 0.0;
            for (int j = -16; j <= 16; ++j) {
                const double v = envelope(points, fmax(0.0, t + j * step / 8.0));
                low = fmin(low, v), high = fmax(high, v);
            }
            const double heard = chip.left[i] / top, off = fmax(low - heard, heard - high);
            worst_heard = fmax(worst_heard, off);
            if (off > 0.004) {
                CHECK(off <= 0.004, "%s, %.1f ms: %f, not %f to %f", what, static_cast<double>(i - begin) / 48.0, heard, low, high);
                return;
            }
        }
        CHECK(chip.left.size() > begin + 30000, "%s: heard", what);
    };
    Sequence s;
    s.program(0, kShaped).on(1, 60).wait(10000).end();
    advance(3);
    listen();
    void* track = start(s);
    seconds(1.0);
    compare(kShape, "in the bank");
    game_stop(track);
    advance(100);

    // The same, from inside the sequence.
    Sequence inside;
    const uint32_t hole = inside.program(0, kTone).program(0, kFlat).envelope(0, 0).at() - 3;
    inside.on(1, 60).wait(10000).end();
    if (inside.at() % 2) inside.u8(0);
    inside.set24(hole, inside.at()).points(kShape);
    listen();
    track = start(inside);
    seconds(1.0);
    compare(kShape, "in the sequence");
    game_stop(track);
    advance(100);

    Sequence adsr;  // attack, decay, hold, and what it holds
    adsr.program(0, kFlat).adsr(60, 30, 120, 16384, 0).on(1, 60).wait(10000).end();
    listen();
    track = start(adsr);
    seconds(1.0);
    compare({{0, 60, 32767}, {0, 30, 32767}, {0, 120, 16384}, {14, 0, 0}}, "ADSR");
    game_stop(track);
    advance(100);

    // Let go: 30 units, 50 ms, in a line to 0.
    Sequence off;
    off.program(0, kFlat).on(1, 60).wait(48).off(1).wait(10000).end();
    listen();
    track = start(off);
    seconds(1.0);
    size_t last = chip.left.size();
    while (last && chip.left[last - 1] == 0.0f) --last;
    size_t full = last;
    while (full && chip.left[full - 1] < 0.99 * top) --full;
    const double ms = static_cast<double>(last - full) / 48.0;
    CHECK(ms > 45.0 && ms < 55.0, "let go in %f ms", ms);
    CHECK(game_track_channels(track) == 0, "the note is over");
    game_stop(track);
    printf("envelopes: the oscillator within %.5f, heard within %.4f of what the mixer does in that step or a neighbour\n", worst, worst_heard);
}

// --- a note's end ---------------------------------------------------------------------------------------------------------------------------------
void ends() {
    open();
    // 6,400 samples at three pitches. The sequence waits for the end, and then writes that it saw it.
    for (int key : {48, 60, 67}) {
        Sequence s;
        s.program(0, kOnce).note(key, 0).reg(0x40, 77).wait(10000).end();
        listen();
        void* track = start(s);
        const double pitch = floor(4096.0 * exp2((key - 60) / 12.0)) / 4096.0, wanted = ceil(6400.0 / 80.0 / pitch);
        int steps = 0;
        while (steps < 1000 && game_port(track, 0) != 77) advance(1), ++steps;
        CHECK(steps >= wanted && steps <= wanted + 6.0, "key %d is over after %d steps, not %f", key, steps, wanted);
        advance(10);
        size_t last = chip.left.size();
        while (last && chip.left[last - 1] == 0.0f) --last;
        size_t first = 0;
        while (first < last && chip.left[first] == 0.0f) ++first;
        const double heard = static_cast<double>(last - first) / 48000.0, length = 6400.0 / kRate / pitch;
        CHECK(fabs(heard - length) < 0.004, "key %d is heard for %f s, not %f", key, heard, length);
        game_stop(track);
        advance(20);
    }
    // Pause: silent at once, goes on at the same place.
    Sequence s;
    s.program(0, kOnce).note(60, 0).reg(0x40, 77).wait(10000).end();
    void* track = start(s);
    advance(30);
    game_pause(track, 1);
    advance(5);
    listen();
    GameChannel before, after;
    game_channel(0, &before);
    advance(200);
    game_channel(0, &after);
    CHECK(loudest(chip.left) == 0.0 && before.place == after.place, "a pause: %f, %u to %u", loudest(chip.left), before.place, after.place);
    CHECK(game_port(track, 0) != 77, "a paused track doesn't go on");
    game_pause(track, 0);
    int steps = 0;
    while (steps < 1000 && game_port(track, 0) != 77) advance(1), ++steps;
    CHECK(abs(steps - 52) <= 4, "the rest takes %d steps", steps);
    game_stop(track);
    advance(20);
    // Taken away: half as loud each step, then the channel is free.
    const int free_channels = [] {
        int n = 0;
        GameChannel c;
        for (int i = 0; i < 64; ++i) game_channel(i, &c), n += c.status == 1;
        return n;
    }();
    CHECK(free_channels == 64, "%d channels are free", free_channels);
    printf("ends: the sequencer hears of them to the step, a pause keeps the place\n");
}

// --- which note has to go ----------------------------------------------------------------------------------------------------------------------------
void stealing() {
    open();
    chip.keep = false;
    std::mt19937 random(7);
    int taken = 0, refused = 0;
    for (int i = 0; i < 400; ++i) {
        const int priority = static_cast<int>(random() % 8) * 16 + 1;
        int wanted = -1;
        GameChannel best = {};
        for (int c = 0; c < 64; ++c) {
            GameChannel now;
            game_channel(c, &now);
            if (now.priority < 0) {
                wanted = c;
                break;
            }
            if (now.priority > priority) continue;
            if (wanted < 0 || now.priority < best.priority || (now.priority == best.priority && now.serial > best.serial)) wanted = c, best = now;
        }
        void* note = game_note(0, kTone, 60, 100, priority, 0);
        const int got = note ? game_note_channel(note) : -1;
        CHECK(got == wanted, "note %d of priority %d has channel %d, not %d", i, priority, got, wanted);
        taken += i >= 64 && got >= 0, refused += got < 0;
        if (random() % 4) advance(1);
    }
    CHECK(taken > 100 && refused > 20, "%d taken, %d refused", taken, refused);
    GxbAudioStats stats;
    gxb_audio_stats(&stats);
    CHECK(!stats.stuck && !stats.refused, "%u voices stuck, %u notes had to wait for one", stats.stuck, stats.refused);
    printf("stealing: %d notes took the place of the lowest and oldest, %d found none lower\n", taken, refused);
}

// --- filters ------------------------------------------------------------------------------------------------------------------------------------------
void filters() {
    double worst = 0.0;
    int count = 0;
    const auto corner = [&](const auto& gain) {  // the last frequency at which it is within 3 dB of 0 Hz
        const double half = gain(1e-4) / 2.0;
        double found = 0.0;
        for (double hz = kRate / 2.0; hz > 5.0; hz *= 0.9995) {
            if (gain(2.0 * kPi * hz / kRate) >= half) {
                found = hz;
                break;
            }
        }
        return found;
    };
    for (int row = 0; row < 128; ++row) {
        const short* k = game_cutoffs() + row * 4;
        const auto gain = [&](double w) {
            const double b0 = k[0] / 32768.0, b1 = k[1] / 32768.0, a1 = -k[2] / 32768.0, a2 = -k[3] / 32768.0;
            const double nr = b0 + b1 * cos(w), ni = b1 * sin(w), dr = 1.0 + a1 * cos(w) + a2 * cos(2.0 * w), di = a1 * sin(w) + a2 * sin(2.0 * w);
            return (nr * nr + ni * ni) / (dr * dr + di * di);
        };
        const double wanted = corner(gain), got = game_biquad(k);
        if (wanted > kRate / 2.0 - 20.0) continue;  // doesn't filter
        ++count;
        const double off = fabs(got / wanted - 1.0);
        worst = fmax(worst, off);
        CHECK(off < 0.02, "row %d: %f Hz, not %f", row, got, wanted);
    }
    const short average[8] = {4096, 4096, 4096, 4096, 4096, 4096, 4096, 4096}, none[8] = {0x7FFF}, high[8] = {16384, -16384};
    const auto gain = [&](double w) {
        double re = 0.0, im = 0.0;
        for (int i = 0; i < 8; ++i) re += cos(i * w) / 8.0, im += sin(i * w) / 8.0;
        return re * re + im * im;
    };
    double first = 5.0;
    while (gain(2.0 * kPi * first / kRate) > 0.5) first += 1.0;
    CHECK(fabs(game_fir(average) / first - 1.0) < 0.02, "an average of 8: %u Hz, not %f", game_fir(average), first);
    CHECK(!game_fir(none) && !game_fir(high) && !game_biquad(none) && !game_biquad(high), "what the chip can't do is left alone");
    // Heard: two octaves above the corner, one above, at it and far below, against the game's own filter.
    open();
    const int row = 8;
    const short* k = game_cutoffs() + row * 4;
    const double at = game_biquad(k);
    printf("filters: %d of the game's 128 keep their corner within %.2f %%. Number %d, at %.0f Hz:", count, worst * 100.0, row, at);
    for (double octave : {-2.0, 0.0, 1.0, 2.0}) {
        const int key = static_cast<int>(lround(60.0 + 12.0 * (log2(at / tone_hz(60)) + octave)));
        double level[2];
        for (int filtered = 0; filtered < 2; ++filtered) {
            Sequence s;
            s.program(0, kTone);
            if (filtered) s.cutoff(row);
            s.on(1, key).wait(10000).end();
            void* track = start(s);
            advance(30);
            listen();
            seconds(0.3);
            level[filtered] = loudest(chip.left);
            game_stop(track);
            advance(40);
        }
        const double w = 2.0 * kPi * tone_hz(key) / kRate, b0 = k[0] / 32768.0, b1 = k[1] / 32768.0, a1 = -k[2] / 32768.0, a2 = -k[3] / 32768.0;
        const auto response = [&](double x) {
            const double nr = b0 + b1 * cos(x), ni = b1 * sin(x), dr = 1.0 + a1 * cos(x) + a2 * cos(2.0 * x), di = a1 * sin(x) + a2 * sin(2.0 * x);
            return 10.0 * log10((nr * nr + ni * ni) / (dr * dr + di * di));
        };
        printf(" %.0f Hz %.1f dB (Wii %.1f)", tone_hz(key), 20.0 * log10(level[1] / level[0]), response(w));
    }
    printf("\n");
}

// --- streams ----------------------------------------------------------------------------------------------------------------------------------------
double difference(double a, double b) { return fabs(a - b); }

void streams() {
    open();
    const double top = kLevel / 32768.0 * kLoudest;
    // Five blocks, the last three round and round. The tones fit blocks, so a wrong or a late block is a jump.
    void* loop = game_stream(2, -1);
    advance(300);
    CHECK(loop && game_stream_start(loop), "a stream is ready");
    advance(10);
    listen();
    seconds(12.0);
    CHECK(!game_stream_over(loop), "a loop has no end");
    const double hz = 32000.0 * 20.0 / 640.0;
    CHECK(fabs(1200.0 * log2(frequency(chip.left, 0) / hz)) < 1.0, "%f Hz, not %f", frequency(chip.left, 0), hz);
    CHECK(loudest(chip.left) > 0.2 * top && smooth(chip.left, 0, loudest(chip.left), hz), "no jump in 12 seconds: %f", sharpest(chip.left, 0));
    const double at = game_stream_seconds(loop);
    CHECK(difference(at, 12.02) < 0.05, "it says %f s", at);
    game_stream_pause(loop, 1);
    advance(10);
    listen();
    advance(100);
    CHECK(loudest(chip.left) == 0.0 && difference(game_stream_seconds(loop), at) < 0.03, "a pause");
    game_stream_pause(loop, 0);
    advance(10);
    listen();
    seconds(1.0);
    CHECK(loudest(chip.left) > 0.2 * top && smooth(chip.left, 0, loudest(chip.left), hz), "and on");
    game_stream_stop(loop, 0);
    advance(100);
    CHECK(game_stream_over(loop), "stopped");

    for (int file : {3, 4}) {  // shorter than the ring in memory, and longer
        const double length = (file == 3 ? 5.0 : 22.0) * kStreamSamples / 32000.0;
        void* once = game_stream(file, -1);
        advance(300);
        CHECK(once && game_stream_start(once), "a stream without a loop");
        listen();
        int steps = 0;
        while (steps < 6000 && !game_stream_over(once)) advance(1), ++steps;
        CHECK(difference(steps * kStep, length) < 0.05, "over after %f s, not %f", steps * kStep, length);
        size_t last = chip.left.size(), first = 0;
        while (last && chip.left[last - 1] == 0.0f) --last;
        while (first < last && chip.left[first] == 0.0f) ++first;
        const double heard = static_cast<double>(last - first) / 48000.0;
        CHECK(difference(heard, length) < 0.01, "heard for %f s, not %f", heard, length);
        chip.left.resize(last - 400), chip.left.erase(chip.left.begin(), chip.left.begin() + static_cast<int64_t>(first) + 400);
        CHECK(smooth(chip.left, 0, loudest(chip.left), hz), "no jump in it: %f", sharpest(chip.left, 0));
    }
    // Damaged and foreign ones aren't played, and nothing waits for a file that can't be read.
    CHECK(!logged("isn't in the pack's format"), "all were good");
    void* foreign = game_stream(5, -1);
    advance(300);
    CHECK(foreign && !game_stream_start(foreign) && logged("isn't in the pack's format") == 1, "a stream of the disc's format");
    printf("streams: a loop for 12 s without a jump, the place within %.0f ms, the end where it is\n", difference(at, 12.02) * 1000.0);
}

// --- what isn't there -------------------------------------------------------------------------------------------------------------------------------
void missing() {
    open();
    log_lines.clear();
    Sequence s;
    s.program(9, 0);
    for (int i = 0; i < 5; ++i) s.on(1, 60).wait(2).off(1);
    s.program(0, 200).on(1, 60).wait(2);
    s.reg(0x40, 5).program(0, kFlat).on(2, 60).wait(10000).end();
    void* track = start(s);
    listen();
    seconds(1.0);
    CHECK(game_port(track, 0) == 5 && at_end(chip.left) > 0.1, "the track goes on, and its other notes sound");
    CHECK(logged("bank 9 isn't there") == 1, "one line for a bank that isn't there");
    game_stop(track);
    // A file of waves that can't be read, or isn't there.
    test_read_fails = true;
    CHECK(game_bank(3, bank_bytes.data(), waves.table.data()) == 3, "the tables are good");
    advance(20);
    CHECK(logged("can't be read") == 2, "%d lines for two files", logged("can't be read"));
    CHECK(!game_note(3, kTone, 60, 127, 64, 0), "a note without its wave");
    test_read_fails = false;
    game_no_bank(3);
    printf("missing banks, waves and instruments: silent, one line each, and the music goes on\n");
}

// --- damaged data -----------------------------------------------------------------------------------------------------------------------------------
Bytes damage(const Bytes& good, std::mt19937& random) {
    Bytes bad = good;
    const int changes = 1 + static_cast<int>(random() % 4);
    for (int i = 0; i < changes; ++i) {
        const size_t at = random() % bad.size();
        switch (random() % 4) {
            case 0: bad[at] = static_cast<uint8_t>(random()); break;
            case 1: bad[at] ^= static_cast<uint8_t>(1u << random() % 8); break;
            case 2: bad[at] = 0xFF; break;
            default: {
                const uint32_t value = random() % 3 ? random() % static_cast<uint32_t>(bad.size() * 2) : random();
                for (size_t j = 0; j < 4; ++j) bad[std::min(at / 4 * 4 + j, bad.size() - 1)] = static_cast<uint8_t>(value >> 8 * j);
            }
        }
    }
    return bad;
}

void damaged(int rounds) {
    open();
    chip.keep = false;
    std::mt19937 random(11);
    int good_banks = 0, good_waves = 0;
    for (int i = 0; i < rounds; ++i) {
        // Exactly as large as it is, so that a byte too far is seen.
        const Bytes one = i % 2 ? damage(bank_bytes, random) : bank_bytes, two = i % 2 ? waves.table : damage(waves.table, random);
        uint8_t* const bank = static_cast<uint8_t*>(malloc(one.size()));
        uint8_t* const table = static_cast<uint8_t*>(malloc(two.size()));
        memcpy(bank, one.data(), one.size()), memcpy(table, two.data(), two.size());
        const int made = game_bank(1, bank, table);
        if (i % 2) good_banks += made & 1;
        else good_waves += made >> 1;
        advance(10);
        for (int program = 0; program < 8; ++program) {
            for (int key : {36, 38}) game_note(1, program, key, 100, 1, 0);
        }
        advance(40);
        game_reset();
        advance(30);
        free(bank), free(table);
    }
    CHECK(good_banks < rounds / 2 && good_waves < rounds / 2, "all were taken");

    open();
    chip.keep = false;
    Sequence song;
    song.tempo(120).timebase(48).program(0, kTone).cutoff(30).adsr(10, 20, 30, 16000, 200);
    const uint32_t hole = song.open(1, 0).at() - 3;
    song.on(1, 60).wait(3).off(1).note(64, 5, 100, 0x40).note(65, 5, 100, 0x80).parameter(1, 500, 10).bus(2, 0x0752);
    song.u8(0xCB).u16(3).note(50, 2).u8(0xCC).reg(0x3, 7).add(0x3, 1);
    song.u8(0xFD);
    for (const char* p = "hi %d %s\n"; *p; ++p) song.u8(*p);
    song.u8(0).u8(3).u8(4);
    song.jump(0);
    song.set24(hole, song.at());
    song.program(0, kShaped).on(1, 50).wait(20).u8(0xF4).u24(4).u8(0xF5).u16(4).u8(0xD0).u8(1).u8(3).envelope(1, 8).on(2, 40).wait(4).u8(0xFF);
    int stopped = 0;
    log_lines.clear();
    for (int i = 0; i < rounds; ++i) {
        Bytes bytes = song.bytes;
        if (i % 4 == 3) {
            for (uint8_t& byte : bytes) byte = static_cast<uint8_t>(random());
        } else {
            bytes = damage(bytes, random);
        }
        // At the very end of memory at times, to run out of it.
        const size_t at = i % 3 ? 4096 : sizeof test_memory - bytes.size();
        memcpy(test_memory + at, bytes.data(), bytes.size());
        void* track = game_start(test_memory + at, 0);
        advance(60);
        stopped += !game_running(track);
        game_stop(track);
        advance(1);
        if (i % 50 == 49) open(), chip.keep = false;
    }
    printf("damaged: %d banks (%d still play), %d wave tables (%d), %d sequences (%d stop early, %d told of): no crash\n", rounds / 2, good_banks, rounds / 2, good_waves,
           rounds, stopped, logged("a sequence is damaged"));
}

// --- ten minutes ------------------------------------------------------------------------------------------------------------------------------------
void tempo() {
    open();
    chip.keep = false;
    // A register counts beats of 48 ticks at 120 a minute. The alarm is late by up to 6 ms, at times by 60, and at times it is
    // left out. The clock is what counts.
    Sequence s;
    s.tempo(120).timebase(48).program(0, kTone).reg(0x40, 0);
    const uint32_t again = s.at();
    s.on(1, 60, 60).wait(24).off(1).wait(24).add(0x40, 1).jump(again);
    std::mt19937 random(3);
    void* track = start(s);
    const unsigned long long begin = test_now;
    const unsigned first_step = game_steps();
    unsigned beats = 0, most = 0;
    double early = 0.0, late = 0.0, base = -1.0;
    log_lines.clear();
    while (test_now - begin < 600000000000ull) {
        test_now += 2497777 + random() % 200000 + (random() % 5 == 0 ? random() % 6000000 : 0) + (random() % 2000 == 0 ? 60000000 : 0);
        const unsigned before = game_steps();
        game_round();
        most = std::max(most, game_steps() - before);
        chip.run(4);
        const unsigned now = game_port(track, 0);
        if (now == beats) continue;
        beats = now;
        const double off = static_cast<double>(test_now - begin) / 1e9 - beats * 0.5;
        if (base < 0.0) base = off;
        early = fmin(early, off - base), late = fmax(late, off - base);
    }
    const double wanted = static_cast<double>(test_now - begin) / 1e9 / kStep, steps = game_steps() - first_step;
    CHECK(beats >= 1199 && beats <= 1200, "%u beats in 10 minutes, not 1,200", beats);
    CHECK(fabs(steps - wanted) <= 1.0, "%f steps, not %f", steps, wanted);
    printf("tempo: %u beats in 10 minutes, %.0f steps of %.1f, up to %u in one go; a beat comes at most %.1f ms early and %.1f late\n", beats, steps, wanted, most,
           -early * 1000.0, late * 1000.0);
    CHECK(logged("[audio]") >= 9, "a line a minute");
    // A hold of 5 seconds isn't caught up.
    const unsigned before = game_steps();
    test_now += 5000000000ull;
    game_round();
    CHECK(game_steps() - before == 40, "%u steps after a hold", game_steps() - before);
    game_round();
    CHECK(game_steps() - before == 41, "and then as usual: %u", game_steps() - before);
}

}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    bank_bytes = make_bank(made_up_bank(), 0);
    waves = make_waves(made_up_waves(), 0);
    const auto stream_tone = [](uint32_t channel, uint32_t i) { return static_cast<int>(lround(sin(i * 2.0 * kPi * 20.0 / 640.0) * kLevel * (channel ? 0.5 : 1.0))); };
    stream_loop = make_stream(2, 5, 2, 32000, stream_tone), stream_once = make_stream(2, 5, -1, 32000, stream_tone);
    stream_long = make_stream(2, 22, -1, 32000, stream_tone), stream_disc = stream_once;
    stream_disc[8] = 0, stream_disc[9] = 1;
    files = {{"tones.aw", waves.files[0].data(), static_cast<unsigned>(waves.files[0].size())},
             {"once.aw", waves.files[1].data(), static_cast<unsigned>(waves.files[1].size())},
             {"loop.ast", stream_loop.data(), static_cast<unsigned>(stream_loop.size())},
             {"once.ast", stream_once.data(), static_cast<unsigned>(stream_once.size())},
             {"long.ast", stream_long.data(), static_cast<unsigned>(stream_long.size())},
             {"disc.ast", stream_disc.data(), static_cast<unsigned>(stream_disc.size())}};
    test_files = files.data(), test_file_count = static_cast<int>(files.size());
    game_open();
    if (argc > 1 && !strcmp(argv[1], "long")) {
        tempo();
    } else {
        pitch();
        mixing();
        envelopes();
        ends();
        stealing();
        filters();
        streams();
        missing();
        damaged(600);
    }
    if (failures) {
        printf("%d checks failed. The end of the log:\n", failures);
        for (size_t i = log_lines.size() > 12 ? log_lines.size() - 12 : 0; i < log_lines.size(); ++i) printf("    %s\n", log_lines[i].c_str());
    }
    return failures != 0;
}

// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the CPU makes by itself: the reverb, against the sums of the Wii's mixer, and the Remote's speaker. And the small tables and
// phrases that nothing checked before.
#include <math.h>

#include <algorithm>
#include <random>
#include <utility>

#include "gxb/game_audio.h"
#include "sdk/ax/adpcm.h"
#include "stage.h"

namespace {

constexpr float kToneRate = 32028.47f;
int sine(uint32_t i, int cycles) { return static_cast<int>(lround(sin(i * 2.0 * kPi * cycles / 4096.0) * kLevel)); }
const std::vector<Point> kHold = {{0, 0, 32767}, {14, 0, 0}}, kFade = {{0, 30, 0}, {15, 0, 0}};
enum Program { kTone, kShort, kPercussion };

Bytes bank_bytes;
WaveSet waves;
std::vector<TestFile> files;

void make_sounds() {
    Bank bank;
    bank.oscillators = {{0, kHold, kFade}};
    for (int wave : {1, 2}) {
        Instrument i;
        i.oscillators = {0};
        i.keys = {{127, {{127, wave, 1.0f, 1.0f}}}};
        bank.instruments.push_back(i);
    }
    bank_bytes = make_bank(bank, 0);
    // A tone for ever, and one of 80 ms that swells and fades.
    waves = make_waves({{"tones.aw", {{1, kToneRate, 64, 0, 0, 60, [](uint32_t i) { return sine(i, 64); }},
                                      {2, kToneRate, 40, 0xFFFFFFFF, 0, 60, [](uint32_t i) { return static_cast<int>(sine(i, 64) * sin(i * kPi / 2560.0)); }}}}}, 0);
    files = {{"tones.aw", waves.files[0].data(), static_cast<unsigned>(waves.files[0].size())}};
    test_files = files.data(), test_file_count = 1;
}

void open() {
    game_reset();
    chip.keep = false;
    advance(2500);  // until the last reverb has died away
    chip.keep = true;
    CHECK(game_bank(0, bank_bytes.data(), waves.table.data()) == 3, "the made-up bank");
    advance(20);
    log_lines.clear();
}

void* start(const Sequence& sequence, uint32_t at = 0) {
    memcpy(test_memory + at, sequence.bytes.data(), sequence.at());
    return game_start(test_memory + at, 0);
}

// One voice heard on the left, and in the line that is heard on the right.
Sequence sent(int program, int line = 4, int dry = 1) {
    Sequence s;
    s.program(0, program);
    for (int i = 0; i < 6; ++i) s.bus(i, (i == 0 ? dry : i == 1 ? line : 0) << 8);
    return s;
}

GameReverb reverb() {
    GameReverb now;
    game_reverb(&now);
    return now;
}
int voices_on() {
    int count = 0;
    for (int i = 0; i < GXB_AUDIO_VOICES; ++i) count += chip.playing(i);
    return count;
}

// --- the encoder ---------------------------------------------------------------------------------------------------------------------------
void encoder() {
    const auto quality = [](bool quick, double hz, double level) {
        double signal = 0.0, noise = 0.0;
        int index = 0;
        for (uint32_t b = 0; b < 200; ++b) {
            int16_t in[64], out[64];
            uint8_t block[36];
            for (uint32_t i = 0; i < 64; ++i) in[i] = static_cast<int16_t>(level * sin(2.0 * kPi * hz * (b * 64 + i) / 32028.0) * (0.6 + 0.4 * sin((b * 64 + i) * 0.0007)));
            if (quick) gxb::adpcm_encode(in, block, index);
            else gxb::tone::encode_block(in, block);
            gxb::tone::decode_block(block, out);
            int16_t same[64];
            gxb::adpcm_decode(block, same);
            CHECK(!memcmp(out, same, sizeof same), "the two decoders differ");
            for (int i = 0; b && i < 64; ++i) signal += double(in[i]) * in[i], noise += double(in[i] - out[i]) * (in[i] - out[i]);
        }
        return 10.0 * log10(signal / noise);
    };
    for (const auto& [hz, level] : {std::pair{300.0, 3000.0}, {1500.0, 12000.0}, {5000.0, 20000.0}}) {
        const double quick = quality(true, hz, level), slow = quality(false, hz, level);
        printf("encoder: %4.0f Hz %.1f dB, the search has %.1f\n", hz, quick, slow);
        CHECK(quick > 18.0 && quick > slow - 9.0, "%.1f and %.1f dB", quick, slow);
    }
}

// --- the reverb against the mixer ----------------------------------------------------------------------------------------------------------
double at(const std::vector<double>& x, double place) {
    if (place < 0.0) return 0.0;
    const size_t whole = static_cast<size_t>(place);
    return whole + 1 < x.size() ? x[whole] + (x[whole + 1] - x[whole]) * (place - static_cast<double>(whole)) : 0.0;
}

// What the line makes of the dry sound. In the mixer's samples the taps are 5,122 and 5,127 back.
std::vector<double> line_of(const std::vector<float>& dry, double loudness) {
    std::vector<double> in(dry.size()), out(dry.size());
    for (size_t i = 0; i < dry.size(); ++i) {
        const double now = static_cast<double>(i), y = at(in, now - 5122 / kRate * 48000.0) * 0x3FFF / 0x8000 + at(in, now - 5127 / kRate * 48000.0) * 0x1000 / 0x8000;
        in[i] = dry[i] + y;
        out[i] = y * loudness;
    }
    return out;
}

void against_the_mixer() {
    CHECK(game_lines_as_built(), "the game's effect lines aren't what the reverb is made for");
    open();
    listen();
    Sequence s = sent(kShort);
    s.on(1, 60).wait(200).on(1, 67, 90).wait(20000).end();
    void* track = start(s);
    seconds(3.0);
    game_stop(track);
    const std::vector<double> wanted = line_of(chip.left, 0x7000 / 32768.0);
    // The delay is right to some milliseconds, and glides there because the voice's pitch does (ring.h): so each fifth of a second has its
    // own. Everything else is right to the noise of the encoder.
    double energy = 0.0, missing = 0.0, late = 0.0;
    for (size_t from = 4800; from + 9600 + 700 < wanted.size(); from += 9600) {
        double best = 1e9, here = 0.0;
        int best_lag = 0;
        for (size_t i = from; i < from + 9600; ++i) here += wanted[i] * wanted[i];
        for (int lag = -400; lag <= 400; ++lag) {
            double off = 0.0;
            for (size_t i = from; i < from + 9600; i += 3) {
                const double d = chip.right[static_cast<size_t>(static_cast<int>(i) + lag)] - wanted[i];
                off += d * d * 3;
            }
            if (off < best) best = off, best_lag = lag;
        }
        energy += here, missing += best;
        if (here > 0.1 && fabs(best_lag / 48.0) > fabs(late)) late = best_lag / 48.0;
    }
    const double db = 10.0 * log10(energy / missing);
    CHECK(energy > 0.5 && db > 22.0, "%.1f dB, %f", db, energy);
    CHECK(fabs(late) < 8.0, "%.1f ms late", late);
    printf("reverb: the mixer's own sums within %.1f dB, at most %+.1f ms from its place\n", db, late);

    // Which line is heard where. A line gives nothing back at once.
    const struct { int bus; bool left; } lines[] = {{3, true}, {4, false}, {5, true}, {6, false}};
    for (const auto& line : lines) {
        open();
        listen();
        Sequence one = sent(kShort, line.bus, 0);
        one.on(1, 60).wait(20000).end();
        track = start(one);
        seconds(0.14);
        CHECK(loudest(chip.left) + loudest(chip.right) == 0.0, "line %d: too early", line.bus);
        seconds(0.3);
        const double left = loudest(chip.left), right = loudest(chip.right), top = 0.4375 * kLevel / 32768.0 * kLoudest;
        CHECK(fabs((line.left ? left : right) / top - 1.0) < 0.35 && (line.left ? right : left) == 0.0, "line %d: %f and %f of %f", line.bus, left, right, top);
        game_stop(track);
    }

    // It dies away, and then nothing is left of it: no voice, and no cost.
    seconds(6.0);
    CHECK(reverb().ahead == 0 && voices_on() == 0, "%d voices, %d ahead", voices_on(), reverb().ahead);
    listen();
    seconds(0.5);
    CHECK(loudest(chip.left) + loudest(chip.right) == 0.0, "silence at the end");
}

// A sound that is cut off, and one that goes on: no click in the reverb.
void clicks() {
    open();
    listen();
    Sequence s = sent(kTone, 4, 0);
    s.on(1, 60).wait(20000).end();
    void* track = start(s);
    seconds(4.0);
    const double hz = 64.0 * kRate / 4096.0;
    const size_t half = chip.right.size() / 2;
    const double top = loudest(chip.right, half);
    // What comes back adds up to 0.5 + 0.125 of the line, whatever the phase: between 0.4 and 1.7 of the tone.
    CHECK(top > 0.02 && smooth(chip.right, half, top, hz), "a steady tone: %f of %f", sharpest(chip.right, half), top);
    game_params(track, 0.0f, 1.0f, 0.5f, 0.0f);
    seconds(0.5);
    game_params(track, 1.0f, 1.0f, 0.5f, 0.0f);
    seconds(0.5);
    game_stop(track);
    seconds(1.0);
    CHECK(sharpest(chip.right, half) < top * 0.12, "cut off: a corner of %f in %f", sharpest(chip.right, half), top);
}

// --- keeping ahead of the chip -------------------------------------------------------------------------------------------------------------
void ahead(double ppm, double minutes) {
    open();
    chip.keep = false;
    crystal = 1.0 + ppm / 1e6;
    Sequence s = sent(kTone);
    s.on(1, 60).wait(30000).off(1).wait(1);
    s.jump(0);
    void* track = start(s);
    seconds(10.0);
    const unsigned restarts = reverb().restarts;
    int least = 1 << 20, most = 0;
    std::mt19937 random(9);
    for (int i = 0; i < static_cast<int>(minutes * 60.0 / kStep); ++i) {
        advance(1);
        least = std::min(least, reverb().ahead), most = std::max(most, reverb().ahead);
        if (random() % 2000 == 0) hold(0.05);  // the thread comes late
    }
    CHECK(reverb().restarts == restarts, "it began again %u times", reverb().restarts - restarts);
    // Up to 1,600 too many are counted when the chip doesn't say where it is right after a late round.
    CHECK(least > 3200 && most < 6400, "between %d and %d samples ahead", least, most);
    printf("ahead: %+4.0f ppm for %.0f min, the thread at times 50 ms late: %d to %d samples between the chip and what is written\n", ppm, minutes, least, most);
    game_stop(track);
    crystal = 1.0;
}

void late() {
    open();
    Sequence s = sent(kTone, 4, 0);
    s.on(1, 60).wait(30000).end();
    void* track = start(s);
    seconds(2.0);
    listen();
    hold(0.24);  // the program stands still
    const size_t written = static_cast<size_t>(0.14 * 48000);  // was there already
    CHECK(loudest(chip.right) > 0.01 && loudest(chip.right, written) == 0.0, "old sound was heard again: %f", loudest(chip.right, written));
    advance(1);
    const unsigned restarts = reverb().restarts;
    hold(1.0);
    seconds(1.0);
    CHECK(reverb().restarts > restarts && abs(reverb().ahead - 3840) < 800, "%u, %d ahead", reverb().restarts - restarts, reverb().ahead);
    listen();
    seconds(1.0);
    CHECK(loudest(chip.right) > 0.01, "and then as before");
    game_stop(track);
}

void budget() {
    open();
    // 30 voices, more than are let in.
    std::vector<void*> tracks;
    for (int i = 0; i < 30; ++i) {
        Sequence s = sent(kTone);
        s.on(1, 48 + i, i < 16 ? 100 : 20).wait(30000).end();
        tracks.push_back(start(s, static_cast<uint32_t>(i) * 256));
    }
    seconds(61.0);
    CHECK(logged("voices_most=16 left_out=") >= 1 && logged("left_out=0") == 0, "no more than 16 voices");
    CHECK(reverb().allowed == 16 && logged("the reverb took") == 0, "allowed %u", reverb().allowed);
    test_look_ns = 300000;  // each look at the clock now takes longer than the reverb may
    seconds(1.2);
    test_look_ns = 0;
    CHECK(reverb().allowed <= 8 && logged("the reverb took") >= 1, "allowed %u", reverb().allowed);
    test_look_ns = 300000;
    seconds(4.0);
    test_look_ns = 0;
    CHECK(reverb().allowed == 0, "allowed %u", reverb().allowed);
    chip.keep = false;
    seconds(8.0);
    listen();
    seconds(0.2);
    CHECK(reverb().ahead == 0 && loudest(chip.left) > 0.01 && loudest(chip.right) == 0.0, "dry: %d, %f, %f", reverb().ahead, loudest(chip.left), loudest(chip.right));
    for (void* track : tracks) game_stop(track);
    printf("budget: 16 of 30 voices, and none when it takes too long\n");
}

// --- the Remote's speaker ------------------------------------------------------------------------------------------------------------------
struct Speaker {
    Table table, waves;
};
// Sounds of 16-bit samples at 6,000 Hz. `named`: with the names as in the file, otherwise as if they were addresses already.
Speaker make_speaker(const std::vector<std::vector<int16_t>>& sounds, int loop_start, int loop_end, bool named) {
    Speaker s;
    const uint32_t count = static_cast<uint32_t>(sounds.size());
    s.table.word(count), s.table.word(16), s.table.word(16 + count * 8), s.table.word(!named);
    for (uint32_t i = 0; i < count; ++i) s.table.half(i), s.table.half(127 << 8), s.table.half(20), s.table.half(0);
    for (uint32_t i = 0; i < count; ++i) s.table.word(16 + count * 12 + i * 4);
    for (uint32_t i = 0; i < count; ++i) s.table.word('C' | 'S' << 8);
    s.waves.word(0), s.waves.word(count);
    uint32_t place = 8 + count * 4;
    for (const auto& sound : sounds) s.waves.word(place), place += 12 + static_cast<uint32_t>(sound.size() + 1) / 2 * 4;
    for (const auto& sound : sounds) {
        s.waves.word(static_cast<uint32_t>(sound.size() * 2)), s.waves.word(static_cast<uint32_t>(loop_start)), s.waves.word(static_cast<uint32_t>(loop_end));
        for (int16_t x : sound) s.waves.half(static_cast<uint16_t>(x));
        s.waves.even();
    }
    return s;
}

std::vector<int16_t> beep(double hz, double seconds) {
    std::vector<int16_t> x(static_cast<size_t>(seconds * 6000));
    for (size_t i = 0; i < x.size(); ++i) x[i] = static_cast<int16_t>(12000.0 * sin(2.0 * kPi * hz * static_cast<double>(i) / 6000.0));
    return x;
}

void frames(int count) {
    for (int i = 0; i < count; ++i) game_remote_frame(), advance(7);
}

void remote() {
    open();
    static const Speaker speaker = make_speaker({beep(500.0, 0.5), beep(750.0, 0.2)}, 0, 0, false);
    static const Speaker looped = make_speaker({beep(500.0, 0.6)}, 1200, 2400, false);
    game_remote_open(speaker.table.bytes.data(), speaker.waves.bytes.data());
    advance(2);
    CHECK(game_remote_volume() == 127, "the speaker is there: %d", game_remote_volume());
    listen();
    frames(10);
    CHECK(voices_on() == 0 && loudest(chip.left) == 0.0, "no voice as long as there is nothing to hear");

    game_remote_start(0, 0);
    listen();
    frames(60);
    size_t first = 0, last = 0;
    for (size_t i = 0; i < chip.left.size(); ++i) {
        if (fabs(chip.left[i]) > 0.005) last = i, first = first ? first : i;
    }
    const std::vector<float> middle(chip.left.begin() + static_cast<long>(first) + 2000, chip.left.begin() + static_cast<long>(last) - 2000);
    const double hz = frequency(middle, 0), long_ms = static_cast<double>(last - first) / 48.0, late_ms = static_cast<double>(first) / 48.0;
    CHECK(fabs(hz / 500.0 - 1.0) < 0.002, "%f Hz, not 500", hz);
    CHECK(fabs(long_ms - 500.0) < 5.0 && late_ms < 75.0, "%f ms long, %f ms late", long_ms, late_ms);
    CHECK(loudest(chip.left) > 0.03 && loudest(chip.left) == loudest(chip.right), "%f, %f", loudest(chip.left), loudest(chip.right));
    CHECK(smooth(middle, 0, loudest(middle), 500.0 * 3.0), "a click: %f", sharpest(middle, 0));  // the model joins samples of 6,000 Hz by lines
    frames(20);
    CHECK(voices_on() == 0 && game_remote_sounds() == 0, "%d voices, %d sounds", voices_on(), game_remote_sounds());
    printf("remote: 500 Hz is %.2f, %.0f ms long, heard %.0f ms after the game began it\n", hz, long_ms, late_ms);

    // On several Remotes at once: one voice. And turned down, and off.
    const double alone = loudest(chip.left);
    for (int i = 0; i < 4; ++i) game_remote_start(i, 0);
    listen();
    frames(30);
    CHECK(voices_on() == 1 && loudest(chip.left) > 2.5 * alone, "%d voices, %f of %f", voices_on(), loudest(chip.left), alone);
    frames(60);
    gxb_volume_set(100, 100, 50);
    game_remote_start(0, 0);
    listen();
    frames(60);
    CHECK(fabs(loudest(chip.left) / alone - 0.25) < 0.02, "at 50 %%: %f of %f", loudest(chip.left), alone);
    gxb_volume_set(100, 100, 0);
    CHECK(game_remote_volume() == 0, "at 0 %% the game takes it for turned off");
    game_remote_start(0, 0);
    CHECK(game_remote_sounds() == 0, "and begins no sound");
    gxb_volume_set(100, 100, 100);

    // A loop goes on, a sound that isn't there doesn't begin, and a thread that comes late loses nothing.
    game_remote_open(looped.table.bytes.data(), looped.waves.bytes.data());
    game_remote_start(0, 0), game_remote_start(1, 7), game_remote_start(1, 1);
    CHECK(game_remote_sounds() == 1, "%d sounds", game_remote_sounds());
    frames(150);
    listen();
    frames(60);
    CHECK(loudest(chip.left) > 0.03 && fabs(frequency(chip.left, 0) - 500.0) < 2.0, "the loop: %f, %f Hz", loudest(chip.left), frequency(chip.left, 0));
    hold(0.5);
    frames(30);
    listen();
    frames(30);
    CHECK(loudest(chip.left) > 0.03, "after a hold");
    game_remote_start(0, -1);
    chip.keep = false;
    for (int i = 0; i < 40; ++i) {  // more than there is room for, begun and dropped at any time
        game_remote_start(i % 4, 0);
        frames(1 + i % 3);
    }
    CHECK(game_remote_sounds() > 20, "%d sounds", game_remote_sounds());
    game_remote_stop(200);
    frames(40);
    CHECK(voices_on() == 0 && game_remote_sounds() == 0, "stopped: %d voices, %d sounds", voices_on(), game_remote_sounds());
    game_remote_open(speaker.table.bytes.data(), speaker.waves.bytes.data());
}

// --- damage --------------------------------------------------------------------------------------------------------------------------------
Bytes damage(Bytes bytes, std::mt19937& random) {
    for (int i = 0, n = 1 + static_cast<int>(random() % 4); i < n; ++i) {
        uint8_t& byte = bytes[random() % bytes.size()];
        switch (random() % 4) {
            case 0: byte = static_cast<uint8_t>(random()); break;
            case 1: byte = 0xFF; break;
            case 2: byte ^= static_cast<uint8_t>(1u << random() % 8); break;
            default: byte = 0; break;
        }
    }
    return bytes;
}

// Each in memory of its own, so that the sanitizer sees its end. Returns whether the check took it.
template <class Follow>
int tables(const char* what, int kind, const Bytes& good, int rounds, Follow follow) {
    CHECK(game_table_good(kind, good.data(), static_cast<long>(good.size())), "%s: %s", what, log_lines.empty() ? "" : log_lines.back().c_str());
    for (size_t bytes = 0; bytes < good.size(); bytes += 4) {
        const Bytes part(good.begin(), good.begin() + static_cast<long>(bytes));
        if (game_table_good(kind, part.data(), static_cast<long>(bytes))) follow(part);
    }
    CHECK(!game_table_good(kind, nullptr, 0), "%s: nothing", what);
    std::mt19937 random(77);
    int taken = 0;
    for (int i = 0; i < rounds; ++i) {
        const Bytes bad = damage(good, random);
        if (game_table_good(kind, bad.data(), static_cast<long>(bad.size()))) follow(bad), ++taken;
    }
    return taken;
}

uint32_t word(const Bytes& b, uint32_t at) { return b.at(at) | b.at(at + 1) << 8 | b.at(at + 2) << 16 | static_cast<uint32_t>(b.at(at + 3)) << 24; }

void damaged_tables(int rounds) {
    open();
    volatile unsigned sum = 0;  // reads as the game does, with b.at() and in the sanitizer's sight
    const auto text = [&](const Bytes& b, uint32_t at) {
        while (b.at(at)) sum = sum + b[at++];
    };
    const auto named = [&](const Bytes& b) {
        for (uint32_t i = 0; i < word(b, 0); ++i) sum = sum + b.at(word(b, 4) + i * 8 + 7), text(b, word(b, word(b, 8) + i * 4));
    };
    const Speaker speaker = make_speaker({beep(500.0, 0.05), beep(750.0, 0.02)}, 20, 100, true);
    Table phrases;
    phrases.word(3), phrases.word(16), phrases.word(20), phrases.word(24), phrases.word(0x24242424), phrases.word(0x24242424), phrases.word(0x24242424);
    Table chords;
    chords.word(0), chords.name("STIC"), chords.word(0), chords.half(2), chords.half(1);
    chords.word(28), chords.word(36), chords.word(44);
    for (int i = 0; i < 4; ++i) chords.word(0x7F070400);
    chords.word(52), chords.word(64);
    for (int i = 0; i < 6; ++i) chords.word(0x05040200);
    Table remixes;
    remixes.word(2), remixes.word(0), remixes.word(0);
    for (uint32_t group = 0; group < 2; ++group) {
        remixes.word(2), remixes.word(3);
        for (int i = 0; i < 3; ++i) remixes.word(48);
        for (uint32_t track = 0; track < 2; ++track) {
            remixes.word(track);
            for (int i = 0; i < 12; ++i) remixes.word(60);
        }
    }
    int taken = 0;
    taken += tables("phrases", kGxbPhrases, phrases.bytes, rounds, [&](const Bytes& b) {
        for (uint32_t i = 0; i < word(b, 0); ++i) sum = sum + b.at(word(b, 4 + i * 4));
    });
    taken += tables("their names", kGxbPhraseNames, speaker.table.bytes, rounds, named);
    taken += tables("the Remote's sounds", kGxbSpeakerTable, speaker.table.bytes, rounds, [&](const Bytes& b) {
        if (!word(b, 12)) named(b);
    });
    taken += tables("their waves", kGxbSpeakerWaves, speaker.waves.bytes, rounds, [&](const Bytes& b) {
        for (uint32_t i = 0; i < word(b, 4); ++i) {
            const uint32_t wave = word(b, 8 + i * 4), bytes = word(b, wave);
            const int from = static_cast<int>(word(b, wave + 4)), to = static_cast<int>(word(b, wave + 8));
            if (bytes) sum = sum + b.at(wave + 12 + bytes - 1);
            if (from >= 0 && to > from) sum = sum + b.at(wave + 12 + static_cast<uint32_t>(to) * 2 - 1);
        }
    });
    taken += tables("chords", kGxbChords, chords.bytes, rounds, [&](const Bytes& b) {
        if (word(b, 0)) return;
        const uint32_t counts = word(b, 12), many = counts & 0xFFFF;
        for (uint32_t i = 0; i < many; ++i) sum = sum + b.at(word(b, 16 + i * 4) + 7);
        for (uint32_t i = many; i < many + (counts >> 16); ++i) {
            for (uint32_t up = 0; up < 8; up += 4) sum = sum + b.at(word(b, word(b, 16 + i * 4) + up) + 11);
        }
    });
    taken += tables("remixes", kGxbRemixes, remixes.bytes, rounds, [&](const Bytes& b) {
        uint32_t at = 4 + word(b, 0) * 4;
        for (uint32_t i = 0; i < word(b, 0); ++i) {
            const uint32_t tracks = word(b, at), notes = word(b, at + 4);
            at += 8 + notes * 4 + tracks * (4 + notes * 16);
            if (at > 8) sum = sum + word(b, at - 4);
        }
    });
    printf("damaged: %d small tables, %d still used: nothing outside them is read\n", rounds * 6, taken);
}

// --- phrases -------------------------------------------------------------------------------------------------------------------------------
Sequence made_up_phrase() {
    // Three parts, each a loop of notes from the chord, the scale and another part.
    Sequence p;
    p.u8(0x00).u8(0).u8(0x01).u8(kTone).u8(0x5A).u16(20000).u8(0x5D).u16(16000).u8(0x2A).u8(1);
    std::vector<uint32_t> holes;
    for (int part = 0; part < 3; ++part) p.u8(0x10).u8(part), holes.push_back(p.at()), p.u24(0);
    p.u8(0x28).u8(1).u16(200).u8(0x24);
    std::vector<uint32_t> notes;
    for (int kind = 0; kind < 4; ++kind) {
        const uint32_t list = p.at();
        if (kind < 3) p.u8(3).u8(1).u8(kind == 0 ? 2 : 0x80).u8(4).u8(1);
        notes.push_back(p.at());
        p.u8(0x70);
        if (kind < 3) p.u8(0x81 + kind).u24(list);
        else p.u8(0x84).u8(0);
        p.u8(0x90).u8(3).u8(kind).u8(1).u8(0x8A).u8(2).u8(1).u8(0x71);
    }
    for (int part = 0; part < 3; ++part) {
        p.set24(holes[static_cast<size_t>(part)], p.at());
        p.u8(0x50).u8(84).u8(0x51).u8(48).u8(0x52).u8(60).u8(0x60).u8(part).u8(0x04).u16(10).u16(20).u16(30).u16(16000).u16(100);
        const uint32_t again = p.at();
        p.u8(0x33).u16(4).u8(0x40).u24(notes[static_cast<size_t>(part)]).u8(100).u8(0x40).u24(notes[3]).u8(80).u8(0x49).u8(0x4A).u8(0x34);
        p.u8(0x68).u8(part).u8(3).u8(0x35).u24(again).u8(0x91).u8(3).u8(3).u8(2).u8(0x30).u24(again);
    }
    return p;
}

void phrases(int rounds) {
    open();
    game_phrases_open();
    const Bytes good = made_up_phrase().bytes;
    memcpy(test_memory, good.data(), good.size());
    void* phrase = game_phrase(test_memory, 0);
    listen();
    int most = 0;
    for (int i = 0; i < 60; ++i) {
        game_beat(1);
        advance(20);
        most = std::max(most, voices_on());
    }
    CHECK(most >= 4 && loudest(chip.left) > 0.02 && game_phrase_status(phrase) != 0, "a phrase in three parts: %d voices, %f", most, loudest(chip.left));
    CHECK(logged("a sequence is damaged") == 0, "%s", log_lines.empty() ? "" : log_lines.back().c_str());
    for (int i = 0; i < 200; ++i) game_beat(1);
    CHECK(game_phrase_status(phrase) == 3, "its parts go on after it: %d", game_phrase_status(phrase));
    game_phrase_stop(phrase);

    chip.keep = false;
    std::mt19937 random(4);
    int stopped = 0;
    for (int i = 0; i < rounds; ++i) {
        Bytes bytes = good;
        if (i % 4 == 3) {
            for (uint8_t& byte : bytes) byte = static_cast<uint8_t>(random() % 0xA1);
        } else {
            bytes = damage(damage(bytes, random), random);
        }
        const size_t place = i % 3 ? 4096 : sizeof test_memory - bytes.size();
        memcpy(test_memory + place, bytes.data(), bytes.size());
        phrase = game_phrase(test_memory + place, 0);
        if (!phrase) {
            CHECK(false, "no room for phrase %d", i);
            break;
        }
        for (int beat = 0; beat < 40; ++beat) game_beat(static_cast<int>(random() % 3)), advance(beat % 8 == 0);
        stopped += game_phrase_status(phrase) == 0;
        game_phrase_stop(phrase);
        advance(1);
    }
    CHECK(stopped > rounds / 20 && logged("a sequence is damaged") > 0, "%d stopped", stopped);
    printf("phrases: %d damaged ones, %d stopped early: no crash, and none that never comes back\n", rounds, stopped);
}

}  // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    make_sounds();
    game_open();
    if (argc > 1 && !strcmp(argv[1], "long")) {
        for (double ppm : {200.0, -200.0}) ahead(ppm, 20.0);
    } else {
        encoder();
        against_the_mixer();
        clicks();
        ahead(100.0, 1.0);
        late();
        remote();
        damaged_tables(2000);
        phrases(2000);
        budget();  // the last one: there is no reverb afterwards
    }
    return result();
}

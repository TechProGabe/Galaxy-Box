// SPDX-License-Identifier: GPL-3.0-or-later
//
// Makes sound data in the pack's format (docs/audio-format.md): banks, wave tables with their wave files, streams, and sequences.
// Everything in it is made up.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <functional>
#include <string>
#include <vector>

#include "hw/audio_tone.h"

using Bytes = std::vector<uint8_t>;

// --- little-endian tables -------------------------------------------------------------------------------------------------------------
struct Table {
    Bytes bytes;
    uint32_t at() const { return static_cast<uint32_t>(bytes.size()); }
    uint32_t word(uint32_t value) {
        const uint32_t where = at();
        for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<uint8_t>(value >> 8 * i));
        return where;
    }
    void half(uint32_t value) { bytes.push_back(static_cast<uint8_t>(value)), bytes.push_back(static_cast<uint8_t>(value >> 8)); }
    void number(float value) {
        uint32_t bits;
        memcpy(&bits, &value, 4);
        word(bits);
    }
    void name(const char* text) {  // as a number: the pack's tables are turned
        word(static_cast<uint32_t>(text[0]) << 24 | static_cast<uint32_t>(text[1]) << 16 | static_cast<uint32_t>(text[2]) << 8 | static_cast<uint32_t>(text[3]));
    }
    void set(uint32_t where, uint32_t value) {
        for (int i = 0; i < 4; ++i) bytes[where + static_cast<uint32_t>(i)] = static_cast<uint8_t>(value >> 8 * i);
    }
    void even() {
        while (bytes.size() % 4) bytes.push_back(0);
    }
};

struct Point { int kind, time, value; };  // of an envelope. Kinds 0 to 3: curves; 13 go to, 14 hold, 15 end

struct Oscillator {
    int target = 0;  // 0 volume, 1 pitch, 2 pan
    std::vector<Point> held, released;
    float scale = 1.0f, base = 0.0f, rate = 1.0f;
};
struct Random { int target; float base, range; };
struct Region { int velocity, wave; float volume, pitch; };
struct Key { int high; std::vector<Region> regions; };
struct Instrument {
    std::vector<int> oscillators;
    std::vector<Random> randoms;
    std::vector<Key> keys;
    float volume = 1.0f, pitch = 1.0f;
};
struct Drum { int key; Region region; int pan = 64, release = 0; };
struct Bank {
    std::vector<Oscillator> oscillators;
    std::vector<Instrument> instruments;
    std::vector<Drum> drums;  // the program after the instruments
};

inline void write_envelope(Table& to, const std::vector<Point>& points) {
    for (const Point& p : points) to.half(static_cast<uint32_t>(p.kind)), to.half(static_cast<uint32_t>(p.time)), to.half(static_cast<uint32_t>(p.value));
}

inline Bytes make_bank(const Bank& bank, uint32_t number) {
    Table t;
    t.name("IBNK"), t.word(0), t.word(number), t.word(1);
    while (t.at() < 0x20) t.word(0);
    t.name("ENVT");
    const uint32_t envelopes = t.word(0), first = t.at();
    std::vector<uint32_t> places;
    for (const Oscillator& o : bank.oscillators) {
        for (const auto* points : {&o.held, &o.released}) {
            places.push_back(t.at() - first);
            write_envelope(t, *points);
        }
    }
    t.even();
    t.set(envelopes, t.at() - first);
    t.name("OSCT");
    t.word(4 + static_cast<uint32_t>(bank.oscillators.size()) * 28), t.word(static_cast<uint32_t>(bank.oscillators.size()));
    for (size_t i = 0; i < bank.oscillators.size(); ++i) {
        const Oscillator& o = bank.oscillators[i];
        t.name("Osci"), t.word(static_cast<uint32_t>(o.target)), t.number(o.rate), t.word(places[i * 2]), t.word(places[i * 2 + 1]), t.number(o.scale), t.number(o.base);
    }
    const uint32_t count = static_cast<uint32_t>(bank.instruments.size()) + !bank.drums.empty();
    t.name("LIST"), t.word(4 + count * 4), t.word(count);
    const uint32_t list = t.at();
    for (uint32_t i = 0; i < count; ++i) t.word(0);
    const auto region = [&](const Region& r) {
        t.word(static_cast<uint32_t>(r.velocity)), t.word(static_cast<uint32_t>(r.wave)), t.number(r.volume), t.number(r.pitch);
    };
    for (uint32_t i = 0; i < bank.instruments.size(); ++i) {
        const Instrument& instrument = bank.instruments[i];
        std::vector<uint32_t> effects;
        for (const Random& r : instrument.randoms) {
            effects.push_back(t.at());
            t.name("Rand"), t.word(static_cast<uint32_t>(r.target)), t.number(r.base), t.number(r.range);
        }
        t.set(list + i * 4, t.at());
        t.name("Inst"), t.word(static_cast<uint32_t>(instrument.oscillators.size()));
        for (int o : instrument.oscillators) t.word(static_cast<uint32_t>(o));
        t.word(static_cast<uint32_t>(effects.size()));
        for (uint32_t e : effects) t.word(e);
        t.word(static_cast<uint32_t>(instrument.keys.size()));
        for (const Key& key : instrument.keys) {
            t.word(static_cast<uint32_t>(key.high) << 24), t.word(static_cast<uint32_t>(key.regions.size()));
            for (const Region& r : key.regions) region(r);
        }
        t.number(instrument.volume), t.number(instrument.pitch);
    }
    if (!bank.drums.empty()) {
        uint32_t places_of[128] = {};
        for (const Drum& drum : bank.drums) {
            places_of[drum.key] = t.at();
            t.name("Pmap"), t.number(1.0f), t.number(1.0f), t.word(static_cast<uint32_t>(drum.pan) | static_cast<uint32_t>(drum.release) << 16);
            t.word(0), t.word(1);
            region(drum.region);
        }
        t.set(list + (count - 1) * 4, t.at());
        t.name("Perc"), t.word(128);
        for (uint32_t place : places_of) t.word(place);
    }
    t.set(4, t.at());
    return t.bytes;
}

// --- waves ------------------------------------------------------------------------------------------------------------------------------
struct Wave {
    int id;
    float rate;
    uint32_t blocks, loop_block = 0xFFFFFFFF;  // no loop
    int stretch = 0, key = 60;
    std::function<int(uint32_t)> make;
};
struct WaveGroup {
    std::string file;
    std::vector<Wave> waves;
};
struct WaveSet {
    Bytes table;
    std::vector<Bytes> files;
};

inline Bytes encode(uint32_t blocks, const std::function<int(uint32_t)>& make) {
    Bytes out(blocks * 36);
    gxb::tone::encode(out.data(), blocks, make);
    return out;
}

inline WaveSet make_waves(const std::vector<WaveGroup>& groups, uint32_t number) {
    WaveSet set;
    Table t;
    t.name("WSYS"), t.word(0), t.word(number), t.word(0);
    const uint32_t archives = t.word(0), controls = t.word(0);
    t.even();
    while (t.at() < 0x20) t.word(0);
    const uint32_t count = static_cast<uint32_t>(groups.size());
    t.set(archives, t.at());
    t.name("WINF"), t.word(count);
    const uint32_t archive_list = t.at();
    for (uint32_t i = 0; i < count; ++i) t.word(0);
    t.set(controls, t.at());
    t.name("WBCT"), t.word(0), t.word(count);
    const uint32_t control_list = t.at();
    for (uint32_t i = 0; i < count; ++i) t.word(0);
    for (uint32_t i = 0; i < count; ++i) {
        const WaveGroup& group = groups[i];
        const uint32_t waves = static_cast<uint32_t>(group.waves.size());
        std::vector<uint32_t> places;
        Bytes file;
        for (const Wave& wave : group.waves) {
            places.push_back(t.at());
            t.bytes.push_back(0xFF), t.bytes.push_back(0), t.bytes.push_back(static_cast<uint8_t>(wave.key)), t.bytes.push_back(0);
            t.number(wave.rate), t.word(static_cast<uint32_t>(file.size())), t.word(wave.blocks * 36);
            const bool loop = wave.loop_block != 0xFFFFFFFF;
            t.word(loop ? 0xFFFFFFFF : 0), t.word(loop ? wave.loop_block * 64 : 0), t.word(loop ? wave.blocks * 64 : 0), t.word(wave.blocks * 64);
            t.half(static_cast<uint32_t>(wave.stretch)), t.half(0);
            const Bytes coded = wave.make ? encode(wave.blocks, wave.make) : Bytes(wave.blocks * 36);
            file.insert(file.end(), coded.begin(), coded.end());
        }
        t.set(archive_list + i * 4, t.at());
        char name[0x70] = {};
        memcpy(name, group.file.data(), group.file.size());
        t.bytes.insert(t.bytes.end(), name, name + sizeof name);
        t.word(waves);
        for (uint32_t place : places) t.word(place);
        std::vector<uint32_t> ids;
        for (const Wave& wave : group.waves) ids.push_back(t.word(i << 16 | static_cast<uint32_t>(wave.id)));
        const uint32_t control = t.at();
        t.name("C-DF"), t.word(waves);
        for (uint32_t id : ids) t.word(id);
        t.set(control_list + i * 4, t.at());
        t.name("SCNE"), t.word(0), t.word(0), t.word(control);
        set.files.push_back(file);
    }
    t.set(4, t.at());
    set.table = t.bytes;
    return set;
}

// --- streams ----------------------------------------------------------------------------------------------------------------------------
constexpr uint32_t kStreamBlock = 0x2760, kStreamSamples = kStreamBlock / 36 * 64;

// `make` has a channel and a sample, and is the same again after 64 samples. Whole blocks, as the format says.
inline Bytes make_stream(uint32_t channels, uint32_t blocks, int loop_block, int rate, const std::function<int(uint32_t, uint32_t)>& make) {
    Table t;
    t.name("STRM"), t.word(blocks * (0x20 + kStreamBlock * channels)), t.half(0), t.half(16), t.half(channels), t.half(loop_block >= 0 ? 0xFFFF : 0);
    t.word(static_cast<uint32_t>(rate)), t.word(blocks * kStreamSamples);
    t.word(loop_block >= 0 ? static_cast<uint32_t>(loop_block) * kStreamSamples : 0), t.word(blocks * kStreamSamples), t.word(kStreamBlock);
    t.number(static_cast<float>(rate));
    t.word(0x7F);
    t.bytes.resize(2048);
    const uint32_t stride = (0x20 + kStreamBlock * channels + 2047) / 2048 * 2048;
    for (uint32_t b = 0; b < blocks; ++b) {
        const uint32_t start = t.at();
        t.name("BLCK"), t.word(kStreamBlock);
        t.bytes.resize(start + 0x20);
        for (uint32_t c = 0; c < channels; ++c) {
            const Bytes coded = encode(1, [&](uint32_t i) { return make(c, i); });
            for (uint32_t i = 0; i < kStreamBlock / 36; ++i) t.bytes.insert(t.bytes.end(), coded.begin(), coded.end());
        }
        t.bytes.resize(start + stride);
    }
    return t.bytes;
}

// --- sequences: big-endian, as on the disc ----------------------------------------------------------------------------------------------
struct Sequence {
    Bytes bytes;
    uint32_t at() const { return static_cast<uint32_t>(bytes.size()); }
    Sequence& u8(int v) { return bytes.push_back(static_cast<uint8_t>(v)), *this; }
    Sequence& u16(int v) { return u8(v >> 8).u8(v); }
    Sequence& u24(uint32_t v) { return u8(static_cast<int>(v >> 16)).u16(static_cast<int>(v & 0xFFFF)); }
    Sequence& set24(uint32_t where, uint32_t v) {
        for (uint32_t i = 0; i < 3; ++i) bytes[where + i] = static_cast<uint8_t>(v >> (16 - 8 * i));
        return *this;
    }
    Sequence& midi(int v) {  // 7 bits a byte
        if (v >= 0x4000) u8(0x80 | v >> 14);
        if (v >= 0x80) u8(0x80 | (v >> 7 & 0x7F));
        return u8(v & 0x7F);
    }
    Sequence& on(int voice, int key, int velocity = 127) { return u8(key).u8(voice).u8(velocity); }
    Sequence& off(int voice) { return u8(0x80 | voice); }
    Sequence& note(int key, int ticks, int velocity = 127, int flags = 0) { return u8(key).u8(flags).u8(velocity).midi(ticks); }
    Sequence& wait(int ticks) { return u8(0xF0).midi(ticks); }
    Sequence& parameter(int which, int value, int ticks = 0) { return ticks ? u8(0xBB).u8(which).u16(value).u16(ticks) : u8(0xB9).u8(which).u16(value); }
    Sequence& open(int child, uint32_t offset) { return u8(0xC1).u8(child).u24(offset); }
    Sequence& jump(uint32_t offset) { return u8(0xC7).u24(offset); }
    Sequence& reg(int which, int value) { return u8(0xD8).u8(which).u16(value); }
    Sequence& add(int which, int value) { return u8(0xDA).u8(1).u8(which).u16(value); }
    Sequence& timebase(int v) { return reg(0x62, v); }
    Sequence& priority(int on, int release = 0) { return reg(0x6A, release << 8 | on); }
    Sequence& tempo(int v) { return u8(0xE0).u16(v); }
    Sequence& program(int bank, int number) { return u8(0xE1).u8(bank).u8(number); }
    Sequence& envelope(int which, uint32_t offset) { return u8(0xE8).u8(which).u24(offset); }
    Sequence& adsr(int attack, int decay, int hold, int sustain, int release) { return u8(0xE9).u16(attack).u16(decay).u16(hold).u16(sustain).u16(release); }
    Sequence& bus(int which, int config) { return u8(0xEA).u8(which).u16(config); }
    Sequence& cutoff(int which) { return u8(0xEB).u8(which); }
    Sequence& end() { return u8(0xFF); }
    Sequence& points(const std::vector<Point>& list) {
        for (const Point& p : list) u16(p.kind).u16(p.time).u16(p.value);
        return *this;
    }
};

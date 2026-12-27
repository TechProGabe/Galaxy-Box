// SPDX-License-Identifier: GPL-3.0-or-later
//
// Banks and wave tables are used in place, and the game trusts every offset and count in them. So each is read through once when
// it is loaded: whatever the game will follow has to lie inside. A damaged one is refused with a line in the log; its notes are
// silent, as for a bank that isn't there. And sequences, which are programs: what they may read, and how to call a stop.
#include "gxb/game_audio.h"
#include "gxb/log.h"
#include "gxb/mem.h"

#include <revolution/types.h>

#include <cstdio>

namespace {

constexpr u32 kLargest = 8 << 20;  // more than all of audio's memory
constexpr u32 name(const char (&text)[5]) {
    return static_cast<u32>(text[0]) << 24 | static_cast<u32>(text[1]) << 16 | static_cast<u32>(text[2]) << 8 | static_cast<u32>(text[3]);
}

struct File {
    const u8* base;
    u32 size;
    const char* wrong = nullptr;

    bool fail(const char* what) {
        if (!wrong) wrong = what;
        return false;
    }
    bool good() const { return !wrong; }
    bool has(u32 at, u32 bytes) { return (at % 4 == 0 && at <= size && bytes <= size - at) || fail("an offset leads out of it"); }
    u32 word(u32 at) { return has(at, 4) ? *reinterpret_cast<const u32*>(base + at) : 0; }
    // An offset that the game follows: never 0.
    u32 link(u32 at) {
        const u32 to = word(at);
        if (!to) fail("an offset is missing");
        return to;
    }
    u32 count(u32 at, u32 most) {
        const u32 n = word(at);
        return n <= most ? n : (fail("a count is too high"), 0);
    }
    void number(u32 at) {
        if ((word(at) >> 23 & 0xFF) >= 127 + 24) fail("a number is out of range");  // over 16 million, infinite or none
    }
};

// Follows an envelope as JASOscillator does: triples of kind, time and value.
void envelope(File& file, u32 start, u32 end) {
    u32 i = 0;
    for (u32 steps = 0; steps < 256; ++steps) {
        const u32 at = start + i * 6;
        if (at < start || at % 2 || at + 6 > end) break;
        const s16* point = reinterpret_cast<const s16*>(file.base + at);
        if (point[0] == 0xF || point[0] == 0xE) return;
        if (point[0] == 0xD) {
            if (point[2] < 0) break;
            if (static_cast<u32>(point[2]) <= i) return;  // back to where it has been
            i = static_cast<u32>(point[2]);
        } else {
            ++i;
        }
    }
    file.fail("an envelope has no end");
}

void effects(File& file, u32& at) {
    const u32 n = file.count(at, 16);
    at += 4;
    for (u32 i = 0; i < n && file.good(); ++i, at += 4) {
        const u32 effect = file.link(at), kind = file.word(effect);
        if (kind != name("Rand") && kind != name("Sens")) file.fail("an effect is of no known kind");
        file.number(effect + 8);
        file.number(effect + 12);
    }
}

void regions(File& file, u32& at) {
    const u32 n = file.count(at, 128);
    at += 4;
    for (u32 i = 0; i < n && file.good(); ++i, at += 16) {
        file.number(at + 8);
        file.number(at + 12);
    }
}

void bank(File& file) {
    if (file.word(0) != name("IBNK")) file.fail("not a bank");
    if (file.word(12) != 1) file.fail("not a bank of version 1");
    u32 envelopes = 0, oscillators = 0, list = 0;
    // Like the game, no further than the last of the three: what follows need not be made of parts.
    for (u32 at = 0x20; file.good() && at + 8 <= file.size && !(envelopes && oscillators && list);) {
        const u32 kind = file.word(at), size = file.word(at + 4);
        if (!file.has(at + 8, size)) break;
        if (kind == name("ENVT") && !envelopes) envelopes = at;
        if (kind == name("OSCT") && !oscillators) oscillators = at;
        if (kind == name("LIST") && !list) list = at;
        at = (at + 0xB + size) & ~3u;
    }
    if (!envelopes || !oscillators || !list) file.fail("a part is missing");
    if (!file.good()) return;

    const u32 first = envelopes + 8, end = first + file.word(envelopes + 4);
    const u32 kinds = file.count(oscillators + 8, 4096);
    for (u32 i = 0; i < kinds && file.good(); ++i) {
        const u32 at = oscillators + 12 + i * 28;
        file.number(at + 8);
        file.number(at + 20);
        file.number(at + 24);
        for (u32 which = 0; which < 2; ++which) {  // held, and after the release
            const u32 table = file.word(at + 12 + which * 4);
            if (table > end - first) file.fail("an envelope is outside its table");
            else envelope(file, first + table, end);
        }
    }
    const u32 instruments = file.count(list + 8, 0xF0);
    for (u32 i = 0; i < instruments && file.good(); ++i) {
        u32 at = file.word(list + 12 + i * 4);
        if (!at) continue;
        const u32 kind = file.word(at);
        at += 4;
        if (kind == name("Inst")) {
            const u32 used = file.count(at, 2);
            at += 4;
            for (u32 j = 0; j < used; ++j, at += 4) {
                if (file.word(at) >= kinds) file.fail("an instrument's oscillator doesn't exist");
            }
            effects(file, at);
            const u32 keys = file.count(at, 128);
            at += 4;
            for (u32 j = 0; j < keys && file.good(); ++j) regions(file, at += 4);
            file.number(at);
            file.number(at + 4);
        } else if (kind == name("Perc")) {
            const u32 drums = file.count(at, 128);
            at += 4;
            for (u32 j = 0; j < drums && file.good(); ++j, at += 4) {
                u32 drum = file.word(at);
                if (!drum) continue;
                file.number(drum + 4);
                file.number(drum + 8);
                file.has(drum + 12, 4);
                effects(file, drum += 16);
                regions(file, drum);
            }
        }
    }
}

void waves(File& file) {
    const u32 archives = file.link(0x10), groups = file.link(0x14);
    const u32 n = file.count(groups + 8, 256);
    for (u32 i = 0; i < n && file.good(); ++i) {
        const u32 archive = file.link(archives + 8 + i * 4), control = file.link(file.link(groups + 12 + i * 4) + 12);
        if (!file.has(archive, 0x74)) return;
        u32 letters = 0;
        while (letters < 0x70 && file.base[archive + letters]) ++letters;
        if (letters == 0x70) file.fail("a file name has no end");
        const u32 count = file.count(control + 4, 0xFFFF);
        for (u32 j = 0; j < count && file.good(); ++j) {
            const u32 wave = file.link(archive + 0x74 + j * 4);
            file.word(file.link(control + 8 + j * 4));
            if (!file.has(wave, 0x24)) return;
            file.number(wave + 4);
            // One in the disc's own format plays as noise at best: this is a pack without the sound converter.
            if (file.base[wave + 1] != GXB_ADPCM_FORMAT) file.fail("its waves aren't converted");
        }
    }
}

bool check(const void* data, const char* what, void (*read)(File&)) {
    File file = {static_cast<const u8*>(data), 0x20};
    if (!data) return false;
    const u32 size = file.word(4);
    if (size < 0x20 || size > kLargest) file.fail("its size can't be right");
    else file.size = size, read(file);
    if (file.good()) return true;
    gxb_log("audio: %s %u is damaged: %s. Its sounds are silent", what, static_cast<unsigned>(*reinterpret_cast<const u32*>(file.base + 8)), file.wrong);
    return false;
}

// --- the small tables. docs/audio-format.md has their layouts ---
struct Table : File {
    bool has_bytes(u32 at, u32 bytes) { return (at <= size && bytes <= size - at) || fail("an offset leads out of it"); }
    bool has_text(u32 at) {
        for (; at < size; ++at) {
            if (!base[at]) return true;
        }
        return fail("a name has no end");
    }
    u32 half(u32 at) { return has_bytes(at, 2) ? static_cast<u32>(base[at] | base[at + 1] << 8) : 0; }
};
constexpr u32 kMany = 0x4000;  // of anything

void phrases(Table& t) {
    const u32 n = t.count(0, kMany);
    for (u32 i = 0; i < n && t.good(); ++i) t.has_bytes(t.word(4 + i * 4), 1);
}

// Entries of 8 bytes, and a name for each.
void named(Table& t) {
    const u32 n = t.count(0, kMany), entries = t.word(4), names = t.word(8);
    t.has(entries, n * 8);
    for (u32 i = 0; i < n && t.good(); ++i) t.has_text(t.word(names + i * 4));
}

void speaker_table(Table& t) {
    if (!t.word(12)) named(t);  // otherwise the names are addresses by now, and it was read before
}

void chords(Table& t) {
    if (t.word(0)) return;  // the same
    if (!t.has(4, 12) || t.base[4] != 'C' || t.base[5] != 'I' || t.base[6] != 'T' || t.base[7] != 'S') return void(t.fail("not a table of chords"));
    const u32 chords = t.half(12), scales = t.half(14);
    for (u32 i = 0; i < chords && t.good(); ++i) t.has_bytes(t.link(16 + i * 4), 8);
    for (u32 i = 0; i < scales && t.good(); ++i) {
        const u32 scale = t.link(16 + (chords + i) * 4);
        t.has_bytes(t.link(scale), 12);
        t.has_bytes(t.link(scale + 4), 12);
    }
}

void remixes(Table& t) {
    const u32 groups = t.count(0, kMany);
    u32 at = 4 + groups * 4;
    for (u32 i = 0; i < groups && t.good(); ++i) {
        const u32 tracks = t.count(at, 256), notes = t.count(at + 4, kMany);
        const u32 bytes = 8 + notes * 4 + tracks * (4 + notes * 16);
        if (t.has(at, bytes)) at += bytes;
    }
}

void speaker_waves(Table& t) {
    const u32 n = t.count(4, kMany);
    for (u32 i = 0; i < n && t.good(); ++i) {
        const u32 wave = t.link(8 + i * 4), bytes = t.word(wave), start = t.word(wave + 4), end = t.word(wave + 8);
        t.has_bytes(wave + 12, bytes);
        // The game takes them for a loop if they could be one.
        if (static_cast<s32>(start) >= 0 && static_cast<s32>(end) > static_cast<s32>(start) && end > bytes / 2) t.fail("a loop is outside its wave");
    }
}

struct Range { const u8 *low, *high; };
Range arenas[2];

}  // namespace

bool gxbBankGood(const void* data) { return check(data, "bank", bank); }
bool gxbWavesGood(const void* data) { return check(data, "wave table", waves); }

bool gxbTableGood(GxbTable kind, const void* data, long bytes) {
    static const struct { const char* name; void (*read)(Table&); } kinds[] = {
        {"phrases (.bme)", phrases}, {"their names (.bmt)", named}, {"chords (.cit)", chords},
        {"notes to collect (.brs)", remixes}, {"sounds of the Remote (.bct)", speaker_table}, {"their waves (.csw)", speaker_waves}};
    Table table = {};
    table.base = static_cast<const u8*>(data);
    table.size = bytes > 0 && bytes < static_cast<long>(kLargest) ? static_cast<u32>(bytes) : 0;
    if (!data || !table.size || reinterpret_cast<uintptr_t>(data) % 4) table.fail("it isn't there");
    else kinds[kind].read(table);
    if (table.wrong) gxb_log("audio: %s: %s. Not used", kinds[kind].name, table.wrong);
    return !table.wrong;
}

bool gxbPhraseGood(unsigned command, unsigned number, const void* phrases) {
    unsigned most;
    switch (command) {
        case 0x10: case 0x11: case 0x69: case 0x84: return number < 8;   // AudMeTrack::MAX_CHILDREN
        case 0x60: case 0x68: case 0x87: return number < 64;             // AudMeTrack::NUM_REGS
        case 0x81: case 0x82: most = 16; break;                          // the arrays in setBaseNoteFrom...
        case 0x83: most = 12; break;
        default: return true;
    }
    const u8* list = static_cast<const u8*>(phrases) + number;
    return gxbSequenceHas(list, 2) && list[0] >= 1 && list[0] <= most && gxbSequenceHas(list, 2u + list[0]);
}

// A jump in a damaged sequence can lead anywhere within 16 MB. The game's memory is one or two blocks; outside is nothing.
bool gxbSequenceHas(const void* at, unsigned bytes) {
    if (!arenas[0].low) {
        for (int i = 0; i < 2; ++i) {
            void *low, *high;
            gxb_mem_arena(i ? GXB_MEM2 : GXB_MEM1, &low, &high);
            arenas[i] = {static_cast<const u8*>(low), static_cast<const u8*>(high)};
        }
    }
    const u8* p = static_cast<const u8*>(at);
    for (const Range& range : arenas) {
        if (p >= range.low && p < range.high) return bytes <= static_cast<size_t>(range.high - p);
    }
    return false;
}

int gxbSequenceBad(const char* what) {
    static unsigned char told;
    if (told < 8) ++told, gxb_log("audio: a sequence is damaged: %s. Its track stops", what);
    return -1;
}

int gxbSequenceNone(const char* language, unsigned command, unsigned number) {
    char what[80];
    snprintf(what, sizeof what, "command %02x of the %s is for number %u, which isn't there", command, language, number);
    return gxbSequenceBad(what);
}

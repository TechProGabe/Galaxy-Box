// SPDX-License-Identifier: GPL-3.0-or-later
//
// Our own lines in place of the game's (U08), see gxb/words.h. The lines are in words/, one file per language, known by the message's name.
// None of the game's sentences are here: where only a movement is wrong in a long talk, that one page or that one word is exchanged.
//
// Room: a line that isn't longer than the game's own goes where that was. A longer one goes where a message is that can never be shown
// on an Xbox (kNeverShown), or into what others have left.
#include "gxb/words.h"

#include "gxb/log.h"

namespace {

// --- the notation of our lines ---

// {3.15} is a tag without anything to carry, by its group and number. {c1} to {c9} are colors, {c0} is the usual one again.
#define A "{3.0}"
#define TRIGGER "{3.1}"
#define PAD "{3.4}"
#define RIGHT_STICK "{3.5}"
#define LEFT_STICK "{3.15}"
// Things of the game with a picture of their own
#define POINTER "{3.10}"
#define STAR_BIT "{3.11}"
#define COIN "{3.17}"
#define POINTER_2 "{3.29}"

constexpr uint8_t kWhole = 0xFF, kNoPicture = 0xFF, kRemote = 3, kCoin = 17;

struct Line {
    const char* message;
    uint8_t page;   // from 0, or kWhole
    uint8_t proof;  // a picture that the replaced part must have, by its tag's number: else it is another text than the one we know
    const char* text;
};
struct Pair {
    const char *from, *to;
};
struct Language {
    const Line* lines;
    unsigned line_count;
    const Pair* verbs;  // shake: press
    unsigned verb_count;
    const char* const* articles;  // the ones that can stand between the verb and the picture. They go
    unsigned article_count;
    const Pair* short_verbs = nullptr;  // as many as `verbs`, for the message `tight`
    const char* tight = nullptr;
};

#include "words/english.h"
#include "words/french.h"
#include "words/spanish.h"

template <typename T, unsigned N>
constexpr unsigned count_of(const T (&)[N]) { return N; }
#define LANGUAGE(name) name::kLines, count_of(name::kLines), name::kVerbs, count_of(name::kVerbs), name::kArticles, count_of(name::kArticles)
constexpr Language kLanguages[] = {{LANGUAGE(english)}, {LANGUAGE(french), french::kShortVerbs, french::kTight}, {LANGUAGE(spanish)}};
static_assert(count_of(french::kShortVerbs) == count_of(french::kVerbs), "the same verbs");

// "Shake" with the picture of a Remote behind it, which is X by now. The rest of these talks is right.
constexpr const char* kShaken[] = {
    "CoCoTwinZone_Kinopio014", "CoCoTwinZone_Kinopio015", "DesertDiskZone_Kinopio001", "FlowerRoadZone_HoneyBee000", "HeavenlyBeachZone_Penguin006",
    "HeavenlyBeachZone_Penguin028", "HeavenlyBeachZone_Penguin030", "HeavenlyBeachZone_Penguin045", "HeavenlyBeachZone_Penguin061",
    "HeavensDoorMysteriousZone_Tico007", "HeavensDoorMysteriousZone_Tico009", "HeavensDoorMysteriousZone_Tico010", "HeavensDoorSmallZone_Tico002",
    "InformationObserverFire", "InformationObserverIce", "InformationObserverSpin", "InformationObserverTeresa", "PuffballBZone_Rabbit001",
    "PuffballZone_Rabbit000", "SoramameZone_SignBoard000", "TearDropGalaxy_Penguin016", "TearDropGalaxy_Penguin019", "TeresaHouseZone_Kinopio002",
    "TeresaHouseZone_SignBoard002", "TeresaMario2DGalaxy_SignBoard002", "TeresaMario2DGalaxy_SignBoard003", "ThrowTutorialZone_Kinopio004",
};
static_assert(sizeof(kShaken) / sizeof(kShaken[0]) <= 32, "a bit for each in gxb_words()");
// They offer - or +. Both are Start here, so one is enough.
constexpr const char* kEither[] = {"AstroGalaxy_Kinopio094", "AstroGalaxy_SignBoard004", "DiskGardenZone_SignBoard001"};
constexpr uint8_t kMinus = 23, kPlus = 24;

// Nothing in our build asks for these: mail, Miis, a Wii's memory, a Nunchuk and its battery. docs/controls-and-ui.md says why.
constexpr const char* kNeverShown[] = {
    "WC24_01", "WC24_02", "WC24_03", "WC24_04", "WC24_08", "WC24_09", "WC24_10", "WC24_SENDLIMIT", "WiiMessageSending", "AllStarList_ConfirmCapture", "RFL_01",
    "RFL_02", "NAND_02", "NAND_03", "NAND_05", "NAND_06", "NAND_08", "NAND_11", "NAND_11_2", "CONT_01", "CONT_10_2", "System_FileSelect006", "System_FileSelect009",
    "System_FileSelect010", "System_FileSelect011", "System_FileSelect015", "KinopioEmergencyLetter_000", "KinopioEmergencyLetter_001",
};

// --- the messages ---

constexpr uint16_t kTag = 0x1A;
constexpr unsigned kLongest = 1024;  // of a message, in characters and parts of tags. 2 KB of the stack
enum { kLayoutTags = 1, kPageEnd = 1, kPictures = 3, kSystemTags = 255, kColor = 0 };

bool is_tag(const uint16_t* at, unsigned group, unsigned number) { return at[0] == kTag && at[1] >> 8 == group && at[2] == number; }
// How many units the character or tag is. 0: the end, or a tag that can't be
unsigned step(const uint16_t* at) {
    if (*at != kTag) return *at != 0;
    const unsigned bytes = at[1] & 0xFF;
    return bytes < 6 || bytes % 2 ? 0 : bytes / 2;
}
unsigned length_of(const uint16_t* text) {  // without the 0
    const uint16_t* at = text;
    while (const unsigned units = step(at)) at += units;
    return static_cast<unsigned>(at - text);
}

struct Out {
    uint16_t text[kLongest];
    unsigned length = 0;
    bool full = false;

    void put(uint16_t unit) {
        if (length < kLongest - 1) text[length++] = unit;
        else full = true;
    }
    void put(const uint16_t* from, unsigned units) {
        while (units--) put(*from++);
    }
    void put(const char* line) {  // in our notation, UTF-8 up to U+07FF
        while (*line) {
            const unsigned char c = static_cast<unsigned char>(*line++);
            if (c == '{') {
                if (*line == 'c') {
                    put(kTag), put(kSystemTags << 8 | 8), put(kColor), put(static_cast<uint16_t>(line[1] - '0'));
                } else {
                    unsigned group = 0, number = 0;
                    while (*line != '.') group = group * 10 + static_cast<unsigned>(*line++ - '0');
                    while (*++line != '}') number = number * 10 + static_cast<unsigned>(*line - '0');
                    put(kTag), put(static_cast<uint16_t>(group << 8 | 6)), put(static_cast<uint16_t>(number));
                }
                while (*line++ != '}') {}
            } else {
                put(c < 0x80 ? c : static_cast<uint16_t>((c & 0x1F) << 6 | (*line++ & 0x3F)));
            }
        }
    }
    void exchange(unsigned at, unsigned units, const char* with) {  // plain letters
        unsigned longer = 0;
        while (with[longer]) ++longer;
        if (length + longer >= kLongest) {
            full = true;
            return;
        }
        const unsigned rest = length - at - units;
        if (longer <= units) for (unsigned i = 0; i < rest; ++i) text[at + longer + i] = text[at + units + i];
        else for (unsigned i = rest; i--;) text[at + longer + i] = text[at + units + i];
        for (unsigned i = 0; i < longer; ++i) text[at + i] = static_cast<uint16_t>(with[i]);
        length = length - units + longer;
    }
};

// Each of these writes the whole new text. false: the text isn't as expected.

bool line_in(const uint16_t* text, const Line& line, Out* out) {
    unsigned page = 0;
    bool proven = line.proof == kNoPicture, written = false;
    const uint16_t* at = text;
    if (line.page == 0 || line.page == kWhole) out->put(line.text), written = true;
    while (const unsigned units = step(at)) {
        const bool ends = is_tag(at, kLayoutTags, kPageEnd), ours = line.page == page || line.page == kWhole;
        if (ours && is_tag(at, kPictures, line.proof)) proven = true;
        if (!ours || (ends && line.page != kWhole)) out->put(at, units);
        at += units;
        if (!ends) continue;
        ++page;
        if (line.page != page) continue;
        if (*at == '\n') out->put(*at++);
        out->put(line.text), written = true;
    }
    return proven && written;
}

struct Word {
    unsigned at = 0, length = 0;
};

bool is_letter(uint16_t c) { return (c | 32) - 'a' < 26u || (c >= 0xC0 && c < 0x250); }

bool same(const Out& out, Word word, const char* as) {  // `as` in small letters
    for (unsigned i = 0; i < word.length; ++i, ++as)
        if (!*as || (i ? out.text[word.at + i] : out.text[word.at] | 32) != static_cast<unsigned char>(*as)) return false;
    return !*as && word.length;
}

bool shake_in(const uint16_t* text, const Language& language, bool tight, Out* out) {
    const Pair* const verbs = tight ? language.short_verbs : language.verbs;
    Word last, before;  // the two words before this place, with nothing but spaces, new lines and colors between
    bool open = false, done = false;
    for (unsigned units; (units = step(text)); text += units) {
        if (is_tag(text, kPictures, kRemote)) {
            for (unsigned i = 0; i < language.article_count; ++i) {
                if (!same(*out, last, language.articles[i])) continue;
                while (last.at + last.length < out->length && out->text[last.at + last.length] == ' ') ++last.length;
                out->exchange(last.at, last.length, "");
                last = before;
                break;
            }
            for (unsigned i = 0; i < language.verb_count; ++i) {
                if (!same(*out, last, verbs[i].from)) continue;
                const uint16_t capital = static_cast<uint16_t>(out->text[last.at] & 32);
                out->exchange(last.at, last.length, verbs[i].to);
                out->text[last.at] = static_cast<uint16_t>((out->text[last.at] & ~32) | capital);
                done = true;
                break;
            }
        }
        if (is_letter(*text)) {
            if (!open) before = last, last = {out->length, 0};
            ++last.length;
            open = true;
        } else {
            open = false;
            if (*text != ' ' && *text != '\n' && !is_tag(text, kSystemTags, kColor)) last = before = {};
        }
        out->put(text, units);
    }
    return done;
}

bool either_in(const uint16_t* text, Out* out) {
    unsigned minus = kLongest;
    bool done = false;
    for (unsigned units; (units = step(text)); text += units) {
        if (is_tag(text, kPictures, kPlus) && minus != kLongest) {
            const unsigned end = out->length;
            out->length = minus;
            for (unsigned i = minus; i < end; ++i)
                if (out->text[i] == '\n') out->put(out->text[i]);
            minus = kLongest;
            done = true;
        }
        if (is_tag(text, kPictures, kMinus)) minus = out->length;
        out->put(text, units);
    }
    return done;
}

bool same_name(const char* a, const char* b) {
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}

// --- where they go ---

struct Room {
    uint16_t* at;
    unsigned units;  // with the 0
};

class Words {
public:
    explicit Words(const GxbMessages& messages) : m_(messages) {
        for (const char* name : kNeverShown) {
            uint32_t* const place = place_of(name);
            if (!place || shared(place)) continue;
            uint16_t* const text = text_at(place);
            const unsigned units = length_of(text) + 1;
            // Whoever asks for a lent one all the same gets the first unit of the first of them, a 0: no text, not a line of somebody else's
            if (!nothing_) nothing_ = text, *nothing_ = 0, leave(text + 1, units - 1);
            else leave(text, units);
            *place = offset(nothing_);
        }
    }
    uint32_t* place_of(const char* name) const {
        const int number = m_.find(m_.of, name);
        return number < 0 || static_cast<unsigned>(number) >= m_.count ? nullptr : reinterpret_cast<uint32_t*>(m_.entries + static_cast<unsigned>(number) * m_.size);
    }
    uint16_t* text_at(const uint32_t* place) const { return reinterpret_cast<uint16_t*>(m_.texts + *place); }

    bool put(uint32_t* place, const Out& out) {
        uint16_t* const old = text_at(place);
        const unsigned units = out.length + 1, there = length_of(old) + 1;
        const bool alone = !shared(place);
        uint16_t* to = old;
        if (!alone || there < units) {
            Room* best = nullptr;
            for (Room& room : rooms_)
                if (room.units >= units && (!best || room.units < best->units)) best = &room;
            if (!best) return false;
            to = best->at;
            best->at += units, best->units -= units;
            if (alone) leave(old, there);
            *place = offset(to);
        } else {
            leave(old + units, there - units);
        }
        for (unsigned i = 0; i < out.length; ++i) to[i] = out.text[i];
        to[out.length] = 0;
        return true;
    }

private:
    uint32_t offset(const uint16_t* text) const { return static_cast<uint32_t>(reinterpret_cast<const uint8_t*>(text) - m_.texts); }
    bool shared(const uint32_t* place) const {  // also if another one begins in the middle of it
        const unsigned bytes = 2 * (length_of(text_at(place)) + 1);
        for (unsigned i = 0; i < m_.count; ++i) {
            const uint32_t* const other = reinterpret_cast<const uint32_t*>(m_.entries + i * m_.size);
            if (other != place && *other - *place < bytes) return true;
        }
        return false;
    }
    void leave(uint16_t* at, unsigned units) {
        for (Room& room : rooms_) {  // neighbors become one
            if (!room.units || (room.at + room.units != at && at + units != room.at)) continue;
            if (room.at < at) at = room.at;
            units += room.units;
            room.units = 0;
        }
        Room* least = rooms_;
        for (Room& room : rooms_)
            if (room.units < least->units) least = &room;
        if (units > least->units) *least = {at, units};
    }

    const GxbMessages& m_;
    Room rooms_[64] = {};
    uint16_t* nothing_ = nullptr;
};

}  // namespace

extern "C" const char* gxb_words_lent(unsigned i) { return i < count_of(kNeverShown) ? kNeverShown[i] : nullptr; }

extern "C" unsigned gxb_words(const GxbMessages* messages, int language) {
    if (language < 0 || static_cast<unsigned>(language) >= count_of(kLanguages)) return 0;
    const Language& ours = kLanguages[language];
    Words words(*messages);
    unsigned changed = 0;
    const auto change = [&](const char* name, auto write) {
        uint32_t* const place = words.place_of(name);
        if (!place) return;
        Out out;
        if (!write(words.text_at(place), &out) || out.full) {
            gxb_log("words: %s isn't as expected and stays", name);
        } else if (!words.put(place, out)) {
            gxb_log("words: no room for ours in %s, which stays", name);
        } else {
            ++changed;
        }
    };
    // First those that are written anew: they are the longest, and what a short one leaves has room for the others
    for (unsigned i = 0; i < ours.line_count; ++i) change(ours.lines[i].message, [&](const uint16_t* text, Out* out) { return line_in(text, ours.lines[i], out); });
    // Then these from the longest to the shortest. In French each gets one letter longer, and so it finds its room where the one before it was.
    for (uint32_t done = 0;;) {
        const char* name = nullptr;
        unsigned longest = 0, which = 0;
        for (unsigned i = 0; i < count_of(kShaken); ++i) {
            const uint32_t* const place = done >> i & 1 ? nullptr : words.place_of(kShaken[i]);
            const unsigned length = place ? length_of(words.text_at(place)) + 1 : 0;
            if (length > longest) longest = length, name = kShaken[i], which = i;
        }
        if (!name) break;
        done |= 1u << which;
        const bool tight = ours.tight && same_name(name, ours.tight);
        change(name, [&](const uint16_t* text, Out* out) { return shake_in(text, ours, tight, out); });
    }
    for (const char* name : kEither) change(name, [](const uint16_t* text, Out* out) { return either_in(text, out); });
    return changed;
}

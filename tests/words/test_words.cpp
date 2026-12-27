// SPDX-License-Identifier: GPL-3.0-or-later
//
// src/port/words.cpp with messages that are made up here.
//
//   test_words                       the tests
//   test_words LANGUAGE IN OUT       changes a file of messages: count, bytes per entry, bytes of texts, then the entries, the texts and
//                                    the names, each ending in 0. OUT is as IN. run.py --pack makes these
#include "gxb/log.h"
#include "gxb/words.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

static std::vector<std::string> notes;
extern "C" void gxb_log(const char* format, ...) {
    char line[256];
    va_list list;
    va_start(list, format);
    vsnprintf(line, sizeof line, format, list);
    va_end(list);
    notes.push_back(line);
}

#define CHECK(what) ((what) ? (void)0 : (printf("%s:%d: %s\n", __FILE__, __LINE__, #what), exit(1)))

namespace {

struct File {
    std::vector<uint8_t> entries, texts;
    std::vector<std::string> names;
    unsigned size = 12;

    static int find(const void* of, const char* name) {
        const auto& names = static_cast<const File*>(of)->names;
        for (size_t i = 0; i < names.size(); ++i)
            if (names[i] == name) return static_cast<int>(i);
        return -1;
    }
    unsigned change(int language) {
        const GxbMessages m{texts.data(), entries.data(), static_cast<unsigned>(names.size()), size, find, this};
        return gxb_words(&m, language);
    }
    void add(const char* name, const std::u16string& text) {
        names.push_back(name);
        const uint32_t at = static_cast<uint32_t>(texts.size());
        entries.insert(entries.end(), reinterpret_cast<const uint8_t*>(&at), reinterpret_cast<const uint8_t*>(&at) + 4);
        entries.insert(entries.end(), 8, 0x55);
        const uint8_t* const from = reinterpret_cast<const uint8_t*>(text.c_str());
        texts.insert(texts.end(), from, from + 2 * text.size() + 2);
    }
    uint32_t at(const char* name) const {
        uint32_t place;
        const int i = find(this, name);
        CHECK(i >= 0);
        memcpy(&place, &entries[static_cast<size_t>(i) * size], 4);
        return place;
    }
    std::u16string of(const char* name) const {
        std::u16string text;
        unsigned tag = 0;  // so many units are still in one, and can be 0
        for (uint32_t from = at(name);; from += 2) {
            uint16_t c;
            CHECK(from + 2 <= texts.size());
            memcpy(&c, &texts[from], 2);
            if (!tag && !c) return text;
            if (tag) --tag;
            else if (c == 0x1A) tag = texts[from + 2] / 2u - 1;
            text += static_cast<char16_t>(c);
        }
    }
};

std::u16string tag(int group, int number, std::initializer_list<int> carried = {}) {
    std::u16string t{u'\x1A', static_cast<char16_t>(group << 8 | (6 + 2 * static_cast<int>(carried.size()))), static_cast<char16_t>(number)};
    for (const int c : carried) t += static_cast<char16_t>(c);
    return t;
}
std::u16string color(int n) { return tag(255, 0, {n}); }
const std::u16string remote = tag(3, 3), page = tag(1, 1);

bool has(const std::u16string& text, const std::u16string& part) { return text.find(part) != text.npos; }

void verbs() {
    const auto after = [](int language, const std::u16string& text) {
        File f;
        f.add("TearDropGalaxy_Penguin016", text);
        f.add("WC24_01", std::u16string(200, u'x'));
        const unsigned changed = f.change(language);
        CHECK(changed == (f.of("TearDropGalaxy_Penguin016") != text));
        CHECK(changed || (notes.size() == 1 && has(std::u16string(notes[0].begin(), notes[0].end()), u"TearDropGalaxy_Penguin016")));
        notes.clear();
        return f.of("TearDropGalaxy_Penguin016");
    };
    CHECK(after(0, color(1) + u"Shake " + color(0) + remote + u" here! Don't shake.") == color(1) + u"Press " + color(0) + remote + u" here! Don't shake.");
    CHECK(after(0, u"Go: shake" + color(0) + u"\n" + remote) == u"Go: press" + color(0) + u"\n" + remote);
    CHECK(after(0, u"By shaking the " + remote + u", or shake " + remote) == u"By pressing " + remote + u", or press " + remote);
    CHECK(after(1, color(1) + u"Secouez" + color(0) + u" la " + remote + u"!") == color(1) + u"Appuyez sur" + color(0) + u" " + remote + u"!");
    CHECK(after(1, u"en " + color(1) + u"secouant" + color(0) + u" " + color(1) + u"la" + color(0) + u" " + remote) ==
          u"en " + color(1) + u"appuyant sur" + color(0) + u" " + color(1) + color(0) + u" " + remote);
    CHECK(after(2, u"\u00A1" + color(1) + u"Agita " + color(0) + remote) == u"\u00A1" + color(1) + u"Pulsa " + color(0) + remote);
    // One message has no room for the usual words in French
    File narrow;
    narrow.add("PuffballZone_Rabbit000", u"Et " + color(1) + u"secoue" + color(0) + u" la " + remote + u" ! Agiter ta " + remote);
    CHECK(narrow.change(1) == 1 && notes.empty() && narrow.of("PuffballZone_Rabbit000") == u"Et " + color(1) + u"presse" + color(0) + u" " + remote + u" ! Presser " + remote);
    // Nothing that only looks like it
    for (const auto& text : {u"Shake it, " + remote, u"Shake" + tag(3, 0) + remote, u"Reshake " + remote, u"shaker " + remote, u"Shake " + tag(3, 5), u"Shake now " + remote, remote, std::u16string()})
        CHECK(after(0, text) == text);
}

void either() {
    const std::u16string minus = tag(3, 23), plus = tag(3, 24);
    File f;
    f.add("AstroGalaxy_Kinopio094", u"Use " + minus + u" or " + plus + u" now");
    f.add("AstroGalaxy_SignBoard004", u"Use " + minus + u"\nor " + plus + u" now");
    CHECK(f.change(0) == 2);
    CHECK(f.of("AstroGalaxy_Kinopio094") == u"Use " + plus + u" now" && f.of("AstroGalaxy_SignBoard004") == u"Use \n" + plus + u" now");
    notes.clear();
}

void lines() {
    // One page of three is ours; the others stay to the last unit
    File f;
    const std::u16string first = u"One" + color(2) + u" two" + page, last = u"\nLast" + tag(1, 0, {30}) + u" words.";
    f.add("AstroDome_Butler012", first + u"\nPoint " + remote + std::u16string(80, u'.') + page + last);
    f.add("Common_SurfingTutorial001", u"Hold " + remote + std::u16string(80, u'.'));
    f.add("Other", u"Not ours " + remote);
    const auto other = f.of("Other");
    CHECK(f.change(0) == 2 && notes.empty());
    const auto butler = f.of("AstroDome_Butler012");
    CHECK(butler.substr(0, first.size() + 1) == first + u"\n" && butler.substr(butler.size() - last.size() - page.size()) == page + last);
    CHECK(has(butler, tag(3, 5)) && !has(butler, remote));
    CHECK(has(f.of("Common_SurfingTutorial001"), tag(3, 15)) && f.of("Other") == other);
    // Again: the Remotes are gone, so it is another text
    CHECK(f.change(0) == 0 && notes.size() == 2 && f.of("AstroDome_Butler012") == butler);
    notes.clear();
    // The page isn't there, or has no Remote
    for (const auto& text : {u"Only one page " + remote, u"First " + remote + page + u"\nsecond", std::u16string()}) {
        File g;
        g.add("AstroDome_Butler012", text);
        CHECK(g.change(0) == 0 && g.of("AstroDome_Butler012") == text && notes.size() == 1);
        notes.clear();
    }
    // Other languages, and letters with accents
    File h;
    h.add("CONT_10", remote + std::u16string(120, u'.'));
    CHECK(h.change(1) == 1 && has(h.of("CONT_10"), u"branch\u00E9e") && h.of("CONT_10").substr(0, 3) == tag(1, 3));
    File k;
    k.add("CONT_10", remote + std::u16string(120, u'.'));
    CHECK(k.change(3) == 0 && k.change(-1) == 0);
}

void rooms() {
    // Too short for ours: into a message that is never shown, and then into what that leaves
    File f;
    f.add("Common_SurfingTutorial001", remote);
    f.add("CONT_10", remote + u"abc");
    f.add("SurfingLv2Galaxy_Penguin007", remote + std::u16string(20, u'.'));
    f.add("WC24_02", std::u16string(130, u'w'));
    f.add("Other", u"Stays");
    const auto before = f.texts;
    CHECK(f.change(0) == 3 && notes.empty() && f.of("Other") == u"Stays" && f.texts.size() == before.size());
    CHECK(has(f.of("Common_SurfingTutorial001"), u"Wait a bit") && has(f.of("CONT_10"), u"Plug one in"));
    // One room is enough for many that get a little longer, whatever their order
    File c;
    c.add("TearDropGalaxy_Penguin016", u"Secoue la " + remote + u" 1");
    c.add("TearDropGalaxy_Penguin019", u"Secoue la " + remote + u" 333");
    c.add("SoramameZone_SignBoard000", u"Secoue la " + remote + u" 22");
    c.add("RFL_01", std::u16string(19, u'r'));
    CHECK(c.change(1) == 3 && notes.empty() && c.of("SoramameZone_SignBoard000") == u"Appuie sur " + remote + u" 22");
    // Whoever asks for a lent one gets nothing, and the two lent ones here are one room
    File d;
    d.add("WC24_01", std::u16string(40, u'w'));
    d.add("WC24_02", std::u16string(40, u'w'));
    d.add("CONT_10", remote);
    CHECK(d.change(0) == 1 && d.of("WC24_01").empty() && d.of("WC24_02").empty() && has(d.of("CONT_10"), u"Plug one in"));
    unsigned names = 0;
    while (gxb_words_lent(names)) ++names;
    CHECK(names == 28);
    // No room at all
    File g;
    g.add("CONT_10", remote);
    CHECK(g.change(0) == 0 && notes.size() == 1 && g.of("CONT_10") == remote);
    notes.clear();
    // A text that two messages have is never written over
    File h;
    h.add("CONT_10", remote + std::u16string(120, u'.'));
    h.add("Twin", u"");
    memcpy(&h.entries[12], &h.entries[0], 4);
    h.add("RFL_01", std::u16string(120, u'r'));
    h.add("Its twin", u"");
    memcpy(&h.entries[36], &h.entries[24], 4);
    CHECK(h.change(0) == 0 && notes.size() == 1);
    notes.clear();
    h.add("RFL_02", std::u16string(120, u'r'));
    const auto twin = h.of("Twin"), rfl = h.of("RFL_01");
    CHECK(h.change(0) == 1 && h.of("Twin") == twin && h.of("RFL_01") == rfl && has(h.of("CONT_10"), u"Plug one in"));
    // A tag of 3 bytes ends the text
    File k;
    k.add("CONT_10", remote + std::u16string{u'\x1A', u'\x0303', u'.', u'.'});
    CHECK(k.change(0) == 0 && notes.size() == 1);
    notes.clear();
}

int apply(char** args) {
    FILE* in = fopen(args[2], "rb");
    CHECK(in);
    uint32_t head[3];
    CHECK(fread(head, 4, 3, in) == 3);
    File f;
    f.size = head[1];
    f.entries.resize(head[0] * head[1]);
    f.texts.resize(head[2]);
    CHECK(fread(f.entries.data(), 1, f.entries.size(), in) == f.entries.size() && fread(f.texts.data(), 1, f.texts.size(), in) == f.texts.size());
    for (uint32_t i = 0; i < head[0]; ++i) {
        std::string name;
        for (int c; (c = getc(in)) > 0;) name += static_cast<char>(c);
        f.names.push_back(name);
    }
    fclose(in);
    const unsigned changed = f.change(atoi(args[1]));
    for (const std::string& note : notes) puts(note.c_str());
    printf("%u messages changed\n", changed);
    FILE* out = fopen(args[3], "wb");
    CHECK(out);
    fwrite(head, 4, 3, out), fwrite(f.entries.data(), 1, f.entries.size(), out), fwrite(f.texts.data(), 1, f.texts.size(), out);
    fclose(out);
    return 0;
}

}  // namespace

int main(int count, char** args) {
    if (count == 4) return apply(args);
    verbs();
    either();
    lines();
    rooms();
    puts("words: OK");
}

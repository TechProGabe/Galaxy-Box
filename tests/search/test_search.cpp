// SPDX-License-Identifier: GPL-3.0-or-later
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "ask.h"
#include "gxb/names.h"

namespace {

bool same(const char* a, const char* b) { return !a || !b ? a == b : !strcmp(a, b); }

[[noreturn]] void fail(const std::string& what) {
    printf("FAILED: %s\n", what.c_str());
    exit(1);
}

struct Entry {
    const char* mObjectName;
    const char* mName;
};

// Tables made for the cases that the game's may not have: names that occur twice, one that begins another, one hash for many
template <uint32_t kCount>
void made_up(const char* const (&names)[kCount], const std::vector<std::string>& asked) {
    Entry table[kCount];
    for (uint32_t i = 0; i < kCount; ++i) table[i] = {names[i], names[i]};
    const gxb::NameIndex<kCount> whole(table);
    const gxb::PrefixIndex<kCount> begins(table);
    for (const std::string& name : asked) {
        uint32_t first = 0;
        while (first < kCount && strcmp(name.c_str(), names[first])) ++first;
        if (whole.find(table, name.c_str()) != first) fail("a made-up table, " + name);
        for (uint32_t count = 0; begins.long_enough && count <= kCount; ++count) {
            for (first = 0; first < count && strstr(name.c_str(), names[first]) != name.c_str();) ++first;
            if (begins.find(table, count, name.c_str()) != first) fail("the beginning in a made-up table, " + name);
        }
    }
}

}  // namespace

bool Answer::operator==(const Answer& o) const {
    return same(start, o.start) && same(moving, o.moving) && same(stop, o.stop) && steps == o.steps && riddle == o.riddle && in_sounds == o.in_sounds && in_any == o.in_any;
}

int main(int, char** words) {
    std::mt19937 dice(14);
    std::set<std::string> names = {""};
    std::ifstream file(words[1], std::ios::binary);
    for (std::string line; std::getline(file, line);) names.insert(line);
    const size_t in_source = names.size();

    // The tables' own names, and what is nearly the same
    std::vector<std::string> own;
    for (int i = 0; const char* name = old_side.manager_name(i); ++i) {
        if (!same(name, new_side.manager_name(i))) fail("another table of area managers");
        own.push_back(name);
    }
    const int managers = static_cast<int>(own.size());
    size_t twice = 0;
    for (int table = 0; table < 3; ++table) {
        std::set<std::string> here;
        for (int i = 0; const char* name = old_side.effect_name(table, i); ++i) {
            if (!same(name, new_side.effect_name(table, i))) fail("another table of effects");
            own.push_back(name);
            twice += !here.insert(name).second;
        }
    }
    for (const std::string& name : own) {
        names.insert(name);
        std::string upper = name, lower = name;
        for (char& c : upper) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        for (char& c : lower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        names.insert({upper, lower, " " + name, name + " ", name + "A", name + name, name + "\x81\x40"});
        for (size_t i = 0; i < name.size(); ++i) {
            names.insert(name.substr(0, i));
            names.insert(name.substr(i));
            for (const int change : {1, 0x20, 0x80}) {
                std::string other = name;
                other[i] = static_cast<char>(other[i] ^ change);
                names.insert(other.c_str());
            }
        }
    }
    for (int i = 0; i < 20000; ++i) {
        std::string name;
        for (uint32_t n = dice() % 12; n; --n) name += static_cast<char>(i % 2 ? 1 + dice() % 255 : 'A' + dice() % 3);
        names.insert(name);
    }

    size_t effects = 0, areas = 0;
    for (const std::string& name : names) {
        const Answer before = old_side.effect(name.c_str());
        if (!(before == new_side.effect(name.c_str()))) fail("the effects of " + name);
        effects += before.in_any;
        // The game asks for managers while it still makes them, so with every number of them
        for (int count = name.size() > 3 || name.empty() ? 0 : managers; count <= managers; count += count + 8 < managers ? 7 : 1) {
            const int at = old_side.manager(name.c_str(), count);
            if (at != new_side.manager(name.c_str(), count)) fail("the area manager of " + name);
            areas += count == managers && at < managers;
        }
    }
    printf("%zu names, %zu of them from the game's source: the same answers. %zu have effects, %zu an area manager; %zu names are twice in a table\n", names.size(), in_source,
           effects, areas, twice);

    const char* const twins[] = {"Twin", "Other", "Twin", "TwinA", "Othe", "Other"};
    const char* const bare[] = {"", "A", "a", "AB", "", "A"};
    const char* const collide[] = {"abAA", "abB ", "acAA", "acB ", "abAA"};  // "bA" and "c " have one hash
    std::vector<std::string> asked = {"", "A", "a", "AB", "B", "Twin", "TwinA", "TwinAB", "Twi", "twin", "Other", "Othe", "Others", "Oth", "abAA", "abB ", "acAA", "acB ", "acB", "ab"};
    made_up(twins, asked), made_up(bare, asked), made_up(collide, asked);

    // Sounds: 3,000 names of all kinds, some twice, some in a kind that isn't theirs, and some with the hash of another
    const char* const kinds[17] = {"SE_SY", "SE_PV", "SE_PM", "SE_BV", "SE_BM", "SE_OJ", "SE_AT", "SE_DM", "SE_EV", "SE_EM", "SE_SV", "SE_SM", "SE_RS", "HO", "BG", "MB", "ST"};
    size_t heard = 0, questions = 0;
    for (const int count : {0, 1, 40, 3000, 70000}) {  // the last: more than a chain can count
        std::vector<std::string> sounds;
        std::vector<const char*> texts;
        std::vector<unsigned> hashes, starts(17, 1u << 24);  // a kind that isn't there
        for (int i = 0; i < count; ++i) {
            const unsigned kind = static_cast<unsigned>(static_cast<long long>(i) * 16 / count);  // the last kind stays empty
            if (starts[kind] == 1u << 24) starts[kind] = static_cast<unsigned>(i);
            if (i && dice() % 9 == 0) sounds.push_back(sounds[dice() % sounds.size()]);
            else sounds.push_back(std::string(kinds[kind]) + "_" + std::to_string(dice() % 5000));
        }
        const auto hash = [](const std::string& name) {
            unsigned h = 0;
            for (const char c : name) h = h * 31 + static_cast<unsigned>(c);
            return h % 700 ? h : 5;  // different names with one hash
        };
        for (const std::string& name : sounds) texts.push_back(name.c_str()), hashes.push_back(hash(name));
        old_side.sounds(texts.data(), hashes.data(), count, starts.data()), new_side.sounds(texts.data(), hashes.data(), count, starts.data());
        std::vector<std::string> wanted(sounds.begin(), sounds.begin() + (count < 3000 ? count : 3000));
        for (const char* const kind : kinds) wanted.push_back(kind), wanted.push_back(std::string(kind) + "_none");
        for (const std::string& name : wanted) {
            for (const unsigned h : {hash(name), 5u, 0u}) {
                const unsigned id = old_side.sound(name.c_str(), h);
                if (id != new_side.sound(name.c_str(), h)) fail("the sound " + name);
                heard += id != ~0u, ++questions;
            }
        }
        // No such kind: the old code reads outside of its table
        for (const char* const name : {"SE_XX_1", "SE_", "", "XY_1"}) {
            if (new_side.sound(name, hash(name)) != ~0u) fail("a sound of no kind");
        }
    }
    printf("%zu questions for sounds: the same answers, %zu of them a sound\n", questions, heard);

    // Acceleration: at rest, shaken, steps without a sample or with several, and long enough to go around the ring of 128
    std::uniform_real_distribution<float> shake(-3.0f, 3.0f);
    size_t steps = 0, unbalanced = 0;
    for (int run = 0; run < 60; ++run) {
        old_side.forget(), new_side.forget();
        const bool nunchuk = run & 1;
        for (int step = 0; step < 400; ++step, ++steps) {
            float samples[16][3];
            const int count = run % 3 == 0 ? 1 : static_cast<int>(dice() % 17);
            const bool still = run % 5 == 0 || (step / 50) % 2;
            for (auto& sample : samples) {
                sample[0] = still ? 0.0f : shake(dice), sample[1] = still ? -1.0f : shake(dice), sample[2] = still ? 0.0f : shake(dice);
            }
            old_side.feed(samples, count, nunchuk), new_side.feed(samples, count, nunchuk);
            float before[9], after[9];
            const int past = static_cast<int>(dice() % 140);
            old_side.read(before, past), new_side.read(after, past);
            if (memcmp(before, after, sizeof before)) fail("the acceleration");
            if (run % 4 == 0 && step % 7) continue;  // nobody has to ask at every step
            const bool balanced = old_side.balanced();
            if (balanced != new_side.balanced() || balanced != new_side.balanced()) fail("isBalanced()");
            unbalanced += !balanced;
        }
    }
    printf("%zu steps of acceleration: the same; %zu of them not balanced\n", steps, unbalanced);
}

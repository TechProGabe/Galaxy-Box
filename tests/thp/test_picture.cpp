// SPDX-License-Identifier: GPL-3.0-or-later
//
// src/sdk/thp/picture.cpp: made-up pictures against what they should be to the last place, damaged ones, and all of that again as machine
// code of the console's CPU, on tests/console/xbox/cpu.cpp: the same bytes, how many instructions, and MMX is always left.
//   test_picture             on this computer only
//   test_picture CODE.EXE    the machine code
#include "sdk/thp/picture.h"

#include <math.h>
#include <stdio.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include "../console/xbox/cpu.h"
#include "make_thp.h"

using gxb::thp::Planes;
using make_thp::Bytes;
using make_thp::Image;

static int failures;
#define CHECK(ok, ...) \
    do { \
        if (!(ok)) ++failures, printf("%s:%d: %s: ", __FILE__, __LINE__, #ok), printf(__VA_ARGS__), printf("\n"); \
    } while (0)

namespace {

constexpr int kEdge = 64;  // bytes before and after everything, which must stay
struct Room {
    std::vector<unsigned char> all;
    int w, h;
    Room(int width, int height) : all(static_cast<size_t>(width * height * 3 / 2 + kEdge * 4), 0xA5), w(width), h(height) {}
    unsigned char* y() { return all.data() + kEdge; }
    unsigned char* u() { return y() + w * h + kEdge; }
    unsigned char* v() { return u() + w * h / 4 + kEdge; }
    Planes planes() { return {y(), u(), v(), w, w / 2}; }
    bool edges() {
        for (unsigned char* edge : {all.data(), u() - kEdge, v() - kEdge, v() + w * h / 4}) {
            for (int i = 0; i < kEdge; ++i) if (edge[i] != 0xA5) return false;
        }
        return true;
    }
};
alignas(16) unsigned char work[gxb::thp::kPictureWork];

// The Wii rounds down after adding a half less: with halves this is half a step darker than the best
void near(const char* what, const unsigned char* is, const std::vector<double>& should) {
    double worst = 0;
    for (size_t i = 0; i < should.size(); ++i) worst = std::max(worst, fabs(is[i] - std::min(255.0, std::max(0.0, should[i] - 0.5))));
    CHECK(worst < 0.505, "%s: off by up to %.3f", what, worst);
}

struct Kind { int quality, grain, interval; };
constexpr Kind kKinds[] = {{50, 0, 0}, {50, 20, 7}, {75, 0, 1}, {75, 6, 0}, {75, 20, 0}, {90, 6, 40}, {90, 20, 0}, {100, 20, 0}, {5, 6, 0}};

Bytes made(int w, int h, const Kind& k, make_thp::Exact* exact) {
    make_thp::Style style;
    style.quality = k.quality, style.interval = k.interval;
    return make_thp::picture(make_thp::scene(w, h, 1234, k.grain), style, exact);
}

// Each is damaged in another way. Three in four stay whole up to where the picture's code begins, or little would be reached.
Bytes damaged(const Bytes& good, std::mt19937& random) {
    Bytes b = good;
    const unsigned kind = random() % 8, where = random(), what = random(), count = random() % 6 + 1;
    const size_t head = 0x260;
    if (kind == 0) b.resize(where % b.size());
    else if (kind == 1) b[where % head] = static_cast<unsigned char>(what);
    else if (kind == 2) for (size_t i = head + where % (b.size() - head), n = 0; i < b.size() && n < 200; ++i, ++n) b[i] = what & 1 ? 0xFF : 0;
    else
        for (unsigned i = 0; i < count; ++i) {
            const unsigned at = random(), bits = random();
            b[head + at % (b.size() - head)] ^= static_cast<unsigned char>(1u << (bits & 7));
        }
    return b;
}

void on_this_computer() {
    for (const Kind& k : kKinds) {
        make_thp::Exact exact;
        const Bytes file = made(640, 368, k, &exact);
        Room room(640, 368);
        const char* const wrong = gxb::thp::decode_picture(file.data(), static_cast<unsigned>(file.size()), 640, 368, room.planes(), work);
        CHECK(!wrong, "quality %d, grain %d: %s", k.quality, k.grain, wrong);
        near("brightness", room.y(), exact.y), near("blue", room.u(), exact.u), near("red", room.v(), exact.v);
        CHECK(room.edges(), "it writes past the picture");
    }
    const Bytes good = made(256, 64, {75, 6, 5}, nullptr);
    std::mt19937 random(7);
    int refused = 0;
    for (int i = 0; i < 60000; ++i) {
        const Bytes bad = damaged(good, random);
        const std::vector<unsigned char> exact(bad.begin(), bad.end());  // the sanitizer sees a look past its end
        Room room(256, 64);
        refused += gxb::thp::decode_picture(exact.data(), static_cast<unsigned>(exact.size()), 256, 64, room.planes(), work) != nullptr;
        CHECK(room.edges(), "damaged picture %d is written past its end", i);
    }
    CHECK(refused > 15000 && refused < 60000, "%d of 60,000 damaged pictures were refused", refused);
    printf("pictures: %zu kinds as they should be, 60,000 damaged ones, %d of them noticed\n", std::size(kKinds), refused);
}

struct Machine {
    enum : u32 { kFile = 0x400000, kRoom = 0x500000, kWork = 0x600000, kMore = 0x610000, kStack = 0x700000, kBytes = 0x700000, kBack = 0xFE000000 };
    std::vector<u8> memory = std::vector<u8>(kBytes);
    u32 start = 0;
    u64 count = 0;
    std::string said;

    explicit Machine(const char* path) {
        std::ifstream in(path, std::ios::binary);
        const std::string exe{std::istreambuf_iterator<char>(in), {}};
        const auto at = [&](size_t place, int bytes) {
            u32 v = 0;
            memcpy(&v, exe.data() + place, static_cast<size_t>(bytes));
            return v;
        };
        const u32 pe = at(0x3C, 4), base = at(pe + 0x34, 4);
        start = base + at(pe + 0x28, 4);
        for (u32 i = 0, section = pe + 24 + at(pe + 20, 2); i < at(pe + 6, 2); ++i, section += 40) {
            memcpy(memory.data() + base + at(section + 12, 4), exe.data() + at(section + 20, 4), std::min(at(section + 16, 4), at(section + 8, 4)));
        }
    }
    // The result, or -1: a fault, or MMX was left on
    int decode(const Bytes& file, Room& room) {
        memcpy(memory.data() + kFile, file.data(), file.size());
        const u32 y = kRoom + kEdge, u = y + static_cast<u32>(room.w * room.h) + kEdge, v = u + static_cast<u32>(room.w * room.h / 4) + kEdge;
        const u32 planes[5] = {y, u, v, static_cast<u32>(room.w), static_cast<u32>(room.w / 2)};
        const float half = 5.0f;
        memcpy(memory.data() + kRoom, room.all.data(), room.all.size());
        memcpy(memory.data() + kMore, planes, sizeof planes);
        memcpy(memory.data() + kMore + 32, &half, 4);
        Cpu cpu;
        cpu.memory = memory.data(), cpu.r[ESP] = kStack - 16;
        for (const u32 argument : {u32{kMore + 32}, u32{kWork}, u32{kMore}, static_cast<u32>(room.h), static_cast<u32>(room.w), static_cast<u32>(file.size()), u32{kFile}, u32{kBack}}) {
            cpu.push(argument);
        }
        cpu.ip = start, count = 0;
        try {
            for (; cpu.ip != kBack; ++count) {
                if (count > 100000000) return said = "it doesn't end", -1;
                cpu.step();
            }
        } catch (const std::exception& fault) {
            return said = fault.what(), -1;
        }
        memcpy(room.all.data(), memory.data() + kRoom, room.all.size());
        float after;
        memcpy(&after, memory.data() + kMore + 32, 4);
        if (after != 3.5f || cpu.mmx || cpu.top || cpu.mxcsr != 0x1F80 || cpu.fcw != 0x037F) return said = "the x87 or SSE isn't as it was", -1;
        return static_cast<int>(cpu.r[EAX]);
    }
};

void on_the_console(const char* path) {
    Machine machine(path);
    const auto same = [&](const Bytes& file, int w, int h, const char* what) {
        Room here(w, h), there(w, h);
        const bool good = !gxb::thp::decode_picture(file.data(), static_cast<unsigned>(file.size()), w, h, here.planes(), work);
        const int result = machine.decode(file, there);
        CHECK(result == good, "%s: %d instead of %d; %s", what, result, good, machine.said.c_str());
        CHECK(here.all == there.all, "%s: the machine code makes another picture", what);
    };
    printf("instructions for a picture of 640 x 368:");
    for (const Kind& k : kKinds) {
        const Bytes file = made(640, 368, k, nullptr);
        same(file, 640, 368, "a good one");
        printf(" %.1fM (%zu KB)", static_cast<double>(machine.count) / 1e6, file.size() / 1024);
        CHECK(static_cast<double>(machine.count) < 2.8e6 + 90.0 * static_cast<double>(file.size()), "that is more than it was");
    }
    printf("\n");
    const Bytes good = made(256, 64, {75, 6, 5}, nullptr);
    std::mt19937 random(8);
    for (int i = 0; i < 1500; ++i) same(damaged(good, random), 256, 64, "a damaged one");
    printf("the same bytes from the machine code, 1,500 damaged pictures too; the x87 can be used after each\n");
}

}  // namespace

int main(int count, char** arguments) {
    count > 1 ? on_the_console(arguments[1]) : on_this_computer();
    if (failures) printf("%d checks failed\n", failures);
    return failures != 0;
}

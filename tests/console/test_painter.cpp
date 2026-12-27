// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the made-up pack's pictures don't show of painter.cpp: lines, points, clipping, blending against sums done by hand, threads, and
// scripts for the pad. (Textures, combiners and fog are compared with tests/nv2a/picture.h by run.py, on a picture of the game.)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "gxb/pad_script.h"
#include "gx/vp/vp_ops.h"
#include "painter.h"
#include "second.h"

namespace {

using painter::u32;
using painter::u8;
namespace vp = gxb::vp;

#define CHECK(c, ...) ((c) ? (void)0 : (printf("line %d: %s  ", __LINE__, #c), printf("" __VA_ARGS__), printf("\n"), exit(1)))

constexpr u32 kColor = 0x100000, kDepth = 0x300000;

struct Picture {
    std::vector<u8> memory = std::vector<u8>(8 << 20);
    painter::Painter p;

    explicit Picture(unsigned threads) : p(memory.data(), 8 << 20, threads) {
        const auto set = [this](u32 at, u32 v) { p.method(at, v, false); };
        set(0x0200, 640 << 16), set(0x0204, 480 << 16), set(0x0208, 0x128), set(0x020C, 2560 | 2560 << 16), set(0x0210, kColor), set(0x0214, kDepth);
        set(0x02C0, 639 << 16), set(0x02E0, 479 << 16);
        set(0x0398, 0x4B7FFFFF);                            // depth up to 16777215
        set(0x0358, 0x01010101);
        set(0x0288, 4), set(0x028C, 0x14 << 8);             // color and alpha straight from D0
        set(0x1E9C, 0), set(0x1EA0, 0);
        const u32 program[2][4] = {{0, 1 << 21 | 3 << 9 | 0x1B, 2 << 26, 0xF << 12 | 1 << 11 | 3 << 3},   // MOV oD0, v3
                                   {0, 1 << 21 | 0 << 9 | 0x1B, 2 << 26, 0xF << 12 | 1 << 11 | 0 << 3 | 1}};  // MOV oPos, v0
        for (int i = 0; i < 8; ++i) set(0x0B00 + static_cast<u32>(i) * 4, program[i / 4][i % 4]);
    }
    void set(u32 at, u32 v) { p.method(at, v, false); }
    void real(u32 at, float f) {
        u32 v;
        memcpy(&v, &f, 4);
        set(at, v);
    }
    void color(float r, float g, float b, float a) { real(0x1A30, r), real(0x1A34, g), real(0x1A38, b), real(0x1A3C, a); }
    void vertex(float x, float y, float z = 0, float w = 1) { real(0x1A00, x), real(0x1A04, y), real(0x1A08, z), real(0x1A0C, w); }
    u32 at(int x, int y) const {
        u32 v;
        memcpy(&v, &memory[kColor + static_cast<u32>(y * 640 + x) * 4], 4);
        return v;
    }
    int count(u32 v) const {
        int n = 0;
        for (int i = 0; i < 640 * 480; ++i) n += at(i % 640, i / 640) == v;
        return n;
    }
};

void lines_and_points() {
    Picture p(1);
    p.set(0x0380, 8);  // one pixel thick
    p.set(0x17FC, 2), p.color(1, 1, 1, 1), p.vertex(10, 20.5f), p.vertex(30, 20.5f), p.set(0x17FC, 0);
    CHECK(p.count(~0u) == 20, "%d", p.count(~0u));
    CHECK(p.at(10, 20) == ~0u && p.at(29, 20) == ~0u);
    p.set(0x043C, 4 * 8);
    p.set(0x17FC, 1), p.color(1, 0, 0, 1), p.vertex(100, 100), p.set(0x17FC, 0);
    CHECK(p.count(0xFFFF0000) == 16 && p.at(98, 98) == 0xFFFF0000 && p.at(101, 101) == 0xFFFF0000, "%d", p.count(0xFFFF0000));
    CHECK(p.p.notes.empty(), "%s", p.p.notes.begin()->first.c_str());
}

void blending() {
    Picture p(1);
    const auto quad = [&](float r, float g, float b, float a) {
        p.set(0x17FC, 8), p.color(r, g, b, a);
        p.vertex(0, 0), p.vertex(8, 0), p.vertex(8, 8), p.vertex(0, 8), p.set(0x17FC, 0);
    };
    quad(1, 0.4f, 0, 1);
    CHECK(p.at(3, 3) == 0xFFFF6600, "%08x", p.at(3, 3));
    p.set(0x0304, 1), p.set(0x0344, 0x302), p.set(0x0348, 0x303), p.set(0x0350, 0x8006);
    quad(0, 0, 1, 0.2f);  // 51 of 255
    CHECK(p.at(3, 3) == 0xD6CC5233, "%08x", p.at(3, 3));
    CHECK(p.count(0xD6CC5233) == 64);  // no pixel twice where the two triangles meet
}

// A triangle with one or two corners behind the eye, against the sum for each pixel.
void clipping() {
    const double corners[3][3][3] = {{{100, 100, 1}, {5000, 2000, 10}, {400, -300, -1}}, {{320, 240, 1}, {-900, 100, -2}, {700, -4000, -3}},
                                     {{-1e7, 300, 1}, {1e7, 0, 1}, {320, 1e7, 1}}};
    for (const auto& c : corners) {
        Picture p(1);
        p.set(0x17FC, 5), p.color(1, 1, 1, 1);
        for (const auto& v : c) p.vertex(static_cast<float>(v[0] / v[2]), static_cast<float>(v[1] / v[2]), 0, static_cast<float>(v[2]));
        p.set(0x17FC, 0);
        const auto turn = [](const double* a, const double* b, double x, double y) {
            return x * (a[1] * b[2] - a[2] * b[1]) - y * (a[0] * b[2] - a[2] * b[0]) + (a[0] * b[1] - a[1] * b[0]);
        };
        const double whole = c[0][0] * (c[1][1] * c[2][2] - c[1][2] * c[2][1]) - c[0][1] * (c[1][0] * c[2][2] - c[1][2] * c[2][0]) +
                             c[0][2] * (c[1][0] * c[2][1] - c[1][1] * c[2][0]);
        int wrong = 0, inside = 0;
        for (int y = 0; y < 480; ++y) {
            for (int x = 0; x < 640; ++x) {
                bool in = true;
                for (int i = 0; i < 3; ++i) in = in && turn(c[(i + 1) % 3], c[(i + 2) % 3], x + 0.5, y + 0.5) / whole > 0;
                inside += in;
                wrong += in != (p.at(x, y) == ~0u);
            }
        }
        CHECK(inside > 1000 && wrong < 700, "%d of %d", wrong, inside);  // the edges, where places are rounded to sixteenths
    }
}

// A wall at depth 1000 and a shadow's volume counted against it, as src/sdk/gx does it: only what is hidden changes the count.
void stencil() {
    Picture p(1);
    const auto quad = [&](float left, float right, float z, float alpha) {
        p.set(0x17FC, 8), p.color(1, 1, 1, alpha);
        p.vertex(left, 0, z), p.vertex(right, 0, z), p.vertex(right, 8, z), p.vertex(left, 8, z), p.set(0x17FC, 0);
    };
    const auto count = [&](int x) { return p.memory[kDepth + static_cast<u32>(x) * 4]; };
    const auto depth = [&](int x) {
        u32 v;
        memcpy(&v, &p.memory[kDepth + static_cast<u32>(x) * 4], 4);
        return v >> 8;
    };
    p.set(0x030C, 1), p.set(0x035C, 1), p.set(0x0354, 0x207);
    quad(0, 32, 1000, 1);
    CHECK(depth(4) == 1000 && count(4) == 0);
    p.set(0x0290, 1), p.set(0x032C, 1), p.set(0x0360, 0x0F), p.set(0x0364, 0x207), p.set(0x0368, 0), p.set(0x036C, 255);
    p.set(0x0370, 0x1E00), p.set(0x0374, 0x8507), p.set(0x0378, 0x1E00), p.set(0x0354, 0x201), p.set(0x035C, 0), p.set(0x0358, 0);
    quad(0, 16, 2000, 1), quad(8, 16, 2000, 1), quad(16, 24, 500, 1);
    CHECK(count(4) == 1 && count(12) == 2 && count(20) == 0 && depth(4) == 1000, "%d %d %d", count(4), count(12), count(20));
    p.set(0x0374, 0x8508), quad(0, 8, 2000, 1), quad(16, 24, 2000, 1);
    CHECK(count(4) == 0 && count(20) == 15, "%d %d", count(4), count(20));  // below nothing, and only the mask's bits
    p.set(0x0300, 1), p.set(0x033C, 0x204), p.set(0x0340, 128), quad(24, 32, 2000, 0.25f);
    CHECK(count(28) == 0);  // the alpha test comes first
    p.set(0x0300, 0), p.set(0x0354, 0x207), p.set(0x0364, 0x205), p.set(0x0374, 0x1E00), p.set(0x0378, 0), p.set(0x0358, 0x01010101);
    const u32 before = p.at(4, 0);
    p.set(0x17FC, 8), p.color(1, 0, 0, 1);
    p.vertex(0, 0, 0), p.vertex(32, 0, 0), p.vertex(32, 8, 0), p.vertex(0, 8, 0), p.set(0x17FC, 0);
    CHECK(p.at(4, 0) == before && p.at(12, 0) == 0xFFFF0000 && p.at(20, 0) == 0xFFFF0000 && p.at(28, 0) == before && count(12) == 0);
    CHECK(p.p.notes.empty(), "%s", p.p.notes.begin()->first.c_str());
    p.set(0x17FC, 8), p.set(0x1D70, 1), p.set(0x17FC, 0), p.set(0x1D70, 1);
    CHECK(p.p.notes.size() == 1 && p.p.notes.begin()->second == 1);  // a fence inside a primitive
}

void threads() {
    std::vector<u8> first;
    for (const unsigned n : {1u, 2u, 7u}) {
        Picture p(n);
        p.set(0x0304, 1), p.set(0x0344, 0x302), p.set(0x0348, 0x303), p.set(0x0350, 0x8006);
        p.set(0x030C, 1), p.set(0x035C, 1), p.set(0x0354, 0x206);
        u32 r = 1;
        const auto next = [&r](float most) { return r = r * 1664525 + 1013904223, static_cast<float>(r >> 8) / 16777216.0f * most; };
        for (int i = 0; i < 60; ++i) {
            p.set(0x17FC, 5);
            for (int k = 0; k < 30; ++k) {
                const float red = next(1), green = next(1), blue = next(1), alpha = next(1), x = next(640), y = next(480), z = next(16777215);
                p.color(red, green, blue, alpha), p.vertex(x, y, z, 0.5f + next(4));
            }
            p.set(0x17FC, 0);
        }
        if (first.empty()) first = p.memory;
        CHECK(first == p.memory, "with %u threads", n);
        CHECK(p.p.pixels > 1000000);
    }
}

void scripts() {
    static pad_script::Script<8> s;
    std::string asked;
    bool ready = false;
    int told = 0;
    const auto at = [&](int now) {
        return s.at(now, [](const char* place) { return strcmp(place, "title") ? -1 : 300; },
                    [&](const char* name, int scenario) { return asked = name + std::to_string(scenario), ready; }, [&] { ++told; }, [&] { told += 100; },
                    [&] { told += 1000; }, [&] { told += 10000; }, [&] { told += 100000; });
    };
    CHECK(s.read("# what\n1.5 press A START\r\n\ntitle+0.5 release A # and so on\ntitle tap B\n2 stick left -1 0.5\nnever press X"));
    CHECK(at(89).buttons == 0 && at(90).buttons == 0x10010 && at(119).stick[0][0] == 0 && at(120).stick[0][0] == -1);
    CHECK(at(299).buttons == 0x10010 && at(300).buttons == 0x30010 && at(305).buttons == 0x30010 && at(306).buttons == 0x10010);
    CHECK(at(330).buttons == 0x10 && at(9999).stick[0][1] == 0.5f);
    CHECK(s.read("1 press A B\n2 tap A") && at(119).buttons == 0x30000 && at(120).buttons == 0x20000 && at(121).buttons == 0x20000);  // held: up first
    CHECK(at(122).buttons == 0x30000 && at(127).buttons == 0x30000 && at(128).buttons == 0x20000);
    CHECK(s.read("title+30f press A\n1 stage SomeGalaxy 3\n2 press B") && at(59).buttons == 0 && asked.empty());
    CHECK(at(60).buttons == 0 && asked == "SomeGalaxy3" && at(400).buttons == 0);  // the later lines wait with it
    CHECK((ready = true) && at(401).buttons == 0x30000);
    CHECK(s.read("1 state\n1+2 press A") == false && s.read("1 state") && at(59).buttons == 0 && !told && at(60).buttons == 0 && at(61).buttons == 0 && told == 1);
    CHECK(s.read("1 whole") && at(59).buttons == 0 && told == 1 && at(60).buttons == 0 && at(61).buttons == 0 && told == 101);
    CHECK(s.read("1 miss") && at(59).buttons == 0 && told == 101 && at(60).buttons == 0 && at(61).buttons == 0 && told == 1101);
    CHECK(!s.read("1 miss A"));
    CHECK(s.read("1 slow") && at(59).buttons == 0 && told == 1101 && at(60).buttons == 0 && at(61).buttons == 0 && told == 11101 && !s.read("1 slow A"));
    CHECK(s.read("1 star") && at(59).buttons == 0 && told == 11101 && at(60).buttons == 0 && at(61).buttons == 0 && told == 111101 && !s.read("1 star A"));
    for (const char* bad : {"1 press", "1 state now", "1 whole now", "1", "1 press Q", "x+ press A", "1 stick up 0 0", "1 stick left 0 2", "1 hold A", "-1 press A", "1s press A",
                            "1 stage X", "1 stage X 0", "1 stage X 12"}) {
        CHECK(!s.read(bad) && s.bad == 1, "%s", bad);
    }
}

// Textures that move another's place, and formats that a program's own pictures seldom have: as tests/nv2a/picture.h draws them.
void bends() {
    constexpr u32 kTexels = 0x500000, kSwizzled = 0x600000;
    std::vector<u8> memory(64 << 20);
    std::mt19937 random(5);
    for (u32 i = 0; i < 0x40000; ++i) memory[kTexels + i] = static_cast<u8>(random()), memory[kSwizzled + i] = static_cast<u8>(random());
    painter::Painter p(memory.data(), 64 << 20, 2);
    Second second(memory.data());
    const auto set = [&](u32 at, u32 v) { p.method(at, v, false), second.method(at, v, false); };
    const auto real = [&](u32 at, float f) {
        u32 v;
        memcpy(&v, &f, 4);
        set(at, v);
    };
    set(0x0200, 640 << 16), set(0x0204, 480 << 16), set(0x0208, 0x128), set(0x020C, 2560 | 2560 << 16), set(0x0210, kColor), set(0x0214, kDepth);
    set(0x02C0, 639 << 16), set(0x02E0, 479 << 16), set(0x0358, 0x01010101), set(0x029C, 0x2601);
    for (const u32 off : {0x02A4u, 0x0300u, 0x0304u, 0x0308u, 0x030Cu, 0x032Cu, 0x035Cu, 0x17BCu}) set(off, 0);
    real(0x0394, 0), real(0x0398, 16777215);
    set(0x1E94, 6), set(0x1E98, 0), set(0x1E9C, 0), set(0x1EA0, 0);
    for (u32 i = 0; i < 4; ++i) {  // oPos = v0, oT0 to oT2 = v9 to v11
        u32 words[4];
        vp::Insn in = {};
        in.mac = vp::MAC_MOV, in.s[0] = vp::V(static_cast<int>(i ? 8 + i : 0));
        in.out = static_cast<u8>(i ? vp::O_T0 + i - 1 : vp::O_POS), in.omask = vp::MXYZW;
        vp::encode(in, words);
        for (u32 k = 0; k < 4; ++k) set(0x0B00 + i * 16 + k * 4, words[k] | (i == 3 && k == 3));
    }
    set(0x0260, 0), set(0x0AA0, 0), set(0x0AC0, 0), set(0x1E40, 0), set(0x1E60, 1), set(0x0A60, 0), set(0x0A80, 0), set(0x1E20, 0), set(0x1E24, 0);

    struct Case {
        const char* name;
        u32 modes, shown, format, filter;  // of unit 0; the others read an A8R8G8B8 of 32 x 32
    } const cases[] = {
        {"linear A4R4G4B4", 1, 0, 0x00011D29, 0x02022000},
        {"P8", 1, 0, 0x05510B29, 0x01012000},
        {"P8, between texels", 1, 0, 0x05510B29, 0x02022000},
        {"linear Y8", 1, 0, 0x00011329, 0x01012000},
        {"linear A8", 1, 0, 0x00011F29, 0x02022000},
        {"linear G8B8", 1, 0, 0x00011729, 0x02022000},
        {"swizzled G8B8", 1, 0, 0x05512829, 0x02022000},
        {"signed", 1, 0, 0x05510629, 0xF2022000},
        {"bent, nearest texel", 1 | 6 << 5, 1, 0x05512829, 0x01012000},
        {"bent, between texels", 1 | 6 << 5, 1, 0x05510629, 0x02022000},
        {"bent by a linear one", 1 | 6 << 5, 1, 0x00011729, 0x02022000},
        {"bent by signed texels", 1 | 6 << 5, 1, 0x05510629, 0xF2022000},
        {"two dot products", 1 | 0x11 << 5 | 9 << 10, 2, 0x05510629, 0x02022000},
    };
    for (const Case& c : cases) {
        for (u32 u = 0; u < 4; ++u) {
            const u32 o = 0x1B00 + u * 64;
            set(o + 0x0C, c.modes >> u * 5 & 31 ? 0x4003FFC0 : 0);
            set(o, u ? kSwizzled : kTexels), set(o + 4, u ? 0x05560629 : c.format), set(o + 8, 0x00030101);
            set(o + 0x20, kSwizzled + 0x8000);
            set(o + 0x10, 128 << 16), set(o + 0x14, u ? 0x02062000 : c.filter), set(o + 0x1C, 32 << 16 | 32);  // a bent one has smaller levels
            if (!u) continue;
            const float bend[4] = {0.31f, -0.07f, 0.11f, 0.23f};
            for (u32 i = 0; i < 4; ++i) real(o + 0x28 + i * 4, bend[i]);
        }
        set(0x1E70, c.modes), set(0x1E78, 0), set(0x1E74, 0x11);
        set(0x0288, 8 + c.shown), set(0x028C, (0x18 + c.shown) << 8);
        for (u32 i = 0; i < 640 * 480; ++i) memcpy(&memory[kColor + i * 4], "\x10\x20\x30\x40", 4);
        second.begin();
        const u32 kind = c.format >> 8 & 255;
        const float size = kind == 0x06 || kind == 0x28 || kind == 0x0B ? 1 : 32;
        set(0x17FC, 6);
        for (u32 i = 0; i < 4; ++i) {
            const float x = i & 1 ? 1.0f : 0.0f, y = i >> 1 ? 1.0f : 0.0f, q = 1 + x * 0.5f;
            const auto put = [&](u32 to, float a, float b, float d, float e) {
                real(0x1A00 + to * 16, a), real(0x1A04 + to * 16, b), real(0x1A08 + to * 16, d), real(0x1A0C + to * 16, e);
            };
            const bool dots = c.shown == 2;
            put(9, x * 1.7f * size * q, y * 1.3f * size * q, 0, q);
            put(10, dots ? 0.4f + x : 0.2f + x * 1.9f, dots ? 0.3f * y : y * 2.3f, dots ? 0.25f : 0, 1);
            put(11, 0.1f * x, 0.8f * y + 0.1f, 0.35f, 1);
            put(0, 20 + x * 200, 30 + y * 150, 0, 1);
        }
        set(0x17FC, 0);
        const std::string said = second.end(kColor);
        unsigned differ = 0, most = 0;
        CHECK(sscanf(said.c_str(), "%u of 921600 bytes differ by more than 2, the most by %u", &differ, &most) == 2);
        printf("  %s: %u bytes differ, the most by %u\n", c.name, differ, most);
        CHECK(differ < 200, "%s", c.name);  // of 90,000: at the edges of texels that aren't mixed, and where the level changes
        CHECK(memcmp(&memory[kColor + (100 * 640 + 100) * 4], "\x10\x20\x30\x40", 4), "%s: nothing was drawn", c.name);
        CHECK(p.notes.empty(), "%s: %s", c.name, p.notes.begin()->first.c_str());
    }
}

}  // namespace

int main() {
    lines_and_points();
    blending();
    clipping();
    stencil();
    threads();
    scripts();
    bends();
    printf("the painter: lines, points, blending, clipping, stencil, threads, pad scripts\n");
}

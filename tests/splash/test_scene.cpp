// SPDX-License-Identifier: GPL-3.0-or-later
//
// The loading screen's picture (U05, src/port/splash/) on the made-up console's graphics chip.
//
//   test_scene <folder>    checks, and writes some pictures as .raw
//   test_scene program     prints src/port/splash/program.inc
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "gx/vp/vp_ops.h"
#include "painter.h"
#include "port/splash/rows.h"
#include "port/splash/scene.h"

using namespace gxb::splash;

namespace {

int failed = 0;
#define CHECK(ok, ...) \
    do { \
        if (!(ok)) ++failed, printf("%s:%d: %s: ", __FILE__, __LINE__, #ok), printf(__VA_ARGS__), printf("\n"); \
    } while (0)

const uint32_t kProgram[][4] = {
#include "port/splash/program.inc"
};

using namespace gxb;
using namespace gxb::vp;

// --- the vertex program -------------------------------------------------------------------------------------------------------

// How far along its way from the cube to its place a star is follows from its birth and the progress. On the way it swings around
// the middle. A star near the camera or too far off fades, so that none jumps.
bool make_program(VpProgram& made) {
    static Work work;
    const Src none = {};
    const auto op = [&](uint8_t mac, uint8_t ilu, Dst d, Src a, Src b, Src c) { work.op[work.n++] = Op{mac, ilu, d, {a, b, c}}; };
    const auto mul = [&](Dst d, Src a, Src b) { op(MAC_MUL, ILU_NOP, d, a, b, none); };
    const auto mad = [&](Dst d, Src a, Src b, Src c) { op(MAC_MAD, ILU_NOP, d, a, b, c); };
    const auto least = [&](Dst d, Src a, Src b) { op(MAC_MIN, ILU_NOP, d, a, b, none); };
    const auto most = [&](Dst d, Src a, Src b) { op(MAC_MAX, ILU_NOP, d, a, b, none); };
    enum { AGE, WAY, AT, BENT, CLIP, OVER, LIGHT, SEEN };
    const Src zero = C(C_NUMBERS).s(XXXX), one = C(C_NUMBERS).s(YYYY), two = C(C_NUMBERS).s(ZZZZ), three = C(C_NUMBERS).s(WWWW);
    mad(T(AGE, MX), V(0).s(WWWW), C(C_BIRTH).s(XXXX), C(C_BIRTH).s(YYYY));
    most(T(AGE, MX), R(AGE).s(XXXX), zero);
    least(T(AGE, MX), R(AGE).s(XXXX), one);
    mul(T(AGE, MY), R(AGE).s(XXXX), R(AGE).s(XXXX));
    mad(T(AGE, MZ), R(AGE).s(XXXX), -two, three);
    mul(T(WAY, MX), R(AGE).s(YYYY), R(AGE).s(ZZZZ));
    mad(T(WAY, MY), R(WAY).s(XXXX), -R(WAY).s(XXXX), R(WAY).s(XXXX));
    mad(T(WAY, MZ), R(WAY).s(XXXX), C(C_WAY).s(YYYY), C(C_WAY).s(XXXX));
    mul(T(WAY, MW), R(WAY).s(YYYY), C(C_WAY).s(ZZZZ));
    mul(T(AT, MXYZ), V(0), R(WAY).s(ZZZZ));
    mul(T(BENT, MXYZ), V(0).s(swz(2, 1, 0, 3)), C(C_SIDE));
    mad(T(AT, MXYZ), R(BENT), R(WAY).s(WWWW), R(AT));
    mad(T(AT, MXYZ), V(kEndSlot).s(XXXX), C(C_STREAK), R(AT));
    for (int i = 0; i < 4; ++i) op(MAC_DPH, ILU_NOP, T(CLIP, 1 << i), R(AT), C(C_VIEW + i), none);
    mad(T(SEEN, MX), R(CLIP).s(WWWW), C(C_FADE).s(XXXX), C(C_FADE).s(YYYY));
    mad(T(SEEN, MY), R(CLIP).s(WWWW), C(C_FADE).s(ZZZZ), C(C_FADE).s(WWWW));
    least(T(SEEN, MX), R(SEEN).s(XXXX), R(SEEN).s(YYYY));
    least(T(SEEN, MX), R(SEEN).s(XXXX), one);
    most(T(SEEN, MX), R(SEEN).s(XXXX), zero);
    most(T(OVER, MW), R(CLIP).s(WWWW), C(C_STREAK).s(WWWW));
    op(MAC_NOP, ILU_RCC, T(OVER, MX), none, none, R(OVER).s(WWWW));
    mul(O(O_POS, MXYZ), R(CLIP), R(OVER).s(XXXX));
    op(MAC_MOV, ILU_NOP, O(O_POS, MW), R(OVER), none, none);
    mad(T(AGE, MY), R(AGE).s(XXXX), -R(AGE).s(XXXX), R(AGE).s(XXXX));
    mul(T(LIGHT, MXYZ), V(kColorSlot), C(C_LIGHT));
    mul(T(LIGHT, MXYZ), R(LIGHT), R(AGE).s(XXXX));
    mad(T(LIGHT, MXYZ), C(C_FLASH), R(AGE).s(YYYY), R(LIGHT));
    mul(O(O_D0, MXYZ), R(LIGHT), R(SEEN).s(XXXX));
    op(MAC_MOV, ILU_NOP, O(O_D0, MW), one, none, none);
    return !work.overflow && optimize(&work, &made);
}

// --- pictures -------------------------------------------------------------------------------------------------------------------

constexpr uint32_t kColor = 0x10000, kAt = 0x200000, kGuard = 4096;

struct Console {
    std::vector<uint8_t> memory = std::vector<uint8_t>(4u << 20, 0xAB);
    painter::Painter chip{memory.data(), static_cast<uint32_t>(memory.size()), 4};
    Scene scene;
    uint32_t most_words = 0;

    Console() { scene.start(&memory[kAt], kAt); }

    void draw(const Look& look) {
        std::vector<uint32_t> words(kMostWords + 64, 0x5A5A5A5A);
        const uint32_t n = scene.picture(look, {kColor, 2560, 0, 2560}, words.data());
        CHECK(n <= kMostWords && words[kMostWords] == 0x5A5A5A5A, "%u words", n);
        most_words = std::max(most_words, n);
        for (uint32_t at = 0; at < n;) {
            const uint32_t count = piece(&words[at], n - at, 480);
            CHECK(count && count <= 480, "a piece of %u words", count);
            if (!count) return;
            int inside = 0;
            for (const uint32_t end = at + count; at < end;) {
                const uint32_t head = words[at++], method = head & 0x1FFC;
                for (uint32_t i = 0, each = head >> 18 & 0x7FF; i < each; ++i, ++at) {
                    if (method == 0x17FC) inside = words[at] != 0;
                    chip.method(head >> 30 == 1 ? method : method + i * 4, words[at], false);
                }
            }
            CHECK(!inside, "a piece ends in a primitive");
        }
    }
    uint32_t pixel(int x, int y) const {
        uint32_t v;
        memcpy(&v, &memory[kColor + static_cast<uint32_t>(y * 640 + x) * 4], 4);
        return v;
    }
    int light(int x, int y) const {
        const uint32_t v = pixel(x, y);
        return static_cast<int>(std::max(std::max(v >> 16 & 255, v >> 8 & 255), v & 255));
    }
    struct Box { int left = 640, top = 480, right = -1, bottom = -1, count = 0; };
    Box brighter(int than) const {
        Box b;
        for (int y = 0; y < 480; ++y) {
            for (int x = 0; x < 640; ++x) {
                if (light(x, y) <= than) continue;
                b.left = std::min(b.left, x), b.right = std::max(b.right, x), b.top = std::min(b.top, y), b.bottom = std::max(b.bottom, y), ++b.count;
            }
        }
        return b;
    }
    void save(const std::string& folder, const char* name) const {
        FILE* const f = fopen((folder + "/" + name + ".raw").c_str(), "wb");
        if (!f) return;
        const uint32_t size[2] = {640, 480};
        fwrite(size, 4, 2, f), fwrite(&memory[kColor], 4, 640 * 480, f);
        fclose(f);
    }
};

Look at(float seconds, float progress, float open, float dive = 0) {
    Look l = {};
    l.seconds = seconds, l.progress = progress, l.open = open, l.dive = dive, l.title = "GALAXY-BOX";
    return l;
}

const char kStep[] = "CHECKING THE FILES, 99:59 LEFT\nB SKIPS IT THIS TIME";
// The longest of src/port/boot_check.cpp's
const char* const kErrors[] = {
    "GALAXY.003 is damaged.\nCopy it to the Xbox again. If that doesn't help, make it again.\nCode P10",
    "The disk can't read GALAXY.003.\nCopy the file again, or clean the disc. If it comes back, the drive may be failing.\nCode P11",
    "The GALAXY files are too old (made by Prep 1234567890123456).\nMake them again with the Prep that came with this version.\nCode P07",
    "This default.xbe is too old for the GALAXY files (made by Prep 1234567890123456).\nCopy the new default.xbe too.\nCode P08",
};

void pictures(const std::string& folder) {
    const auto console = std::make_unique<Console>();
    Console& c = *console;

    // What a TV may hide has nothing in it that matters: only stars of the sky, which are never this bright
    constexpr int kBright = 150;
    int before = 0;
    for (int i = 0; i <= 60; ++i) {
        const float seconds = static_cast<float>(i) * 0.05f;
        for (const bool wide : {false, true}) {
            Look l = at(seconds, (seconds - 1) / 2, (seconds - 0.5f) / 0.8f);
            l.wide = wide, l.step = kStep;
            c.draw(l);
            const Console::Box b = c.brighter(kBright);
            CHECK(b.left >= 52 && b.right <= 588 && b.top >= 40 && b.bottom <= 440, "%.2f s: %d to %d, %d to %d", seconds, b.left, b.right, b.top, b.bottom);
            if (wide) continue;
            if (i == 40) before = b.count;
        }
    }
    CHECK(c.brighter(kBright).count > 0, "nothing to see");
    c.draw(at(3, 1, 1));
    CHECK(c.brighter(kBright).count > before && before > 0, "the galaxy doesn't fill");

    // The first line stands alone, in the small letters, and fades
    Look opening = at(0.5f, 0, 0);
    opening.first = "TechProGabe Presents...", opening.step = "STARTING";
    int full = 0, faded = 0;
    for (int i = 0; i < 2; ++i) {
        opening.first_light = i ? 0.4f : 4;
        c.draw(opening);
        for (int y = 360; y < 440; ++y) {
            for (int x = 52; x < 588; ++x) {
                const int light = c.light(x, y);
                CHECK(y >= 400 || light < kBright, "the title is there too, at %d, %d", x, y);
                if (y >= 400) (i ? faded : full) += i ? light > 50 && light < 80 : light >= kBright;
            }
        }
        if (!i) c.save(folder, "first");
    }
    CHECK(full > 500 && faded > 500, "%d pixels of it, %d while it fades", full, faded);

    // It fills from the inside: at a third, the outer parts are only faint
    c.draw(at(4, 0.33f, 1));
    int outside = 0;
    for (int y = 40; y < 340; ++y) {
        for (int x = 0; x < 640; ++x) outside += std::abs(x - 320) > 190 && c.light(x, y) > 140;
    }
    CHECK(outside < 12, "%d bright points outside at a third", outside);

    // Damage is red and stays, in an error too
    const float bad[] = {0.4f, 0.7f};
    for (const char* error : {static_cast<const char*>(nullptr), kErrors[0]}) {
        Look l = at(5, 0.9f, 1);
        l.bad = bad, l.bad_count = 2, l.error = error;
        c.draw(l);
        int red = 0;
        for (int i = 0; i < 640 * 340; ++i) {
            const uint32_t v = c.pixel(i % 640, i / 640);
            red += (v >> 16 & 255) > 240 && (v >> 8 & 255) < 90 && (v & 255) < 90;
        }
        CHECK(red >= 10, "%d red pixels", red);
        if (!error) c.save(folder, "damaged");
    }

    // Errors: everything behind the letters is dark, and every letter is there
    for (const char* error : kErrors) {
        Look l = at(5, 0.8f, 1);
        l.error = error, l.step = "L + R + BACK + BLACK QUITS";
        c.draw(l);
        const Console::Box b = c.brighter(200);
        CHECK(b.left >= 52 && b.right <= 588 && b.top >= 40 && b.bottom <= 440, "%d to %d, %d to %d: %s", b.left, b.right, b.top, b.bottom, error);
        l.error = " ", l.step = nullptr;
        c.draw(l);
        int behind = 0;
        for (int y = 100; y < 440; ++y) {
            for (int x = 0; x < 640; ++x) behind = std::max(behind, c.light(x, y));
        }
        CHECK(behind <= 110, "the light behind an error is up to %d of 255", behind);
    }

    // The way into the game: lines, then black
    c.draw(at(4, 1, 1, 0.6f));
    CHECK(c.brighter(60).count > 5000, "no dive");
    c.save(folder, "dive");
    for (int i = 0; i < 2; ++i) c.draw(at(4, 1, 1, 1));
    CHECK(c.brighter(0).count == 0, "%d pixels aren't black at the end", c.brighter(0).count);

    // 16:9 is the same picture, narrower
    Look l = at(4, 1, 1);
    l.title = nullptr;
    c.draw(l);
    const Console::Box usual = c.brighter(kBright);
    l.wide = true;
    c.draw(l);
    const Console::Box wide = c.brighter(kBright);
    CHECK(std::abs((usual.right - usual.left) * 3 / 4 - (wide.right - wide.left)) < 24 && std::abs(usual.top - wide.top) < 12, "%d and %d columns",
          usual.right - usual.left, wide.right - wide.left);

    for (uint32_t i = kAt + kMemory; i < kAt + kMemory + kGuard; ++i) {
        if (c.memory[i] == 0xAB) continue;
        CHECK(false, "written past its memory");
        break;
    }
    for (const auto& [what, times] : c.chip.notes) CHECK(false, "%s, %u times", what.c_str(), times);
    printf("the scene: at most %u words a picture, %u KB\n", c.most_words, kMemory / 1024);

    struct { const char* name; Look look; } moments[] = {{"closed", at(0.75f, 0, 0)}, {"opens", at(1.7f, 0.12f, 0.45f)}, {"checking", at(4, 0.45f, 1)}, {"whole", at(7.2f, 1, 1)},
                                                         {"error", at(5, 0.5f, 1)}};
    moments[2].look.step = kStep;
    moments[4].look.error = kErrors[0], moments[4].look.step = "L + R + BACK + BLACK QUITS";
    for (const auto& m : moments) c.draw(m.look), c.save(folder, m.name);
}

}  // namespace

int main(int argc, char** argv) {
    static VpProgram made;
    if (!make_program(made)) return printf("the vertex program can't be made\n"), 1;
    if (argc > 1 && !strcmp(argv[1], "program")) {
        printf("// Made by tests/splash/test_splash.py --program\n");
        for (unsigned i = 0; i < made.n; ++i) {
            const uint32_t* const w = &made.words[i * 4];
            printf("{0x%08X, 0x%08X, 0x%08X, 0x%08X},\n", w[0], w[1], w[2], w[3]);
        }
        return 0;
    }
    CHECK(made.n * 16u == sizeof kProgram && !memcmp(made.words, kProgram, sizeof kProgram), "run tests/splash/test_splash.py --program");
    if (failed) return 1;
    pictures(argc > 1 ? argv[1] : ".");
    printf(failed ? "the scene: %d FAILED\n" : "the scene: ok\n", failed);
    return failed != 0;
}

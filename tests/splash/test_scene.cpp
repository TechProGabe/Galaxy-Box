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

const uint32_t kPrograms[][4] = {
#include "port/splash/program.inc"
};

using namespace gxb;
using namespace gxb::vp;

// --- the vertex programs ------------------------------------------------------------------------------------------------------

struct Maker {
    Work work = {};
    const Src none = {};
    const Src zero = C(C_NUMBERS).s(XXXX), one = C(C_NUMBERS).s(YYYY), two = C(C_NUMBERS).s(ZZZZ);
    bool wrong = false;
    void op(uint8_t mac, uint8_t ilu, Dst d, Src a, Src b, Src c) {
        const Src all[3] = {a, b, c};  // the chip reads one constant and one input in an instruction
        for (const Src& s : all) {
            for (const Src& t : all) wrong |= s.mux == t.mux && s.mux >= MUX_V && s.idx != t.idx;
        }
        work.op[work.n++] = Op{mac, ilu, d, {a, b, c}};
    }
    void mov(Dst d, Src a) { op(MAC_MOV, ILU_NOP, d, a, none, none); }
    void mul(Dst d, Src a, Src b) { op(MAC_MUL, ILU_NOP, d, a, b, none); }
    void add(Dst d, Src a, Src c) { op(MAC_ADD, ILU_NOP, d, a, none, c); }
    void mad(Dst d, Src a, Src b, Src c) { op(MAC_MAD, ILU_NOP, d, a, b, c); }
    void least(Dst d, Src a, Src b) { op(MAC_MIN, ILU_NOP, d, a, b, none); }
    void most(Dst d, Src a, Src b) { op(MAC_MAX, ILU_NOP, d, a, b, none); }
    void ilu(uint8_t what, Dst d, Src c) { op(MAC_NOP, what, d, none, none, c); }
    void rest() {  // of the outputs: depth 0, w 1, alpha 1, and where on the texture
        mov(O(O_POS, MZW), C(C_NUMBERS).s(swz(0, 0, 0, 1)));
        mov(O(O_D0, MW), one);
        mad(O(O_T0, MXY), V(kCornerSlot), C(C_HALF).s(WWWW), C(C_HALF).s(WWWW));
        mov(O(O_T0, MZW), C(C_NUMBERS).s(swz(0, 0, 0, 1)));
    }
};

// Around the hole: how far a star has turned follows from its distance and the time, as with planets. The chip has no sine. Two
// parabolas give one that is right to a thousandth.
void make_orbit(Maker& m) {
    enum { FAR, ROOT, TURNS, PART, PART2, AT, SIZE, WAVE, OUT, PLACE, CLIP, OVER, SEEN, MORE, LIGHT, COLOR };
    m.mul(T(FAR, MX), V(0).s(XXXX), C(C_REACH).s(WWWW));
    m.ilu(ILU_RSQ, T(ROOT, MX), R(FAR).s(XXXX));
    m.mul(T(ROOT, MY), R(ROOT).s(XXXX), R(ROOT).s(XXXX));
    m.mul(T(ROOT, MZ), R(ROOT).s(YYYY), R(ROOT).s(XXXX));
    m.mad(T(TURNS, MX), R(ROOT).s(ZZZZ), C(C_TURN).s(XXXX), V(0).s(YYYY));
    m.add(T(TURNS, MY), R(TURNS).s(XXXX), C(C_TURN).s(YYYY));
    m.ilu(ILU_EXP, T(PART, MY), R(TURNS).s(XXXX));   // y: what is behind the point
    m.ilu(ILU_EXP, T(PART2, MY), R(TURNS).s(YYYY));
    m.mad(T(AT, MX), R(PART).s(YYYY), m.two, -m.one);
    m.mad(T(AT, MY), R(PART2).s(YYYY), m.two, -m.one);
    m.most(T(SIZE, MXY), R(AT), -R(AT));
    m.mad(T(AT, MXY), R(AT), R(SIZE), -R(AT));
    m.mul(T(AT, MXY), R(AT), C(C_TURN).s(WWWW));
    m.most(T(SIZE, MXY), R(AT), -R(AT));
    m.mad(T(WAVE, MXY), R(AT), R(SIZE), -R(AT));
    m.mad(T(WAVE, MXY), R(WAVE), C(C_NUMBERS).s(WWWW), R(AT));  // sine and cosine
    m.mad(T(OUT, MX), R(FAR).s(XXXX), C(C_REACH).s(XXXX), C(C_REACH).s(YYYY));
    m.mul(T(PLACE, MX | MZ), R(OUT).s(XXXX), R(WAVE).s(swz(1, 1, 0, 0)));
    m.mul(T(OUT, MY), V(0).s(ZZZZ), C(C_REACH).s(ZZZZ));
    m.mul(T(PLACE, MY), R(OUT).s(YYYY), R(FAR).s(XXXX));
    for (int i = 0; i < 3; ++i) m.op(MAC_DPH, ILU_NOP, T(CLIP, 1 << i), R(PLACE), C(C_VIEW + i), m.none);
    m.ilu(ILU_RCC, T(OVER, MX), R(CLIP).s(ZZZZ));
    m.mul(T(CLIP, MXY), R(CLIP), R(OVER).s(XXXX));
    m.mul(T(SEEN, MX), R(WAVE).s(XXXX), C(C_HALF).s(XXXX));
    m.op(MAC_SGE, ILU_NOP, T(SEEN, MX), R(SEEN).s(XXXX), m.zero, m.none);
    m.mul(T(MORE, MXY), V(kCornerSlot), C(C_CORNER));
    m.mad(O(O_POS, MXY), R(MORE), R(SEEN).s(XXXX), R(CLIP));
    m.mad(T(LIGHT, MX), R(WAVE).s(YYYY), C(C_LOOK).s(XXXX), C(C_LOOK).s(WWWW));
    m.mad(T(LIGHT, MY), R(FAR).s(XXXX), C(C_LOOK).s(YYYY), C(C_LOOK).s(ZZZZ));
    m.least(T(LIGHT, MY), R(LIGHT).s(YYYY), m.one);
    m.most(T(LIGHT, MY), R(LIGHT).s(YYYY), m.zero);
    m.mad(T(LIGHT, MZ), R(SEEN).s(XXXX), C(C_HALF).s(YYYY), C(C_HALF).s(ZZZZ));
    m.mul(T(LIGHT, MX), R(LIGHT).s(XXXX), R(LIGHT).s(YYYY));
    m.mul(T(LIGHT, MX), R(LIGHT).s(XXXX), R(LIGHT).s(ZZZZ));
    m.mul(T(COLOR, MXYZ), V(kColorSlot), C(C_LIGHT));
    m.mul(O(O_D0, MXYZ), R(COLOR), R(LIGHT).s(XXXX));
    m.rest();
}

void make_flat(Maker& m) {
    m.mov(O(O_POS, MXY), V(0));
    m.mul(O(O_D0, MXYZ), V(kColorSlot), C(C_LIGHT));
    m.rest();
}

bool make_programs(VpProgram (&made)[2]) {
    static Maker orbit, flat;
    make_orbit(orbit), make_flat(flat);
    return !orbit.wrong && !flat.wrong && !orbit.work.overflow && optimize(&orbit.work, &made[0]) && !flat.work.overflow && optimize(&flat.work, &made[1]);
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
        // The chip keeps a slot's last value when its array is off
        for (uint32_t i = 0; i < 4; ++i) chip.method(0x1A00 + kCornerSlot * 16 + i * 4, 0x3F800000, false);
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
    Box brighter(int than, int from = 0) const {  // rows from there on
        Box b;
        for (int y = from; y < 480; ++y) {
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

    // A TV may hide the edges. The disc goes there, the words don't; the lowest of the scene's bright parts end above them
    constexpr int kWords = 326;
    constexpr int kBright = 150;
    int before = 0;
    for (int i = 0; i <= 60; ++i) {
        const float seconds = static_cast<float>(i) * 0.05f;
        for (const bool wide : {false, true}) {
            Look l = at(seconds, (seconds - 1) / 2, (seconds - 0.5f) / 0.8f);
            l.wide = wide, l.step = kStep;
            c.draw(l);
            // While the cube falls in and bursts, the stars flare up and a ring runs out behind the words
            const Console::Box b = c.brighter(kBright, kWords);
            const bool bursts = l.open > 0.2f && l.open < 0.75f;
            CHECK(bursts || (b.left >= 60 && b.right <= 580 && b.bottom <= 440), "%.2f s: %d to %d, %d to %d", seconds, b.left, b.right, b.top, b.bottom);
            if (wide) continue;
            if (i == 40) before = c.brighter(kBright).count;
        }
    }
    CHECK(c.brighter(kBright).count > 0, "nothing to see");
    Look whole = at(3, 1, 1);
    whole.step = kStep;
    c.draw(whole);
    CHECK(c.brighter(kBright).count > before && before > 0, "the disc doesn't fill");

    // The first line stands alone, in the small letters, and fades
    Look opening = at(0.5f, 0, 0);
    opening.first = "TechProGabe Presents...", opening.step = "STARTING";
    int full = 0, faded = 0;
    for (int i = 0; i < 2; ++i) {
        opening.first_light = i ? 0.4f : 4;
        c.draw(opening);
        for (int y = 330; y < 440; ++y) {
            const bool line = y >= 360 && y < 392;  // the title begins above it, the bar and the step are below
            for (int x = 52; x < 588; ++x) {
                const int light = c.light(x, y);
                CHECK(line || light < kBright, "there is more than the line, at %d, %d", x, y);
                if (line) (i ? faded : full) += i ? light > 50 && light < 110 : light >= kBright;
            }
        }
        if (!i) c.save(folder, "first");
    }
    CHECK(full > 500 && faded > 500, "%d pixels of it, %d while it fades", full, faded);

    // It fills from the inside: far out more and more. Pieces fly there too until the end, so several moments together
    const float parts[] = {0.33f, 0.66f, 1};
    int lit[3] = {};
    for (int i = 0; i < 3; ++i) {
        for (int moment = 0; moment < 6; ++moment) {
            c.draw(at(4 + 1.7f * static_cast<float>(moment), parts[i], 1));
            for (int y = 40; y < 320; ++y) {
                for (int x = 0; x < 640; ++x) lit[i] += std::abs(x - 320) > 215 && c.light(x, y) > 40;
            }
        }
    }
    CHECK(lit[0] * 2 < lit[1] && lit[1] * 20 < lit[2] * 19, "far out %d, %d and %d points", lit[0], lit[1], lit[2]);

    // With every eighth one piece is gone, and its pure green edges with it. Some green stars count, too
    for (int i = 0, had = 1 << 20; i <= 8; ++i) {
        c.draw(at(4, 0.125f * static_cast<float>(i), 1));
        int edges = 0;
        for (int k = 0; k < 640 * 320; ++k) {
            const uint32_t v = c.pixel(k % 640, k / 640);
            edges += (v >> 16 & 255) < 60 && (v >> 8 & 255) > 215 && (v & 255) < 110;
        }
        CHECK(edges < had && (i < 8 || edges * 3 < had * 2), "%d of a piece's points at %d eighths, %d before", edges, i, had);
        had = edges;
    }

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
        CHECK(b.left >= 60 && b.right <= 580 && b.top >= 40 && b.bottom <= 440, "%d to %d, %d to %d: %s", b.left, b.right, b.top, b.bottom, error);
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

    // 16:9 is the same picture, narrower: the ring around the hole
    int across[2] = {}, up[2] = {};
    for (int i = 0; i < 2; ++i) {
        Look l = at(4, 0.3f, 1);
        l.wide = i;
        c.draw(l);
        while (across[i] < 319 && c.light(320 + across[i], 146) < 100) ++across[i];
        while (up[i] < 170 && c.light(320, 170 - up[i]) < 100) ++up[i];
    }
    CHECK(across[0] > 60 && std::abs(across[0] * 3 / 4 - across[1]) <= 2 && std::abs(up[0] - up[1]) <= 1, "%d and %d columns, %d and %d rows", across[0], across[1],
          up[0], up[1]);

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
    static VpProgram made[2];
    if (!make_programs(made)) return printf("the vertex programs can't be made\n"), 1;
    if (argc > 1 && !strcmp(argv[1], "program")) {
        printf("// Made by tests/splash/test_splash.py --program. The second begins at %u: kFlatProgram in rows.h\n", made[0].n);
        for (const VpProgram& one : made) {
            for (unsigned i = 0; i < one.n; ++i) {
                const uint32_t* const w = &one.words[i * 4];
                printf("{0x%08X, 0x%08X, 0x%08X, 0x%08X},\n", w[0], w[1], w[2], w[3]);
            }
        }
        return 0;
    }
    const size_t first = made[0].n * 16u, second = made[1].n * 16u;
    CHECK(first + second == sizeof kPrograms && !memcmp(kPrograms, made[0].words, first) && !memcmp(&kPrograms[made[0].n], made[1].words, second) &&
              kFlatProgram == static_cast<int>(made[0].n), "run tests/splash/test_splash.py --program, and set kFlatProgram to %u", made[0].n);
    if (failed) return 1;
    pictures(argc > 1 ? argv[1] : ".");
    printf(failed ? "the scene: %d FAILED\n" : "the scene: ok\n", failed);
    return failed != 0;
}

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Opens, moves and draws made-up particle effects through the game's classes, src/sdk/particle, the GX layer and the driver on
 * tests/nv2a's chip, and compares the pictures with those of wii_gx.cpp. run.py builds and runs both; tests can be named on the
 * command line. */
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libproc.h>
#endif

#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "../nv2a/chip.h"
#include "../nv2a/picture.h"
#include "scenes.h"
#include "sdk/gx/gx_calls.h"

extern "C" {
uintptr_t gxb_test_memory;
void gxb_log_stub(const char* text) { printf("without a driver: %s\n", text); }
}

using namespace gxb;
using effects::Effect;
using scenes::Scene;

namespace {

uint32_t seed = 1;
int by_chance = 30;
std::string pictures, wanted;

jmp_buf back_to;
bool may_stop = false;
std::string stopped;
void stop(const char* message) {
    stopped = message;
    if (!may_stop) printf("stopped: %s\n", message), rec::fail("a good file was refused");
    longjmp(back_to, 1);
}
#define CHECK(x) do { if (!(x)) rec::fail(#x, __LINE__); } while (0)

/* What the layer says when it couldn't do as told. */
const char* const kNotes[] = {"tex_unknown", "tex_no_pixels", "tex_repeat", "tev_fallback", "vp_error", "bad_vertex", "vertex_missing", "ind_kind", "ind_format", "ind_not_marked", "ind_shared", "ind_full"};
const int kNoted = sizeof kNotes / sizeof *kNotes;
uint32_t noted[kNoted];

struct Machine {
    scenes::Art art;
    chip::Chip c{1024 * 1024 / 4, 256 * 1024};
    picture::Screen screen;
    alignas(32) uint8_t fifo[gx::kFifoUsed + 64];
    explicit Machine(bool look = true) {
        c.check_twice = false;
        if (look) screen.attach(c);
        c.m.regions.push_back({scenes::kPixels, art.pixels.memory.data(), (uint32_t)art.pixels.memory.size()});
        gx::gx_stats = gx::Stats{};
        nv2a::start(chip::config(c));
        GXInit(fifo, sizeof fifo);
        /* what the game's setup leaves: 640 x 456 of the frame buffer, here in the middle of 480 lines */
        gx::gx_set_target(gx::Target{0, 12, 1, 1, 640, 480, 16777215.0f, 0});
        GXSetViewport(0, 0, 640, 456, 0, 1), GXSetScissor(0, 0, 640, 456);
        GXSetPixelFmt(0, 0), GXSetColorUpdate(1), GXSetAlphaUpdate(0);
        for (int i = 0; i < kNoted; i++) noted[i] = gx::gx_note_count(kNotes[i]);
    }
    ~Machine() { gx::gx_set_driver(nullptr); }
    void done() { GXFlush(), c.finish(); }
    void clear() {
        done();
        const uint32_t v = 0xFF203048, far = 0xFFFFFF00;
        for (size_t i = 0; i < 640 * 480; i++) memcpy(&screen.color[c.back - chip::COLOR_A + i * 4], &v, 4), memcpy(&screen.depth[i * 4], &far, 4);
        const GXColor none = {0, 0, 0, 0};
        GXSetTevColor(1, none), GXSetTevColor(2, none);
    }
    std::vector<uint8_t> look() {
        done();
        std::vector<uint8_t> p;
        for (int y = 0; y < 480; y++) for (int x = 0; x < 640; x++) { const picture::Rgba8 g = screen.look(c.back, x, y); p.push_back(g.r), p.push_back(g.g), p.push_back(g.b); }
        return p;
    }
    static unsigned draws() { return gx::gx_stats.draws - gx::gx_stats.joined; }
};

void save(const std::vector<uint8_t>& p, const std::string& name) {
    FILE* const f = fopen((pictures + "/" + name + ".ppm").c_str(), "wb");
    if (!f) rec::fail("the picture can't be written");
    fprintf(f, "P6 640 480 255\n"), fwrite(p.data(), 1, p.size(), f), fclose(f);
}

struct Wanted { int particles, polygons; std::vector<uint8_t> pixels; };      /* red, green, blue, on an edge, layers */
Wanted original(const Scene& s) {
    FILE* const f = fopen((wanted + "/" + s.name + ".want").c_str(), "rb");
    if (!f) rec::fail("the original's picture is missing");
    Wanted w = {0, 0, std::vector<uint8_t>(640 * 480 * 5)};
    int counts[2];
    if (fread(counts, sizeof counts, 1, f) != 1 || fread(w.pixels.data(), 1, w.pixels.size(), f) != w.pixels.size()) rec::fail("the original's picture is short");
    fclose(f);
    w.particles = counts[0], w.polygons = counts[1];
    return w;
}
void compare(Machine& m, const Scene& s, const Wanted& original, int particles) {
    const std::vector<uint8_t>& want = original.pixels;
    if (particles != original.particles) printf("  %s: %d particles, the original has %d\n", s.name.c_str(), particles, original.particles), rec::fail("not the same particles");
    const std::vector<uint8_t> got = m.look();
    int wrong = 0, worst = 0, edges = 0, changed = 0, first = -1;
    for (size_t i = 0; i < 640 * 480; i++) {
        const uint8_t *g = &got[i * 3], *w = &want[i * 5];
        changed += w[4] != 0;
        if (w[3]) { edges++; continue; }
        const int off = std::max({abs(g[0] - w[0]), abs(g[1] - w[1]), abs(g[2] - w[2])});
        worst = std::max(worst, off);
        if (off > s.allowed + w[4] && !wrong++) first = (int)i;      /* each layer may round the other way */
    }
    if (!pictures.empty()) {
        std::vector<uint8_t> p;
        for (size_t i = 0; i < 640 * 480; i++) p.insert(p.end(), &want[i * 5], &want[i * 5 + 3]);
        save(got, s.name), save(p, s.name + "_wii");
    }
    printf("  %s: %d particles in %u draws, %d pixels, off by %d at most, %d on edges left out\n", s.name.c_str(), particles, Machine::draws(), changed, worst, edges);
    if (wrong > 4) {                                /* a corner in single precision may be a hair further off */
        const uint8_t *g = &got[(size_t)first * 3], *w = &want[(size_t)first * 5];
        printf("  %d pixels are wrong, the first at %d, %d: %d %d %d, wanted %d %d %d\n", wrong, first % 640, first / 640, g[0], g[1], g[2], w[0], w[1], w[2]);
        rec::fail("the picture isn't the original's", wrong);
    }
    if (changed < s.least) rec::fail("nothing was drawn", changed);
    if (s.least && edges * 100 > 640 * 480 * 5) rec::fail("too much was left out", edges);
}
void notes(const Scene& s) {
    for (int i = 0; i < kNoted; i++) if (gx::gx_note_count(kNotes[i]) != noted[i]) printf("%s: %s\n", s.name.c_str(), kNotes[i]), rec::fail("the GX layer couldn't draw something as told");
}

void run(bool random) {
    Machine m;
    int compared = 0, left_out = 0;
    for (const Scene& s : scenes::all(m.art, seed, by_chance)) {
        if (!s.name.compare(0, 6, "random") != random) continue;
        if (getenv("ONLY") && s.name != getenv("ONLY")) continue;
        const Wanted want = original(s);
        if (want.polygons < 0) { left_out++; continue; }        /* nearer than the camera sees: the model of the chip doesn't cut there */
        m.clear();
        gx::gx_stats = gx::Stats{};
        compare(m, s, want, scenes::play(s));
        compared++;
        notes(s);
    }
    if (random) printf("  %d pictures compared, %d left out because a particle came too near\n", compared, left_out);
    CHECK(!random || getenv("ONLY") || compared >= by_chance / 2);
}
void scenes_() { run(false); }
void random_() { run(true); }

/* The game moves at 60 steps a second and may draw every second one (docs/renderer.md). Drawing leaves particles alone, but for
 * one thing that the Wii's does too: the axis of those that point somewhere follows from picture to picture. So they may lie a
 * little differently; the others may not differ at all. */
void steps() {
    Machine m;
    for (const Scene& s : scenes::all(m.art, seed, 0)) {
        std::vector<uint8_t> seen[2];
        bool points = false;
        for (const Effect& e : s.effects) points |= (e.shape.type >= effects::DIRECTION && e.shape.type <= effects::CROSS_ROPE) || !e.child.empty();
        for (int every = 1; every <= 2; every++) {
            m.clear();
            void* const manager = scenes::open(s);
            for (int i = 1; i <= 24; i++) {
                b_step(manager, 0);
                if (i == 24) m.clear();
                GXSetScissor(0, 0, i == 24 ? 640 : 8, i == 24 ? 456 : 8);      /* nobody looks at the others */
                if (i % every == 0) scenes::draw(s, manager);
            }
            seen[every - 1] = m.look();
            m.clear(), scenes::draw(s, manager);
            const std::vector<uint8_t> again = m.look();
            int off = 0;                            /* an axis that is made of itself may differ in its last bit */
            for (size_t i = 0; i < again.size(); i++) off += abs(again[i] - seen[every - 1][i]) > 2;
            if (off > (points ? 60 : 0)) printf("%s: %d\n", s.name.c_str(), off), rec::fail("the second time the picture is another");
        }
        int off = 0, all = 0;
        for (size_t i = 0; i < seen[0].size(); i++) off += abs(seen[0][i] - seen[1][i]) > 8, all += seen[0][i] != (uint8_t)(0x483020 >> i % 3 * 8);
        if (points && off) printf("  %s: %.2f%% differ\n", s.name.c_str(), 100.0 * off / all);
        if (points ? off * 6 > all : off) printf("%s: %d\n", s.name.c_str(), off), rec::fail("two steps and a picture aren't two pictures' second");
    }
}

void sizes() {
    for (const BridgeSize* s = b_sizes; s->name; s++) if (s->size != s->wii) printf("%s: %u\n", s->name, s->size), rec::fail("a struct of the file has another size here");
}

/* ---- a driver without the model of the chip behind it ---- */
const gx::Driver* no_gpu() {
    static uint32_t room[gx::kMaxRoom + 8];
    static std::vector<uint8_t> ring(256 * 1024);
    static gx::Driver none = {};
    none.room = [](uint32_t) { return room; };
    none.pushed = [](uint32_t*) {};
    none.kick = [] {};
    none.fence = [] { return 1u; };
    none.passed = [](uint32_t) { return true; };
    none.wait = [](uint32_t) {};
    none.ring = ring.data(), none.ring_gpu = 0x02000000, none.ring_size = (uint32_t)ring.size();
    none.texture = [](const gx::TexQuery&) { return (const GxbTexture*)nullptr; };
    none.copy = [](const gx::Copy&) {};
    none.log = [](const char*) {};
    return &none;
}

/* ---- effects come and go in their pool ---- */
void pool() {
    Machine m;
    /* 200 effects from 0.4 to over 2 KB, all different */
    std::vector<Effect> list;
    std::mt19937 rng(seed);
    for (int i = 0; i < 200; i++) {
        Effect e = scenes::cloud(i % 2 ? effects::BILLBOARD : effects::ROTATION);
        e.rate = 0.3f, e.life = 5 + i % 40, e.speed_chance = 0.5f, e.width = 1 + (float)(i % 9) * 0.3f;
        if (i % 3) e.first_keys = {{0, {{(uint8_t)i, 255, 40, 255}}}, {1 + i, {{40, (uint8_t)i, 255, 100}}}}, e.last_color = 1 + i;
        if (i % 5 == 0) e.second_keys = {{0, {{9, 9, 9, 9}}}, {60, {{99, 9, 9, 9}}}}, e.last_color = std::max(e.last_color, 60);
        for (int k = i % 4; k; k--) e.forces.push_back({(int)(rng() % 9), {{1, 2, 3}}, {{0, 1, 0}}, 0.02f, 0.01f, 1});
        for (int k = i % 3; k; k--) e.curves.push_back({k, true, {0, 1, 0, 0, 10, 0.5f, 0, 0}});
        if (i % 7 == 0) e.child.push_back({});
        if (i % 6 == 0) e.extra.push_back({}), e.extra[0].fades = e.extra[0].turns = true;
        list.push_back(e);
    }
    const std::vector<uint8_t> file = effects::write(list, m.art.list);
    b_archive(file.data(), (unsigned)file.size());
    Scene s;
    s.away = 1200;
    /* The same things happen to one with a small pool, and to one that never has to take anything away */
    void* const managers[2] = {b_open(file.data(), 1200, 64), b_open_with(file.data(), 1200, 64, 4000)};
    BridgePool p[2];
    std::vector<std::pair<int, std::array<void*, 2>>> live;
    unsigned most = 0;
    b_log[0] = 0, b_pictures = 1;
    for (int step = 0; step < 3000; step++) {
        const unsigned count = step % 1000 < 900 ? 20 : 64;       /* now and then every emitter */
        while (live.size() > count || (live.size() && rng() % 3 == 0)) {
            const size_t which = rng() % live.size();
            for (int k = 0; k < 2; k++) b_delete(managers[k], live[which].second[(size_t)k]);
            live.erase(live.begin() + (long)which);
        }
        for (unsigned n = rng() % 6; n && live.size() < count; n--) {
            const int effect = (int)(rng() % 3 ? rng() % 30 : rng() % 200);
            const float at[3] = {(float)(rng() % 400) - 200, (float)(rng() % 300) - 150, 0};
            std::array<void*, 2> e = {{b_emit(managers[0], effect, at, 0), b_emit(managers[1], effect, at, 0)}};
            CHECK(e[0] && e[1]);
            live.push_back({effect, e});
        }
        std::vector<int> different;
        for (const auto& l : live) different.push_back(l.first);
        std::sort(different.begin(), different.end());
        different.erase(std::unique(different.begin(), different.end()), different.end());
        most = std::max(most, (unsigned)different.size());
        for (int k = 0; k < 2; k++) b_pool(managers[k], &p[k]);
        CHECK(p[0].live == different.size() && p[1].live == p[0].live && p[0].held >= p[0].live && p[1].held == p[1].different);
        for (void* manager : managers) b_step(manager, 0);
        CHECK(b_particles(managers[0]) == b_particles(managers[1]));
        b_pictures++;
        if (step % 250) continue;
        std::vector<uint8_t> seen[2];
        for (int k = 0; k < 2; k++) m.clear(), scenes::draw(s, managers[k]), seen[k] = m.look();
        CHECK(seen[0] == seen[1] && seen[0] != std::vector<uint8_t>(seen[0].size(), seen[0][0]));
    }
    /* all emitters at once, each with one of the big ones: nothing is left out, and the log says what happened */
    for (const auto& l : live) for (int k = 0; k < 2; k++) b_delete(managers[k], l.second[(size_t)k]);
    const float middle[3] = {0, 0, 0};
    b_pool(managers[0], &p[0]);
    b_log[0] = 0;
    const unsigned before = p[0].bytes;
    for (int i = 0; i < 64; i++) CHECK(b_emit(managers[0], 199 - i, middle, 0));
    b_pool(managers[0], &p[1]);
    CHECK(p[1].live == 64 && p[1].bytes > before && strstr(b_log, "effects: all "));
    printf("  at most %u different at once, a pool of %u KB, %u with 64 big ones\n", most, before / 1024, p[1].bytes / 1024);
    /* the list of stars: its heap is closed after the start. The first effects are there, those without room are left out, and later there is room again */
    void* const closed = b_open_closed(file.data(), 1200, 32);
    b_log[0] = 0;
    std::vector<void*> there;
    int left_out = 0;
    for (int i = 0; i < 32; i++) {
        void* const e = b_emit(closed, 199 - i, middle, 0);
        if (e) there.push_back(e);
        else left_out++;
    }
    CHECK(there.size() > 5 && left_out && strstr(b_log, "one is left out"));
    for (int i = 0; i < 10; i++) b_step(closed, 0);
    for (void* e : there) b_delete(closed, e);
    CHECK(b_emit(closed, 100, middle, 0));
    printf("  a closed heap: %zu of 32 big ones at once\n", there.size());
    /* no emitter is free: nothing is unpacked for it. Nor for a number that the file doesn't have */
    CHECK(!b_emit(managers[0], 1, middle, 0));
    b_pool(managers[0], &p[0]);
    CHECK(p[0].made == p[1].made && p[0].held == p[1].held);
    void* const other = b_open(file.data(), 100, 2);
    CHECK(!b_emit(other, 200, middle, 0) && !b_emit(other, 0xFFFF, middle, 0));
    b_pool(other, &p[0]);
    CHECK(!p[0].made && !p[0].live);
    /* the log: once when the scene is there, then every 600 pictures */
    b_log[0] = 0;
    void* const last = b_open(file.data(), 100, 32);
    for (int i = 0; i < 5; i++) CHECK(b_emit(last, i * 40, middle, 0));
    for (int i = 0; i < 1300; i++) {
        if (i == 700) for (int k = 1; k < 4; k++) CHECK(b_emit(last, k, middle, 0));
        for (int group = 0; group < 9; group++) b_step(last, group);
        b_pictures++;
    }
    int lines = 0;
    for (const char* l = b_log; (l = strstr(l, "effects:")); l++) lines++;
    if (lines != 3) printf("%s", b_log);
    CHECK(lines == 3 && strstr(b_log, "effects: scene loaded: 5 emitters, 5 unpacked in 5 us, at most 5 in a picture, 5 us; at once 5,"));
    CHECK(strstr(b_log, "effects: 600 pictures: 3 emitters, 3 unpacked in 3 us, at most 3 in a picture, 3 us; at once 8,"));
}

/* ---- broken files ---- */
void too_long(int) {
    static const char text[] = "a broken file kept the game busy for 5 seconds\n";
    (void)!write(1, text, sizeof text - 1);
    _exit(1);
}
void broken() {
    signal(SIGALRM, too_long);
    Machine m(false);
    gx::gx_set_driver(no_gpu());
    may_stop = true;
    unsigned opened = 0, refused = 0;
    std::map<std::string, int> reasons;
    std::mt19937 rng(seed);
    /* opens, moves, draws. The file lies in a block of its own, so that the address sanitizer sees a read past its end */
    const auto attempt = [&](const Scene& s, const std::vector<uint8_t>& bad) {
        const std::unique_ptr<uint8_t[]> exact(new uint8_t[bad.size()]);
        std::copy(bad.begin(), bad.end(), exact.get());
        stopped.clear(), alarm(5);
        if (setjmp(back_to)) {
            CHECK(!stopped.empty());
            refused++, reasons[stopped.substr(stopped.find(": ") + 2)]++;
            return false;
        }
        b_archive(exact.get(), (unsigned)bad.size());
        void* const manager = b_open(exact.get(), 60, 64);
        for (const scenes::Emit& e : s.emits) b_emit(manager, e.effect, e.at.data(), 0);
        for (int i = 0; i < 8; i++) b_step(manager, 0);
        scenes::draw(s, manager);
        GXFlush();
        opened++;
        return true;
    };
    std::vector<Scene> from;
    for (Scene& s : scenes::all(m.art, seed, 8))
        for (const char* name : {"colors_again", "frames", "moving", "sizes", "children", "ropes", "random0", "random1", "random2", "random3", "random4", "random5", "random6", "random7"})
            if (s.name == name) from.push_back(s);
    for (const Scene& s : from) {
        CHECK(attempt(s, s.file));
        const std::vector<uint8_t>& good = s.file;
        for (size_t n = 0; n < good.size(); n += 97) {              /* cut short */
            const unsigned before = refused;
            attempt(s, std::vector<uint8_t>(good.begin(), good.begin() + (long)n));
            CHECK(refused == before + 1);
        }
        for (int i = 0; i < 700; i++) {
            std::vector<uint8_t> bad = good;
            for (unsigned k = 1 + rng() % 3; k; k--) {
                static const uint8_t likely[] = {0, 1, 0xFF, 0x7F, 0x80};
                bad[rng() % bad.size()] = rng() % 3 ? (uint8_t)rng() : likely[rng() % 5];
            }
            attempt(s, bad);
        }
    }
    printf("  %u refused for %zu reasons, %u harmless\n", refused, reasons.size(), opened);
    if (getenv("GX_LOG")) for (const auto& r : reasons) printf("    %5d %s\n", r.second, r.first.c_str());
    CHECK(refused > 500 && opened > 500 && reasons.size() > 15);
    may_stop = false, alarm(0);
}

/* ---- what 1,000 particles cost ---- */
double now_us() { return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
double instructions() {
#ifdef __APPLE__
    rusage_info_v4 i;
    if (!proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t*)&i)) return (double)i.ri_instructions;
#endif
    return 0;
}
/* `each` particles of `effect` for each of `emitters` */
struct Load { const char* name; int emitters, each; std::vector<Effect> effects; };
void cost() {
    std::vector<Load> loads;
    const auto full = [](Effect e, int each) {
        e.rate = (float)each, e.life = 200, e.frames_long = 1, e.rate_chance = 0, e.volume = 300, e.mode = 1, e.textures = {5, 6, 7, 2};
        return e;
    };
    static const char* const names[11] = {"points", "lines", "billboards", "to where they fly", "crossed", "ropes", "crossed ropes", "turned", "crossed, turned", "directed", "upright"};
    for (int type = 0; type < 11; type++) {
        const bool rope = type == effects::ROPE || type == effects::CROSS_ROPE;
        loads.push_back({names[type], rope ? 10 : 1, rope ? 100 : 1000, {full(rope ? scenes::trail(type) : scenes::cloud(type), rope ? 100 : 1000)}});
    }
    Effect plain = full(scenes::cloud(effects::BILLBOARD), 1000), e = plain;
    e.first_keys = {{0, {{255, 40, 40, 255}}}, {20, {{40, 40, 255, 100}}}}, e.colors_again = effects::LIFE, e.last_color = 20;
    e.extra.push_back({}), e.extra[0].fades = e.extra[0].turns = e.extra[0].sizes = true;
    loads.push_back({"billboards, all animated", 1, 1000, {e}});
    e = plain, e.move = {0.1f, 0.2f, 1, 1, 0, 0.01f, -0.02f, 0.01f, 0, 0};
    loads.push_back({"billboards, moving texture", 1, 1000, {e}});
    e = plain, e.frames = {0, 1, 2}, e.frames_again = effects::CHANCE, e.chance = 255, e.frame_mask = 255, e.dst = effects::ONE;
    loads.push_back({"billboards, flipbook by chance, added", 1, 1000, {e}});
    e.dst = effects::NOT_SRC_ALPHA;
    loads.push_back({"billboards, flipbook by chance, over", 1, 1000, {e}});
    e.frames = {0, 1, 2, 3}, e.textures[3] = 1;
    loads.push_back({"the same, one texture of another kind", 1, 1000, {e}});
    e = full(plain, 20);
    loads.push_back({"billboards, 50 equal emitters", 50, 20, {e}});
    Load mixed = {"50 emitters of 10 kinds", 50, 20, {}};
    for (int i = 0; i < 10; i++) {
        const int types[5] = {effects::BILLBOARD, effects::DIRECTION, effects::ROTATION, effects::DIRECTED, effects::UPRIGHT};
        Effect x = full(scenes::cloud(types[i % 5]), 20);
        x.texture = i % 4, x.dst = i & 1 ? effects::ONE : effects::NOT_SRC_ALPHA;
        if (i & 2) scenes::turning(x);
        mixed.effects.push_back(x);
    }
    loads.push_back(mixed);

    for (Load& l : loads) {
        Machine m(false);
        m.c.m.on_draw = nullptr;
        Scene s;
        s.effects = l.effects, s.away = 1200, s.steps = 3;
        for (int i = 0; i < l.emitters; i++) s.emits.push_back({i % (int)l.effects.size(), {{(float)(i % 7) * 40 - 120, (float)(i % 5) * 40 - 80, 0}}, {}});
        s.file = effects::write(s.effects, m.art.list);
        void* const manager = scenes::open(s);
        for (int i = 0; i < s.steps; i++) b_step(manager, 0);
        if (b_particles(manager) != 1000) printf("%s: %d particles\n", l.name, b_particles(manager)), rec::fail("not 1,000 particles");
        scenes::draw(s, manager), m.done();
        gx::gx_stats = gx::Stats{};
        const uint64_t words = m.c.words_run;
        scenes::draw(s, manager);
        m.done();
        const gx::Stats st = gx::gx_stats;
        const unsigned draws = Machine::draws();
        CHECK(st.dropped == 0);
        const unsigned long long sent = m.c.words_run - words;
        /* time and instructions of this computer: only to compare with each other */
        gx::gx_set_driver(no_gpu());
        double best = 1e9;
        scenes::draw(s, manager), GXFlush();
        const unsigned long taken = b_taken;
        const double before = instructions();
        for (int i = 0; i < 200; i++) { const double a = now_us(); scenes::draw(s, manager), GXFlush(); best = std::min(best, now_us() - a); }
        const double counted = (instructions() - before) / 200;
        if (b_taken != taken) rec::fail("drawing took memory from a heap");
        const double step = instructions();
        for (int i = 0; i < 20; i++) b_step(manager, 0);
        const double stepped = (instructions() - step) / 20;
        printf("  %-40s %4u draws %6llu words %6u bytes of ring %3u programs | here %4.0f us, %6.0f instructions, a step %6.0f\n", l.name, draws, sent,
               (unsigned)st.ring_bytes, (unsigned)(st.tev_hits + st.tev_misses + st.vp_hits + st.vp_misses), best, counted, stepped);
    }
}

const struct { const char* name; void (*f)(); } kTests[] = {{"sizes", sizes}, {"scenes", scenes_}, {"random", random_}, {"steps", steps}, {"pool", pool}, {"broken", broken}, {"cost", cost}};

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> only;
    b_stop = stop;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--seed" && i + 1 < argc) seed = (uint32_t)atoi(argv[++i]);
        else if (a == "--random" && i + 1 < argc) by_chance = atoi(argv[++i]);
        else if (a == "--pictures" && i + 1 < argc) pictures = argv[++i];
        else if (a == "--wanted" && i + 1 < argc) wanted = argv[++i];
        else only.push_back(a);
    }
    for (const auto& t : kTests) {
        bool run = only.empty() && strcmp(t.name, "cost");      /* run.py runs that one in a program without sanitizers */
        for (const auto& o : only) run |= o == t.name;
        if (!run) continue;
        printf("%s\n", t.name);
        fflush(stdout);
        t.f();
    }
    printf("all passed\n");
    return 0;
}

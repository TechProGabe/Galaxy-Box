// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game's water on made-up scenes. This file is in two programs. The first has Petari's sources without our patches: it writes down
// what GX would draw (tests/misc/wii.h, GX in software) and what the chip draws from the game's own calls. The second has our patches
// and compares its picture with both. Both print what the drawing costs.
#include <algorithm>
#include <sys/mman.h>

#include <fstream>
#include <memory>

#include "../scene.h"
#include "../../layout2d/files.h"
#include "bridge.h"
#include "gxb/mem.h"
#include "gxb/water.h"
#include "sdk/gx/hw.h"

#ifdef __APPLE__
#include <libproc.h>
#include <unistd.h>
#endif
#if defined(WATER_ORIGINAL) && __has_include("../../misc/wii.h")
#include "../../misc/wii.h"
#define WATER_WII 1
#endif

extern "C" void g_scene(int) {}
extern "C" void gxb_mem_cpu_wrote(const void*, uint32_t) {}
uintptr_t gxb_test_memory;                   // the console's address 0: what include/gxb/mem.h adds in tests
// AudSoundObject's constructor: the ring makes two of them and plays them in movement(), which isn't called here
#ifdef __APPLE__
extern "C" void no_sound() __asm__("__ZN14AudSoundObjectC1EPN9JGeometry5TVec3IfEEhP7JKRHeap");
#else
extern "C" void no_sound() __asm__("_ZN14AudSoundObjectC1EPN9JGeometry5TVec3IfEEhP7JKRHeap");
#endif
extern "C" void no_sound() {}
alignas(16) char j3dSys[1024];               // J3D's; no model is drawn here

using namespace fx;

namespace {
bool blind;                                  // without pictures: for counting the CPU's instructions
std::string folder;                          // where the first program leaves its pictures for the second
#ifdef WATER_ORIGINAL
const bool kOriginal = true;
#else
const bool kOriginal = false;
#endif

// --- art ---
// What the GPU sees. An address there is the low part of the CPU's
const uint32_t kBlock = 0x20000000, kGame = 0x04000000, kSeen = 0x05000000;
void start_memory() {
    uint8_t* const p = (uint8_t*)mmap(nullptr, 2ul * kBlock, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) fail("no memory");
    gxb_test_memory = ((uintptr_t)p + kBlock - 1) & ~(uintptr_t)(kBlock - 1);
}
struct Art {
    files::Pixels pixels{0x02A00000, 4u << 20};
    std::vector<std::unique_ptr<files::Texture>> all;
    // Soft waves; a different one for every name, the same in both programs
    const void* find(const char* name) {
        for (const auto& t : all) if (t->name == name) return t->timg.data();
        unsigned k = 5381;
        for (const char* p = name; *p; p++) k = k * 33 + (unsigned char)*p;
        all.push_back(std::make_unique<files::Texture>());
        files::Texture& t = *all.back();
        t.name = name, t.w = t.h = 64;
        const std::string n = name;
        const bool offsets = n.find("ndirect") != std::string::npos || n.find("Filter") != std::string::npos || n.find("Inside") != std::string::npos;
        const double a = 1 + k % 2, b = 1 + k / 7 % 2, turn = 2 * M_PI / 64;
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++) {
                const double s = sin((a * x + y) * turn), c = cos((b * y - x) * turn), d = sin((x + b * y) * turn + 1);
                const int swing = offsets ? 100 : 70;
                const auto value = [&](double v) { return (uint32_t)lround(128 + swing * v); };
                const uint32_t gray = value((s + c) / 2);
                t.argb.push_back(offsets ? value(s) << 24 | value(c) << 16 | value(c) << 8 | value(c)
                                 : n.find("Env") != std::string::npos || n.find("High") != std::string::npos ? value(d) << 24 | value(s) << 16 | value(c) << 8 | value(d)
                                                                                                          : gray * 0x01010101u);
            }
        files::convert(pixels, t, files::A8R8G8B8, 6);
        memcpy((uint8_t*)gxb_test_memory + pixels.gpu, pixels.memory.data(), pixels.used);
        files::write_tpl(t);
        t.timg[6] = t.timg[7] = 1;           // repeats
        return t.timg.data();
    }
};
Art* art;
extern "C" void* w_gpu_memory(unsigned long size) {
    static uint32_t at = kGame;
    void* const p = (uint8_t*)gxb_test_memory + at;
    at += ((uint32_t)size + 95) & ~31u;
    if (at > kSeen) fail("the GPU's memory is full");
    return p;
}

struct Scene {
    const char* name;
    int kind;
    V3 eye, to;
    int wide, in_water, steps;
    void (*set)();
    bool bloom;
};
void rail(float radius, float part, float wave) { w_scene.rail_radius = radius, w_scene.rail_part = part, w_scene.rail_wave = wave; }
const Scene kScenes[] = {
    {"bowl", W_BOWL, {300, 900, 4200}, {0, -200, 0}, 0, 0, 2, [] {}, false},
    {"bowl_wide", W_BOWL, {-900, 700, 4000}, {200, 0, 0}, 1, 0, 5, [] {}, false},
    {"bowl_under", W_BOWL, {300, -900, 4200}, {0, 100, 0}, 0, 1, 4, [] {}, false},
    {"bowl_near", W_BOWL, {0, 330, 900}, {0, 100, -1500}, 0, 0, 3, [] {}, false},        // as in play: water under the camera and behind it
    {"bowl_bloom", W_BOWL, {300, -900, 4200}, {0, 100, 0}, 0, 1, 4, [] {}, true},
    {"sphere", W_SPHERE, {0, 500, 4000}, {0, 0, 0}, 0, 0, 3, [] { w_scene.scale[0] = 12; }, false},
    {"sphere_wide", W_SPHERE, {900, -500, 3500}, {0, 0, 0}, 1, 0, 2, [] { w_scene.scale[0] = 12; }, false},
    {"sphere_tear", W_TEAR, {0, 500, 4000}, {0, 0, 0}, 0, 0, 2, [] { w_scene.teardrop = 1, w_scene.scale[0] = 12; }, false},
    {"ring", W_RING, {0, 1500, 8200}, {0, 0, 0}, 0, 0, 2, [] { rail(4000, 1, 300); }, false},
    {"ring_wide", W_RING, {1000, 2500, 8600}, {0, 0, 0}, 1, 0, 4, [] { rail(4000, 0.6f, 300); }, false},
    {"ring_near", W_RING, {3860, 470, 790}, {3000, 0, -2500}, 1, 0, 3, [] { rail(4000, 1, 100); }, false},
    {"ring_far", W_RING, {0, 5000, 30000}, {0, 0, 0}, 0, 0, 2, [] { rail(6000, 1, 300); }, false},
    {"ring_bloom", W_RING, {0, -1500, 7500}, {0, 0, 0}, 0, 1, 2, [] { rail(4000, 1, 300); }, true},
    {"pipe", W_PIPE, {0, 1500, 8200}, {0, 0, 0}, 0, 0, 2, [] { rail(4000, 1, 300); }, false},
    {"pipe_inside", W_PIPE, {0, 7000, 6000}, {0, 0, 0}, 1, 1, 2, [] { rail(4000, 0.7f, 300); }, false},
    {"road", W_ROAD, {0, 700, 4200}, {0, 0, 0}, 0, 0, 2, [] { rail(1800, 0.7f, 400); }, false},
    {"road_wide", W_ROAD, {500, 1700, 4000}, {0, 0, 0}, 1, 0, 3, [] { rail(1800, 0.4f, 600); }, false},
    {"road_far", W_ROAD, {0, 700, 4200}, {0, 0, 0}, 0, 0, 2, [] { rail(1800, 0.7f, 400); }, false},
    {"road_growing", W_ROAD, {0, 700, 4200}, {0, 0, 0}, 0, 0, 2, [] { rail(1800, 0.7f, 400); }, false},
    {"whirl", W_WHIRL, {0, 900, 3000}, {0, 400, 0}, 0, 0, 2, [] { w_scene.scale[0] = 9, w_scene.scale[1] = 12; }, false},
    {"whirl_wide", W_WHIRL, {800, 300, 2600}, {0, 400, 0}, 1, 0, 5, [] { w_scene.scale[0] = 9, w_scene.scale[1] = 12; }, false},
    {"funnel", W_FUNNEL, {0, 900, 3000}, {0, 400, 0}, 0, 0, 3, [] { w_scene.scale[0] = 9, w_scene.scale[1] = 12; }, false},
    {"plant", W_PLANT, {0, 300, 1500}, {0, 100, 0}, 0, 1, 3, [] {}, false},
    {"snow", W_SNOW, {200, 100, 900}, {0, 0, 0}, 0, 1, 0, [] {}, false},
    {"snow_wide", W_SNOW, {-500, 300, 700}, {0, 0, 0}, 1, 1, 0, [] {}, false},
    {"filter", W_FILTER, {0, 500, 4000}, {0, 0, 0}, 0, 1, 40, [] {}, false},
    {"filter_wide", W_FILTER, {0, 500, 4000}, {0, 0, 0}, 1, 1, 57, [] {}, false},
    {"filter_dry", W_FILTER, {0, 500, 4000}, {0, 0, 0}, 0, 0, 3, [] {}, false},
};

V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
void look(const Scene& s) {
    const V3 z = unit(s.eye - s.to), x = unit(cross({0, 1, 0}, z)), y = cross(z, x);
    const V3 axes[3] = {x, y, z};
    for (int i = 0; i < 3; i++) {
        w_scene.view[i][0] = (float)axes[i].x, w_scene.view[i][1] = (float)axes[i].y, w_scene.view[i][2] = (float)axes[i].z;
        w_scene.view[i][3] = (float)-dot(axes[i], s.eye);
    }
}
double instructions() {
#ifdef __APPLE__
    rusage_info_v4 i;
    if (!proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t*)&i)) return (double)i.ri_instructions;
#endif
    return 0;
}

struct Picture { std::vector<uint8_t> rgb, edge; };
void keep(const std::string& name, const Picture& p) {
    std::ofstream f(folder + "/" + name, std::ios::binary);
    f.write((const char*)p.rgb.data(), (long)p.rgb.size()), f.write((const char*)p.edge.data(), (long)p.edge.size());
}
bool kept(const std::string& name, Picture* p) {
    std::ifstream f(folder + "/" + name, std::ios::binary);
    if (!f) return false;
    p->rgb.resize(640 * 480 * 3), p->edge.resize(640 * 480);
    f.read((char*)p->rgb.data(), (long)p->rgb.size()), f.read((char*)p->edge.data(), (long)p->edge.size());
    return (bool)f;
}
Picture seen(Machine& m) {
    GXFlush(), m.c.finish();
    Picture p;
    p.edge.assign(640 * 480, 0);
    for (int i = 0; i < 640 * 480; i++) {
        const picture::Rgba8 c = m.screen.look(m.c.back, i % 640, i / 640);
        p.rgb.push_back((uint8_t)c.r), p.rgb.push_back((uint8_t)c.g), p.rgb.push_back((uint8_t)c.b);
    }
    return p;
}
// Every build until a console has drawn into a swizzled surface (nv2a.h, bend_copy): the screen's copy stays linear, and bends of the
// ocean, the road and the whirlpool are cut at 8 pixels, the end of the chip's matrix. Then the picture isn't GX's, and how far off it is
// is only printed. The runs with the copy that is wanted keep their limits
bool cut;
// The contours are a pixel wide and may lie a pixel apart, so a few pixels may differ a lot: `apart` in a thousand by more than 32
void difference(const Picture& got, const Picture& want, const char* what, unsigned apart) {
    unsigned over8 = 0, over32 = 0, edges = 0, worst = 0;
    double mean = 0;
    for (size_t i = 0; i < want.edge.size(); i++) {
        if (want.edge[i]) { edges++; continue; }
        unsigned off = 0;
        for (size_t k = 0; k < 3; k++) off = std::max(off, (unsigned)abs(got.rgb[i * 3 + k] - want.rgb[i * 3 + k]));
        over8 += off > 8, over32 += off > 32, worst = std::max(worst, off), mean += off;
    }
    printf("  %-26s mean %.3f, worst %u, over 8: %u, over 32: %u (%u at edges)\n", what, mean / (640 * 480), worst, over8, over32, edges);
    if (cut) return;
    if (apart) CHECK(over32 * 1000 <= apart * want.edge.size() && mean / (640 * 480) < 0.075 * apart);
    else CHECK(over8 <= 5 && mean / (640 * 480) < 0.5);
}

void backdrop(bool wide) {
    camera(wide);
    static const uint32_t colors[4] = {0x305070FF, 0x907040FF, 0x40A060FF, 0xB0B0C0FF};
    const double z = -60000, w = 48000, h = 26000;
    for (int y = 0; y < 6; y++)
        for (int x = 0; x < 8; x++) {
            const double l = -w + x * w / 4, r = l + w / 4, t = h - y * h / 3, b = t - h / 3;
            plain_quad({l, t, z}, {r, t, z}, {r, b, z}, {l, b, z}, colors[(x + y * 3) % 4]);
        }
}

void run(const Scene& s) {
    printf("%s\n", s.name);
    Machine m(s.wide);
    m.screen.rounding = NvRounding::kNearest;    // the contour is where a sum is equal to a number, which fractions never are
    if (blind) m.c.m.on_draw = [](const rec::Nv&, const rec::DrawCall&) {}, m.c.on_immediate = [](chip::Chip&) {};
    m.c.m.regions.push_back({art->pixels.gpu, (uint8_t*)gxb_test_memory + art->pixels.gpu, kSeen - art->pixels.gpu});
    memset(&w_scene, 0, sizeof w_scene);
    w_scene.wide = s.wide, w_scene.in_water = s.in_water, w_scene.depth = 800;
    for (float& f : w_scene.scale) f = 1;
    s.set();
    look(s);
#ifdef WATER_WII
    wii::it.chip = &m.c, wii::it.on = s.kind != W_PLANT;     // it has no fog
    wii::it.clear({0, 0, 0, 0});
#endif
    m.show();
    backdrop(s.wide);
#ifdef WATER_WII
    GXFlush(), m.c.finish(), wii::it.take(m.screen, m.c.back);
#endif
    w_capture();
    w_make(s.kind);
    const std::string name = s.name;
    if (name == "road_growing") w_grow(0.6f);
    if (name.find("_far") != std::string::npos) w_far(1);
    for (int i = 0; i < s.steps - 2; i++) w_step(s.kind);
    camera(s.wide);
    GXLoadPosMtxImm(w_scene.view, GX_PNMTX0);

    const Cost before = m.so_far();
    const gx::Stats stats = gx::gx_stats;
    const double work = instructions();
    for (int i = 0; i < std::min(s.steps, 2); i++) w_step(s.kind);
    const double stepped = instructions();
    s.bloom ? w_bloom(s.kind) : w_draw(s.kind);
    const double drew = instructions();
    const Cost cost = m.so_far() - before;
    char line[64];
    snprintf(line, sizeof line, "%s", kOriginal ? "the game's own calls" : "ours");
    if (!blind) cost.print(line);
    printf("  %-34s %u vertices, %u bytes of ring, %u words; %.0f instructions for the steps, %.0f to draw\n", blind ? line : "", gx::gx_stats.vertices - stats.vertices,
           gx::gx_stats.ring_bytes - stats.ring_bytes, gx::gx_stats.words - stats.words, stepped - work, drew - stepped);
    if (blind) return;
    if (name == "filter_dry") CHECK(cost.passes == 0 && gx::gx_stats.words == stats.words);
    else CHECK(cost.pixels > 1000);

    const Picture got = seen(m);
    if (!pictures.empty()) m.screen.save(m.c.back, pictures + "/" + name + (kOriginal ? "_game" : "_ours") + ".ppm");
    if (kOriginal) {
        keep(name + ".chip", got);
#ifdef WATER_WII
        if (!wii::it.on) return;
        Picture real;
        for (const auto& c : wii::it.color) for (size_t k = 0; k < 3; k++) real.rgb.push_back((uint8_t)c[k]);
        real.edge = wii::it.edge;
        keep(name + ".wii", real);
        if (!pictures.empty()) wii::it.save(pictures + "/" + name + "_wii.ppm");
        difference(got, real, "the game's calls and GX", s.kind == W_PIPE && s.in_water ? 1000 : 20);    // there a texture bends itself
#endif
        return;
    }
    Picture want;
    const bool bends_itself = s.kind == W_PIPE && s.in_water && kept(name + ".wii", &want);     // right only with our second texture
    CHECK(kept(name + ".chip", &want));
    difference(got, want, "ours and the game's calls", bends_itself ? 1000 : 0);
    if (kept(name + ".wii", &want)) difference(got, want, "ours and GX", 20);
}
}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> only;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--pictures" && i + 1 < argc) pictures = argv[++i];
        else if (a == "--folder" && i + 1 < argc) folder = argv[++i];
        else if (a == "--blind") blind = true;
        else if (a == "--list") {
            for (const Scene& s : kScenes) printf("%s\n", s.name);
            return 0;
        } else only.push_back(a);
    }
    nv2a::bend_copy = nv2a::BEND_565;                     /* what is wanted once a console has shown it: nv2a.h */
    start_memory();
    art = new Art;
    w_texture = [](const char* name) { return art->find(name); };
    for (const Scene& s : kScenes)
        if (only.empty() || std::find(only.begin(), only.end(), s.name) != only.end()) run(s);
    if (kOriginal || blind) return 0;
    cut = true, nv2a::bend_copy = nv2a::BEND_LINEAR;
    const unsigned noted = gx::gx_note_count("ind_far");
    printf("with bends cut at 8 pixels:\n");
    for (const Scene& s : kScenes)
        if (only.empty() || std::find(only.begin(), only.end(), s.name) != only.end()) run(s);
    if (only.empty() || std::find(only.begin(), only.end(), "bowl") != only.end()) CHECK(gx::gx_note_count("ind_far") > noted);     // it bends by 12.7
    return 0;
}

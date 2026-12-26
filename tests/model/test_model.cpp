/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Loads, moves and draws made-up models through the game's J3D classes, the GX layer and the driver on tests/nv2a's chip, and
 * compares the picture with reference.h. run.py builds and runs this; tests can be named on the command line. */
#include <dirent.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <csetjmp>
#include <map>
#include <random>

#include "../nv2a/chip.h"
#include "../nv2a/picture.h"
#include "bridge.h"
#include "gxb/mem.h"
#include "models.h"
#include "reference.h"
#include "sdk/dvd/archive.h"
#include "sdk/gx/gx_calls.h"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#include <sanitizer/asan_interface.h>
#include <sanitizer/common_interface_defs.h>
#define FORBID(p, n) ASAN_POISON_MEMORY_REGION(p, n)
#define ALLOW(p, n) ASAN_UNPOISON_MEMORY_REGION(p, n)
#define AT_DEATH(f) __sanitizer_set_death_callback(f)
#endif
#endif
#ifndef FORBID
#define FORBID(p, n) (void)0
#define ALLOW(p, n) (void)0
#define AT_DEATH(f) (void)(f)
#endif

extern "C" {
uintptr_t gxb_test_memory;
void gxb_log_stub(const char* text) { printf("without a driver: %s\n", text); }
}

using namespace gxb;
using namespace models;
using reference3d::Lamp;

namespace {

uint32_t seed = 1;
std::string pictures, converted;

/* ---- memory ----
 * The console's: a physical address is a place in one block. The game's own memory is in there too, because GX cuts addresses to 29 * bits. Every piece has forbidden bytes behind it. */
const uint32_t kTexels = 0x02A00000, kTexelBytes = 8u << 20, kShapes = kTexels + kTexelBytes, kShapeBytes = 32u << 20, kHeap = 0x06000000, kEnd = 0x10000000, kBlock = 0x20000000;
uint32_t heap_used = kHeap;
std::map<uintptr_t, size_t> pieces;
size_t taken = 0;

void* take(unsigned long size, unsigned align) {
    align = std::max(align, 16u);
    heap_used = (heap_used + 32 + align - 1) & ~(align - 1);
    if (heap_used + size > kEnd) rec::fail("the test's own memory is full");
    uint8_t* const p = (uint8_t*)gxb_test_memory + heap_used;
    heap_used += (uint32_t)((size + 15) & ~15ul);
    ALLOW(p, size);
    memset(p, 0xCD, size);                          /* what a new block holds is anyone's guess */
    pieces[(uintptr_t)p] = size, taken += size;
    return p;
}
void give(void* p) {
    if (!p) return;
    const auto it = pieces.find((uintptr_t)p);
    if (it == pieces.end()) rec::fail("a block that wasn't made was given back");
    taken -= it->second;
    FORBID(p, it->second);
    pieces.erase(it);
}
void start_memory() {
    uint8_t* const p = (uint8_t*)mmap(nullptr, 2ul * kBlock, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) rec::fail("no memory");
    gxb_test_memory = ((uintptr_t)p + kBlock - 1) & ~(uintptr_t)(kBlock - 1);
    FORBID((uint8_t*)gxb_test_memory + kHeap, kEnd - kHeap);
    b_take = take, b_give = give;
}

/* ---- broken files ---- */
jmp_buf back_to;
bool may_stop = false;
std::string stopped;
void stop(const char* message) {
    stopped = message;
    if (!may_stop) printf("stopped: %s\n", message), rec::fail("a good file was refused");
    longjmp(back_to, 1);
}

/* ---- the art ---- */
uint32_t argb(int a, int r, int g, int b) { return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b; }
struct Art {
    files::Pixels pixels{kTexels, 4u << 20};
    std::vector<std::unique_ptr<files::Texture>> all;
    files::Texture* texture(const char* name, int w, int h, uint32_t (*color)(int x, int y)) {
        all.push_back(std::make_unique<files::Texture>());
        files::Texture& t = *all.back();
        t.name = name, t.w = w, t.h = h;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) t.argb.push_back(color(x, y));
        files::convert(pixels, t, files::A8R8G8B8, 6);
        return &t;
    }
    /* soft, so that a hundredth of a texel doesn't matter */
    files::Texture *waves = texture("waves", 64, 64, [](int x, int y) { return argb(255, 140 + (int)(100 * sin(x * 0.0981748)), 140 + (int)(100 * cos(y * 0.0981748)), 128); });
    files::Texture *bars = texture("bars", 32, 32, [](int x, int y) { return argb(255, 200, 128 + (int)(100 * sin((x + y) * 0.196350)), 60); });
    files::Texture *holes = texture("holes", 32, 32, [](int x, int y) { return argb(128 + (int)(120 * sin(x * 0.392699) * cos(y * 0.392699)), 250, 220, 120); });
    files::Texture *glass = texture("glass", 32, 32, [](int x, int y) { return argb(120 + (int)(80 * sin(x * 0.196350)), 80, 160, 200 + (int)(40 * cos(y * 0.196350))); });
};

/* ---- the machine ---- */
struct Machine {
    Art art;
    chip::Chip c{1024 * 1024 / 4, 256 * 1024};
    picture::Screen screen;
    uint32_t shapes_used = 0;
    Matrix eye;
    Lamp lamp;
    explicit Machine(bool look = true) {
        c.check_twice = false;
        if (look) screen.attach(c);
        c.m.regions.push_back({kTexels, art.pixels.memory.data(), (uint32_t)art.pixels.memory.size()});
        c.m.regions.push_back({kShapes, (uint8_t*)gxb_test_memory + kShapes, kShapeBytes});
        gx::gx_stats = gx::Stats{};
        nv2a::start(chip::config(c));
        GXInit(take(gx::kFifoUsed + 64, 32), gx::kFifoUsed + 64);
        gx::gx_set_target(gx::Target{0, 12, 1, 1, 640, 480, 16777215.0f, 0});
        GXSetViewport(0, 0, 640, 456, 0, 1), GXSetScissor(0, 0, 640, 456);
        GXSetPixelFmt(0, 0), GXSetColorUpdate(1), GXSetAlphaUpdate(0);
        b_start();
        camera({{{1, 1, 1}}, {{1500, -3000, 0}}, {{0, 0, -400}}});
        light({{150, 200, 100}}, {1, 0.9f, 0.8f, 1});
        c.on_log = [](const char* l) { printf("  the layer says: %s\n", l); };
    }
    ~Machine() { gx::gx_set_driver(nullptr); }

    void camera(const Pose& p) {
        eye = matrix(p);
        float m[3][4];
        eye.floats(m), b_view(m);
        const reference3d::Screen s;
        const float n = (float)s.near, f = (float)s.far;
        const float projection[4][4] = {{(float)(1 / s.wide), 0, 0, 0}, {0, (float)(1 / s.tall), 0, 0}, {0, 0, -n / (f - n), -f * n / (f - n)}, {0, 0, -1, 0}};
        GXSetProjection(projection, 0);
    }
    void light(const std::array<double, 3>& at, const reference::Color& color) {        /* as the camera sees it */
        lamp = {at, color};
        GXLightObj o;
        GXInitLightAttn(&o, 1, 0, 0, 1, 0, 0);
        GXInitLightPos(&o, (float)at[0], (float)at[1], (float)at[2]), GXInitLightDir(&o, 0, 0, -1);
        GXInitLightColor(&o, GXColor{(u8)lround(color.r * 255), (u8)lround(color.g * 255), (u8)lround(color.b * 255), 255});
        GXLoadLightObjImm(&o, 1);
    }
    /* As src/sdk/dvd does it: the file for the CPU, the parts for the GPU, addresses filled in by the game's own loader */
    uint8_t* load(const Written& w) {
        gxb::arc::GpuParts gpu = {};
        const std::vector<uint8_t>* const parts[2] = {&w.vertices, &w.commands};
        for (int i = 0; i < 2; i++) {
            shapes_used = (shapes_used + 127) & ~127u;
            CHECK(shapes_used + parts[i]->size() <= kShapeBytes);
            memcpy((uint8_t*)gxb_test_memory + kShapes + shapes_used, parts[i]->data(), parts[i]->size());
            gpu.at[gxb::arc::kVertices + i] = kShapes + shapes_used, gpu.size[gxb::arc::kVertices + i] = (uint32_t)parts[i]->size();
            shapes_used += (uint32_t)parts[i]->size();
        }
        uint8_t* const file = (uint8_t*)take(w.file.size(), 32);
        memcpy(file, w.file.data(), w.file.size());
        if (const char* wrong = gxb::arc::fill_file(file, (uint32_t)w.file.size(), gpu)) printf("%s\n", wrong), rec::fail("the file loader refuses the model");
        return file;
    }
    uint8_t* load(const std::vector<uint8_t>& animation) {
        uint8_t* const file = (uint8_t*)take(animation.size(), 32);
        memcpy(file, animation.data(), animation.size());
        return file;
    }
    void clear(uint32_t v = 0xFF203048) {
        done();
        for (size_t i = 0; i < 640 * 480; i++) memcpy(&screen.color[c.back - chip::COLOR_A + i * 4], &v, 4);
        const uint32_t far = 0xFFFFFF00;
        for (size_t i = 0; i < 640 * 480; i++) memcpy(&screen.depth[i * 4], &far, 4);
    }
    void done() { GXFlush(), c.finish(); }
    static unsigned draws() { return gx::gx_stats.draws - gx::gx_stats.joined; }
};
const reference::Color kBack = {0x20 / 255.0f, 0x30 / 255.0f, 0x48 / 255.0f, 1};

/* How many pixels differ by more than `allowed`. Those where rounding decides between in and out are left out. */
int compare(Machine& m, const reference3d::Screen& want, const std::string& name, int allowed = 4, int most_edges = 8) {
    m.done();
    int wrong = 0, worst = 0, edges = 0, changed = 0, first = -1;
    for (int y = 0; y < 480; y++)
        for (int x = 0; x < 640; x++) {
            const size_t i = (size_t)(y * 640 + x);
            const reference::Color& w = want.pixels[i];
            const picture::Rgba8 g = m.screen.look(m.c.back, x, y);
            changed += abs(g.r - 0x20) + abs(g.g - 0x30) + abs(g.b - 0x48) > 6;
            if (want.edge[i]) { edges++; continue; }
            const int off = std::max({abs(g.r - (int)lround(w.r * 255)), abs(g.g - (int)lround(w.g * 255)), abs(g.b - (int)lround(w.b * 255))});
            worst = std::max(worst, off);
            if (off > allowed && !wrong++) first = (int)i;
        }
    if (!pictures.empty()) {
        m.screen.save(m.c.back, pictures + "/" + name + ".ppm");
        FILE* f = fopen((pictures + "/" + name + "_reference.ppm").c_str(), "wb");
        fprintf(f, "P6 640 480 255\n");
        for (const auto& p : want.pixels) for (float v : {p.r, p.g, p.b}) fputc((int)lround(v * 255), f);
        fclose(f);
    }
    printf("  %s: %d pixels drawn, off by %d at most, %d on edges left out\n", name.c_str(), changed, worst, edges);
    if (wrong > 4) {                                /* a silhouette may be a hair off where a joint's turn was rounded */
        const picture::Rgba8 g = m.screen.look(m.c.back, first % 640, first / 640);
        const reference::Color& w = want.pixels[(size_t)first];
        printf("  %d pixels are wrong, the first at %d, %d: %d %d %d, wanted %.0f %.0f %.0f\n", wrong, first % 640, first / 640, g.r, g.g, g.b, w.r * 255,
               w.g * 255, w.b * 255);
        rec::fail("the picture isn't the reference's", wrong);
    }
    if (changed < 2000) rec::fail("nothing was drawn", changed);
    if (edges * 100 > 640 * 480 * most_edges) rec::fail("too much was left out", edges);
    return changed;
}

/* ---- shapes ---- */
Color8 shade(double a, double b) {
    return {{(uint8_t)lround(170 + 80 * sin(a)), (uint8_t)lround(170 + 80 * cos(b)), (uint8_t)lround(170 + 80 * sin(a + b)), 255}};
}
/* A ball of bands, clockwise from outside. The seam has its own vertices */
Shape ball(float radius, int around, int bands, int joint, bool strips = false) {
    Shape s;
    for (int y = 0; y <= bands; y++)
        for (int x = 0; x <= around; x++) {
            const double a = x * 2 * 3.14159265358979 / around, b = y * 3.14159265358979 / bands;
            const std::array<float, 3> n = {{(float)(sin(b) * cos(a)), (float)cos(b), (float)(sin(b) * sin(a))}};
            s.v.push_back({{{n[0] * radius, n[1] * radius, n[2] * radius}}, n, shade(a, b), (float)x * 2 / (float)around, (float)y / (float)bands, 0});
        }
    /* positions as the file keeps them, so that the reference has the same */
    for (Vertex& v : s.v) for (float& x : v.p) x = (float)lround(x * 4) / 4;
    Batch b;
    b.palette = {(uint16_t)joint}, b.strip = strips;
    for (int y = 0; y < bands; y++) {
        const int row = y * (around + 1);
        if (strips) {                               /* one strip for all bands, joined by empty triangles */
            if (y) b.index.push_back(b.index.back()), b.index.push_back((uint16_t)row);
            for (int x = 0; x <= around; x++) b.index.push_back((uint16_t)(row + x)), b.index.push_back((uint16_t)(row + x + around + 1));
        } else {
            for (int x = 0; x < around; x++) for (int k : {0, 1, around + 1, 1, around + 2, around + 1}) b.index.push_back((uint16_t)(row + x + k));
        }
    }
    s.batches = {b};
    return s;
}
Shape box(float w, float h, float d, int joint) {
    Shape s;
    Batch b;
    b.palette = {(uint16_t)joint};
    for (int axis = 0; axis < 3; axis++)
        for (int side = -1; side <= 1; side += 2) {
            const int u = (axis + 1) % 3, v = (axis + 2) % 3;
            const float size[3] = {w, h, d};
            const uint16_t at = (uint16_t)s.v.size();
            for (int i = 0; i < 4; i++) {
                Vertex x = {};
                const float a = i & 1 ? 1.0f : -1.0f, c = i & 2 ? 1.0f : -1.0f;
                x.p[(size_t)axis] = size[axis] * (float)side, x.p[(size_t)u] = size[u] * a, x.p[(size_t)v] = size[v] * c;
                x.n[(size_t)axis] = (float)side, x.c = shade(i + axis, side * 2 + i), x.u = a, x.v = c * 0.5f;
                s.v.push_back(x);
            }
            const std::array<int, 6> front = {{0, 2, 1, 1, 2, 3}}, back = {{0, 1, 2, 1, 3, 2}};
            for (int i : side > 0 ? front : back) b.index.push_back((uint16_t)(at + i));
        }
    s.batches = {b};
    return s;
}
/* A flat square that is seen from both sides if its material says so */
Shape card(float w, float h, int joint) {
    Shape s;
    Batch b;
    b.palette = {(uint16_t)joint}, b.index = {0, 1, 2, 1, 3, 2};
    for (int i = 0; i < 4; i++) {
        const float x = i & 1 ? 1.0f : -1.0f, y = i & 2 ? -1.0f : 1.0f;
        s.v.push_back({{{x * w, y * h, 0}}, {{0, 0, 1}}, shade(i, i * 2), (x + 1) / 2, (1 - y) / 2, 0});
    }
    s.batches = {b};
    return s;
}
/* A tube along a chain of joints, each `length` above the one before. A ring belongs to one joint or, between two, to both. One
 * batch reaches `reach` rings, so its palette has as many entries */
void tube(Model& m, int joints, float length, float radius, int around, int reach) {
    const int material = (int)m.shapes.size();
    for (int i = 0; i < joints; i++) m.joints.push_back({"bone" + std::to_string(i), i - 1, {{{1, 1, 1}}, {{0, 0, 0}}, {{0, i ? length : 0, 0}}}, {}});
    m.joints[0].shapes.push_back(material);
    struct Ring { int matrix; float height; bool own; };
    std::vector<Ring> rings;
    for (int i = 0; i < joints; i++) {
        rings.push_back({i, (float)i * length, true});
        if (i + 1 < joints) m.envelopes.push_back({{{i, 0.75f}, {i + 1, 0.25f}}}), rings.push_back({joints + i, ((float)i + 0.5f) * length, false});
    }
    Shape s;
    s.skinned = true;
    for (size_t first = 0; first + 1 < rings.size(); first += (size_t)reach - 1) {
        Batch b;
        const uint16_t start = (uint16_t)s.v.size();
        const int count = (int)std::min(rings.size() - first, (size_t)reach);
        for (int r = 0; r < count; r++) {
            const Ring& ring = rings[first + (size_t)r];
            b.palette.push_back((uint16_t)ring.matrix);
            for (int x = 0; x <= around; x++) {
                const double a = x * 2 * 3.14159265358979 / around;
                Vertex v = {{{(float)lround(radius * cos(a) * 4) / 4, ring.own ? 0 : ring.height, (float)lround(radius * sin(a) * 4) / 4}},
                            {{(float)cos(a), 0, (float)sin(a)}}, shade(a, ring.height * 0.05), (float)x * 2 / (float)around, ring.height * 0.01f, r};
                s.v.push_back(v);
            }
            for (int x = 0; r && x < around; x++)
                for (int k : {0, around + 1, 1, 1, around + 1, around + 2}) b.index.push_back((uint16_t)(start + (r - 1) * (around + 1) + x + k));
        }
        s.batches.push_back(b);
    }
    m.shapes.push_back(s);
}
Material material(const char* name, int texture, int mode = 1) {
    Material x;
    x.name = name, x.texture = texture, x.mode = mode;
    return x;
}

/* ---- one model on the screen ---- */
struct Actor {
    Machine& machine;
    const Model& model;
    void *data, *made, *buffer;
    Matrix base;
    std::vector<Pose> poses;
    unsigned changes, hidden = 0;
    Actor(Machine& m, const Model& what, unsigned change = 0) : machine(m), model(what), changes(change) {
        data = b_load(m.load(models::write(what)));
        CHECK(data);
        made = b_model(data, change), buffer = b_buffer(made, 4);
        b_add(buffer, made);
    }
    void place(const Pose& p) {
        base = matrix(p);
        Pose own = p;
        own.scale = {{1, 1, 1}};
        float m[3][4];
        matrix(own).floats(m), b_place(made, m, p.scale.data());
    }
    void step() { b_joints(made); }
    void look() { b_change(made, changes), b_look(made); }
    void draw() { b_draw(buffer, 0), b_draw(buffer, 1); }
    void compare_with(const Model& description, const std::string& name, int allowed = 4) {
        reference3d::Screen want;
        want.clear(kBack), want.lamp = machine.lamp, want.eye = machine.eye;
        machine.clear();
        step(), look(), draw();
        reference3d::model(want, description, machine.eye, base, poses, hidden);
        compare(machine, want, name, allowed);
    }
    void compare_with(const std::string& name) { compare_with(model, name); }
};

/* ---- rigid ---- */
Model toys(Machine& m) {
    Model t;
    t.textures = {m.art.waves, m.art.bars, m.art.holes, m.art.glass};
    t.joints = {{"root", -1, {}, {0}},
                {"arm", 0, {{{1, 1, 1}}, {{4000, 9000, -3000}}, {{90, 30, 10}}}, {1}},
                {"hand", 1, {{{1.5f, 1.5f, 1.5f}}, {{-9000, 0, 12000}}, {{0, 45, 0}}}, {2}},
                {"lid", 0, {{{1, 1, 1}}, {{2000, 5000, 0}}, {{-90, 10, 40}}}, {3}}};
    t.materials = {material("ball", 0), material("box", 1), material("net", 2, 2), material("pane", 3, 4)};
    t.materials[2].cull = 0, t.materials[3].cull = 0, t.materials[3].vertex_color = false, t.materials[3].color = {{250, 240, 200, 200}};
    t.shapes = {ball(50, 24, 12, 0), box(30, 20, 25, 1), ball(18, 16, 8, 2), card(45, 45, 3)};
    return t;
}
void rigid() {
    Machine m;
    const Model t = toys(m);
    Actor a(m, t);
    CHECK(b_joint_count(a.data) == 4 && b_shape_count(a.data) == 4 && b_material_count(a.data) == 4);
    a.place({{{1, 1, 1}}, {{1000, 2000, 3000}}, {{0, -10, 0}}});
    a.compare_with("rigid");
    a.place({{{1.25f, 1.25f, 1.25f}}, {{-3000, 20000, 0}}, {{20, 0, -30}}});
    m.camera({{{1, 1, 1}}, {{2500, 2000, 500}}, {{10, 5, -450}}});
    a.compare_with("rigid_turned");
}


/* ---- skinned: one joint or two for a vertex, more matrices than GX has slots, strips ---- */
Model snake(Machine& m, int reach, bool floats) {
    Model t;
    t.textures = {m.art.waves};
    t.materials = {material("skin", 0)};
    t.materials[0].light = true;
    tube(t, 8, 24, 16, 16, reach);
    t.shapes[0].floats = floats;
    return t;
}
/* Turns that the game's table of sines has exactly */
void bend(Actor& a, int turn) {
    a.poses.clear();
    for (size_t i = 0; i < a.model.joints.size(); i++) {
        Pose p = a.model.joints[i].pose;
        p.turn = {{turn / 3, (int)i * 192, i ? turn : 0}};
        a.poses.push_back(p);
    }
}
/* Through an animation of one frame, so that the game's joints get the reference's poses */
void move_joints(Actor& a, int turn) {
    bend(a, turn);
    std::vector<JointTracks> all;
    for (const Pose& p : a.poses) {
        JointTracks j;
        for (size_t k = 0; k < 3; k++) j[k] = {{0, p.scale[k], 0}}, j[3 + k] = {{0, (float)p.turn[k], 0}}, j[6 + k] = {{0, p.place[k], 0}};
        all.push_back(j);
    }
    b_move(a.data, b_animation(a.machine.load(models::joints_keyed(10, all))));
}
void skinned() {
    for (const int reach : {2, 5, 10, 15}) {        /* 10 is what GX has; the PC tool goes to 16 with what fits the vertex programs */
        Machine m;
        const Model t = snake(m, reach, reach == 5);
        Actor a(m, t);
        a.place({{{1, 1, 1}}, {{0, 5000, 0}}, {{10, -90, 60}}});
        a.compare_with("skinned_" + std::to_string(reach));
        move_joints(a, 2592);
        a.compare_with("skinned_" + std::to_string(reach) + "_bent");
    }
}
void strips() {
    Machine m;
    Model t;
    t.textures = {m.art.bars};
    t.joints = {{"root", -1, {}, {0}}};
    t.materials = {material("strip", 0)};
    t.shapes = {ball(60, 23, 11, 0, true)};
    t.shapes[0].floats = true;
    Actor a(m, t);
    a.place({{{1, 1, 1}}, {{0, 0, 0}}, {{0, 0, 100}}});
    a.compare_with("strips");
}
void billboards() {
    Machine m;
    Model t;
    t.textures = {m.art.waves, m.art.bars};
    t.joints = {{"root", -1, {}, {}}, {"flat", 0, {{{1.5f, 1, 1}}, {{5000, 9000, 1000}}, {{-50, 0, 0}}}, {0}}, {"upright", 0, {{{1, 1, 1}}, {{0, 12000, 0}}, {{50, 0, 0}}}, {1}}};
    t.materials = {material("flat", 0), material("upright", 1)};
    t.materials[0].cull = t.materials[1].cull = 0;
    t.shapes = {card(35, 35, 1), card(25, 50, 2)};
    t.shapes[0].type = GXB_MTX_BILLBOARD, t.shapes[1].type = GXB_MTX_Y_BILLBOARD;
    Actor a(m, t);
    CHECK(b_joint_type(a.data, 1) == 1 && b_joint_type(a.data, 2) == 2);
    a.place({{{1, 1, 1}}, {{1000, 3000, 500}}, {{0, 0, 80}}});
    a.compare_with("billboards");
}
/* ---- what a material can say ---- */
void materials() {
    Machine m;
    Model t = toys(m);
    t.materials[0].light = true, t.materials[0].ambient = {{40, 60, 80, 255}};
    t.materials[1].move = {2, 1.5f, 0.25f, 0.125f, 6000};
    t.materials[1].registers = true, t.materials[1].c0 = {{200, 255, 90, 255}}, t.materials[1].k0 = {{255, 180, 220, 255}};
    t.materials[2].texture = -1, t.materials[2].mode = 1, t.materials[2].vertex_color = false, t.materials[2].color = {{200, 90, 30, 255}};
    t.materials[2].light = true;
    for (const char* kind : {"bdl4", "bmd3"}) {
        t.kind = kind;
        /* As the game opens a .bmd, its materials have no ambient color of their own: the light's stays */
        if (t.kind[1] == 'm') GXSetChanAmbColor(4, GXColor{50, 50, 50, 255}), t.materials[0].ambient = {{50, 50, 50, 255}};
        Actor a(m, t);
        a.place({{{1.5f, 1.5f, 1.5f}}, {{1000, 2000, 3000}}, {{0, -20, 100}}});
        a.compare_with("materials_" + t.kind);
    }
}
void surroundings() {
    for (const bool skin : {false, true}) {
        Machine m;
        Model t;
        if (skin) t = snake(m, 10, false), t.materials[0].light = false;
        else {
            t.joints = {{"root", -1, {}, {0}}};
            t.materials = {material("mirror", 0)};
            t.shapes = {ball(60, 24, 12, 0)};
        }
        t.textures = {m.art.bars};
        t.materials[0].source = 1, t.materials[0].mapping = 6;
        Actor a(m, t);
        if (skin) move_joints(a, 2592);
        a.place({{{1, 1, 1}}, {{3000, 5000, 2000}}, {{10, skin ? -90.0f : 0.0f, 80}}});
        a.compare_with(skin ? "surroundings_skinned" : "surroundings");
    }
}

/* ---- animations: every kind, at frames between keys too ---- */
enum { MAT_COLOR = 1, TEX_MATRIX = 0x200, TEX_NUMBER = 0x20000, REGISTERS = 0x3000000 };    /* what MaterialAnmBuffer asks for */
Names names_of(const Model& m) {
    Names n;
    for (const Material& x : m.materials) n.push_back(x.name);
    return n;
}
const float kFrames[] = {0, 3.5f, 10, 14.25f, 19};
std::string at(const char* name, float frame) { return std::string(name) + "_" + std::to_string((int)frame); }

void joints() {
    for (const bool keyed : {true, false}) {
        Machine m;
        const Model t = snake(m, 10, false);
        Actor a(m, t);
        a.place({{{1, 1, 1}}, {{0, 5000, 0}}, {{10, -70, 80}}});
        std::vector<JointTracks> tracks;
        std::vector<std::array<std::vector<float>, 9>> values;
        for (size_t i = 0; i < t.joints.size(); i++) {
            const Pose& p = t.joints[i].pose;
            JointTracks j;
            for (size_t k = 0; k < 3; k++) {
                j[k] = {{0, 1, 0}}, j[6 + k] = {{0, p.place[k], 0}};
                j[3 + k] = {{0, 0, 0}, {10, (float)((int)(k + i) % 3 - 1) * 1500, 40}, {20, (float)(k * 700), -30}};
            }
            if (i == 3) j[0] = j[2] = {{0, 1, 0}, {20, 1.4f, 0.01f}};
            if (i == 5) j[7] = {{0, p.place[1], 0.5f}, {12, p.place[1] + 6, 0}, {20, p.place[1], 0}};
            tracks.push_back(j);
            values.emplace_back();
            for (size_t k = 0; k < 9; k++) for (int f = 0; f <= 20; f++) values.back()[k].push_back((float)(k >= 3 && k < 6 ? trunc(value(j[k], f)) : value(j[k], f)));
        }
        void* const move = b_animation(m.load(keyed ? joints_keyed(20, tracks) : joints_full(20, values)));
        CHECK(move);
        for (const float frame : kFrames) {
            b_frame(move, frame), b_move(a.data, move);
            a.poses.clear();
            for (size_t i = 0; i < tracks.size(); i++) {
                /* bca has whole frames only, and takes the nearest */
                Pose p;
                float real[9];
                b_moved(move, (int)i, real);
                for (size_t k = 0; k < 9; k++) {
                    const double v = keyed ? value(tracks[i][k], frame) : values[i][k][(size_t)(frame + 0.5f)];
                    CHECK(fabs(v - real[k]) < (k >= 3 && k < 6 ? 2 : 0.01));
                    if (k < 3) p.scale[k] = (float)v;
                    else if (k < 6) p.turn[k - 3] = (int)real[k] & ~3;      /* the game's table of sines has a step for each 4 */
                    else p.place[k - 6] = (float)v;
                }
                a.poses.push_back(p);
            }
            a.compare_with(t, at(keyed ? "bck" : "bca", frame), 8);
        }
    }
}
/* One animation of materials, at every frame: `now` changes the description as the file says */
template <class F> void changing(const char* name, unsigned flags, int kind, const std::vector<uint8_t>& file, Machine& m, const Model& t, F now) {
    Actor a(m, t, flags);
    a.place({{{1.3f, 1.3f, 1.3f}}, {{1000, 2000, 3000}}, {{0, -20, 80}}});
    void* const move = b_animation(m.load(file));
    CHECK(move);
    b_attach(a.data, move, kind);
    for (const float frame : kFrames) {
        b_frame(move, frame);
        Model then = t;
        for (size_t i = 0; i < then.materials.size(); i++) now(then.materials[i], i, frame);
        a.compare_with(then, at(name, frame), 5);
    }
}
ColorTrack wave(int i) {
    ColorTrack c;
    for (size_t k = 0; k < 4; k++) c[k] = {{0, 250, 0}, {10, 120 + (float)((i + (int)k) % 4) * 30, -3}, {20, 200, 5}};
    if (i != 3) c[3] = {{0, 255, 0}};
    return c;
}
uint8_t byte(double v) { return (uint8_t)std::min(255.0, std::max(0.0, trunc(v))); }
void colors() {
    Machine m;
    Model t = toys(m);
    for (Material& x : t.materials) x.vertex_color = false;
    std::vector<ColorTrack> tracks;
    std::vector<std::array<std::vector<float>, 4>> values;
    for (int i = 0; i < 4; i++) {
        tracks.push_back(wave(i)), values.emplace_back();
        for (size_t k = 0; k < 4; k++) for (int f = 0; f <= 20; f++) values.back()[k].push_back((float)byte(value(tracks.back()[k], f)));
    }
    changing("bpk", MAT_COLOR, B_COLOR, colors_keyed(20, names_of(t), tracks), m, t, [&](Material& x, size_t i, float f) {
        for (size_t k = 0; k < 4; k++) x.color[k] = byte(value(tracks[i][k], f));
    });
    changing("bpa", MAT_COLOR, B_COLOR, colors_full(20, names_of(t), values), m, t, [&](Material& x, size_t i, float f) {
        for (size_t k = 0; k < 4; k++) x.color[k] = (uint8_t)values[i][k][(size_t)(f + 0.5f)];
    });
}
void moving_textures() {
    Machine m;
    Model t = toys(m);
    std::vector<std::array<Track, 5>> moves;
    for (int i = 0; i < 4; i++) {
        const float k = 1 + (float)i * 0.25f;
        moves.push_back({{{{0, k, 0}, {20, 2, 0}}, {{0, 1, 0}, {20, k, 0.02f}}, {{0, 0, 100}, {20, 8000 - (float)i * 5000, 300}}, {{0, 0, 0}, {20, 1, 0.05f}}, {{0, 0.25f, 0}}}});
    }
    changing("btk", TEX_MATRIX, B_TEXTURE_MATRIX, texture_matrix(20, names_of(t), moves), m, t, [&](Material& x, size_t i, float f) {
        const auto& v = moves[i];
        x.move = {(float)value(v[0], f), (float)value(v[1], f), (float)value(v[3], f), (float)value(v[4], f), (int)value(v[2], f)};
    });
}
void tev_registers() {
    Machine m;
    Model t = toys(m);
    std::vector<ColorTrack> c, k;
    for (int i = 0; i < 4; i++) t.materials[(size_t)i].registers = true, c.push_back(wave(i)), k.push_back(wave(i + 1)), k.back()[3] = {{0, 255, 0}};
    changing("brk", REGISTERS, B_REGISTER, registers(20, names_of(t), c, k), m, t, [&](Material& x, size_t i, float f) {
        for (size_t n = 0; n < 4; n++) x.c0[n] = (int)value(c[i][n], f), x.k0[n] = byte(value(k[i][n], f));
    });
}
void patterns() {
    Machine m;
    Model t = toys(m);
    /* Of one size, as on GX: changing a texture doesn't change how its coordinates are scaled */
    std::vector<std::vector<float>> which(4);
    t.materials[0].texture = 1;
    for (int i = 0; i < 4; i++) for (int f = 0; f <= 20; f++) which[(size_t)i].push_back((float)(1 + (i + f / 4) % 3));
    changing("btp", TEX_NUMBER, B_PATTERN, pattern(20, names_of(t), which), m, t, [&](Material& x, size_t i, float f) { x.texture = (int)which[i][(size_t)f]; });
}
void hidden() {
    Machine m;
    const Model t = toys(m);
    Actor a(m, t);
    a.place({{{1.3f, 1.3f, 1.3f}}, {{1000, 2000, 3000}}, {{0, -20, 80}}});
    std::vector<std::vector<float>> seen(4);
    for (size_t i = 0; i < 4; i++) for (int f = 0; f <= 20; f++) seen[i].push_back((float)((f / 3 + (int)i) % 3 != 0));
    void* const move = b_animation(m.load(visibility(20, seen)));
    CHECK(move);
    for (const float frame : kFrames) {
        b_frame(move, frame), b_hide(a.made, move);
        a.hidden = 0;
        for (size_t i = 0; i < 4; i++) a.hidden |= (unsigned)(seen[i][(size_t)frame] == 0) << i;
        a.compare_with(t, at("bva", frame));
    }
}

/* ---- several models with one set of data, and two steps for one picture ---- */
void crowd() {
    Machine m;
    const Model t = toys(m);
    void* const data = b_load(m.load(models::write(t)));
    std::vector<void*> made;
    std::vector<Matrix> base;
    void* buffer = nullptr;
    for (int i = 0; i < 5; i++) {
        made.push_back(b_model(data, 0));
        if (!i) buffer = b_buffer(made[0], 8);
        b_add(buffer, made.back());
        const Pose p = {{{1, 1, 1}}, {{i * 992, i * 4000, 0}}, {{(float)i * 80 - 160, (float)(i % 2) * 60 - 40, (float)i * -40}}};
        float place[3][4];
        const float scale[3] = {1, 1, 1};
        base.push_back(matrix(p)), base.back().floats(place), b_place(made.back(), place, scale);
    }
    const auto picture = [&](int steps, unsigned out, const std::string& name, bool entry = false) {
        reference3d::Screen want;
        want.clear(kBack), want.lamp = m.lamp, want.eye = m.eye;
        m.clear();
        for (void* x : made) for (int i = 0; i < steps; i++) b_joints(x), b_look(x);
        const gx::Stats before = gx::gx_stats;
        if (entry) b_entry(made.data(), (int)made.size(), 2);       /* far ones first */
        else b_draw(buffer, 0), b_draw(buffer, 1);
        m.done();
        /* all solid ones, then all see-through ones in the order they were added */
        for (int pass = 1; pass <= 2; pass++)
            for (size_t k = 0; k < made.size(); k++) {
                const size_t i = entry && pass == 2 ? made.size() - 1 - k : k;
                if (!(out >> i & 1)) reference3d::model(want, t, m.eye, base[i], {}, 0, pass);
            }
        compare(m, want, name);
        return std::array<unsigned, 2>{{gx::gx_stats.draws - before.draws, gx::gx_stats.words - before.words}};
    };
    picture(1, 0, "crowd");
    const auto once = picture(1, 0, "crowd_again"), twice = picture(2, 0, "crowd_two_steps");
    CHECK(once[0] == 20 && twice == once);
    b_remove(buffer, made[1]), b_remove(buffer, made[3]);
    CHECK(picture(2, 1u << 1 | 1u << 3, "crowd_without_two")[0] == 12);
    b_add(buffer, made[1]), b_add(buffer, made[3]);
    CHECK(picture(1, 0, "crowd_entered", true)[0] == 20);
}

/* ---- what a small galaxy costs ---- */
double now_us() { return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
const gx::Driver* no_gpu();
void cost() {
    Machine m(false);
    struct Kind {
        const char* name; Model model; int count; bool moving;
        void *data = nullptr, *buffer = nullptr, *move = nullptr;
        std::vector<void*> made = {};
    };
    std::vector<Kind> kinds;
    const auto still = [&](int shapes, int around, int bands, float size) {
        Model t;
        t.textures = {m.art.waves, m.art.bars, m.art.holes, m.art.glass};
        t.joints = {{"root", -1, {}, {}}};
        for (int i = 0; i < shapes; i++) {
            t.joints[0].shapes.push_back(i);
            t.materials.push_back(material(("stuff" + std::to_string(i)).c_str(), i % 4, i % 8 == 7 ? 4 : 1)), t.materials.back().light = true;
            t.shapes.push_back(ball(size, around, bands, 0));
        }
        return t;
    };
    const auto alive = [&](int joints, int parts) {
        Model t;
        t.textures = {m.art.waves};
        tube(t, joints, 20, 12, 12, 10);
        t.materials = {material("body0", 0)}, t.materials[0].light = true;
        for (int i = 1; i < parts; i++) {
            t.shapes.push_back(t.shapes[0]), t.joints[0].shapes.push_back(i);
            t.materials.push_back(t.materials[0]), t.materials.back().name = "body" + std::to_string(i);
        }
        return t;
    };
    kinds.push_back({"sky", still(4, 24, 12, 500), 1, false});
    kinds.push_back({"planet", still(12, 32, 16, 100), 3, false});
    kinds.push_back({"thing", still(2, 12, 8, 20), 40, false});
    kinds.push_back({"coin", still(1, 12, 6, 10), 60, false});
    kinds.push_back({"enemy", alive(12, 2), 12, true});
    kinds.push_back({"player", alive(40, 6), 1, true});
    int actors = 0, joints = 0, triangles = 0;
    for (Kind& k : kinds) {
        const Written w = models::write(k.model);
        const size_t before = taken;
        k.data = b_load(m.load(w));
        const size_t shared = taken - before;
        for (int i = 0; i < k.count; i++) {
            k.made.push_back(b_model(k.data, 0));
            if (!i) k.buffer = b_buffer(k.made[0], k.count);
            b_add(k.buffer, k.made.back());
            float place[3][4];
            const float scale[3] = {1, 1, 1};
            matrix(Pose{{{1, 1, 1}}, {{0, i * 992, 0}}, {{(float)(i % 10) * 30 - 150, (float)(i / 10) * 30 - 100, -200}}}).floats(place), b_place(k.made.back(), place, scale);
        }
        size_t indices = 0;
        for (const Shape& s : k.model.shapes) for (const Batch& b : s.batches) indices += b.index.size();
        std::vector<JointTracks> tracks;
        for (size_t i = 0; k.moving && i < k.model.joints.size(); i++) {
            JointTracks j;
            for (size_t n = 0; n < 9; n++) j[n] = {{0, n < 3 ? 1.0f : 0.0f, 0}};
            for (size_t n = 0; n < 3; n++) j[3 + n] = {{0, 0, 0}, {10, 1000, 0}, {20, 0, 0}}, j[6 + n] = {{0, k.model.joints[i].pose.place[n], 0}};
            tracks.push_back(j);
        }
        if (k.moving) k.move = b_animation(m.load(joints_keyed(20, tracks)));
        actors += k.count, joints += k.count * (int)k.model.joints.size(), triangles += k.count * (int)indices / 3;
        printf("  %-7s x %2d: %zu shapes, %zu joints, %zu triangles; file %zu, vertices %zu, commands %zu bytes; material lists %u; J3D's objects %zu, each one more %zu (8-byte pointers)\n",
               k.name, k.count, k.model.shapes.size(), k.model.joints.size(), indices / 3, w.file.size(), w.vertices.size(), w.commands.size(), b_list_bytes(k.data), shared - w.file.size(),
               (taken - before - shared) / (size_t)k.count);
    }
    const auto step = [&] {
        for (Kind& k : kinds)
            for (void* x : k.made) {
                if (k.move) b_frame(k.move, 5), b_move(k.data, k.move);
                b_joints(x);
            }
    };
    const auto look = [&] { for (Kind& k : kinds) for (void* x : k.made) b_look(x); };
    const auto draw = [&] { for (int pass = 0; pass < 2; pass++) for (Kind& k : kinds) b_draw(k.buffer, pass); };
    step(), look(), draw(), m.done();
    gx::gx_stats = gx::Stats{};
    const uint64_t words = m.c.words_run;
    draw(), m.done();
    const gx::Stats s = gx::gx_stats;
    printf("  the scene: %d models, %d joints, %d triangles\n", actors, joints, triangles);
    printf("  one picture: %u draws, %u bytes of push buffer (%.0f a draw), %u of ring; %u TEV and %u vertex programs looked up, %u made, %u uploads\n", (unsigned)s.draws,
           (unsigned)(m.c.words_run - words) * 4, (double)(m.c.words_run - words) * 4 / s.draws, (unsigned)s.ring_bytes, (unsigned)(s.tev_hits + s.tev_misses),
           (unsigned)(s.vp_hits + s.vp_misses), (unsigned)(s.tev_misses + s.vp_misses), (unsigned)s.vp_uploads);
    CHECK(!s.dropped);

    /* Time on this computer: only to compare with each other. The driver without the model behind it */
    gx::gx_set_driver(no_gpu());
    const auto best = [](const std::function<void()>& f) {
        double t = 1e9;
        for (int i = 0; i < 300; i++) { const double a = now_us(); f(), GXFlush(); t = std::min(t, now_us() - a); }
        return t;
    };
    const double a = best(step), b = best(look), c = best(draw);
    printf("  on this computer, best of 300: joints %.0f us, matrices for the camera %.0f us, drawing %.0f us (%.2f us a draw)\n", a, b, c, c / s.draws);
}

/* ---- models from the made-up packs, through the PC tool ---- */
struct Converted { std::string name; std::vector<uint8_t> part[4]; };          /* the file, pixels, vertices, commands */
std::vector<Converted> converted_files() {
    std::vector<Converted> all;
    DIR* const d = opendir(converted.c_str());
    if (!d) rec::fail("run.py makes the converted files: --converted");
    while (const dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        FILE* const f = fopen((converted + "/" + e->d_name).c_str(), "rb");
        uint32_t head[5] = {};
        CHECK(f && fread(head, 4, 5, f) == 5 && head[0] == 4);
        Converted c;
        c.name = e->d_name;
        for (size_t i = 0; i < 4; i++) c.part[i].resize(head[1 + i]), CHECK(fread(c.part[i].data(), 1, head[1 + i], f) == head[1 + i]);
        fclose(f);
        /* by its first bytes, as the converter does: the sound data has .bmt files of its own */
        uint32_t kind = 0;
        if (c.part[0].size() >= 4) memcpy(&kind, c.part[0].data(), 4);
        if (kind >> 8 == ('J' << 16 | '3' << 8 | 'D')) all.push_back(c);
    }
    closedir(d);
    std::sort(all.begin(), all.end(), [](const Converted& a, const Converted& b) { return a.name < b.name; });
    return all;
}
bool ends(const std::string& s, const char* with) { return s.size() > strlen(with) && s.compare(s.size() - strlen(with), std::string::npos, with) == 0; }
bool is_model(const std::string& n) { return ends(n, ".bdl") || ends(n, ".bmd"); }
/* Memory for the GPU's parts and the addresses in the file. NULL, with a reason in `stopped`: the file loader refuses it */
uint8_t* open_file(const Converted& c, uint32_t& used) {
    arc::GpuParts gpu = {};
    const size_t from[3] = {1, 2, 3};
    for (size_t i = 0; i < 3; i++) {
        const auto& p = c.part[from[i]];
        used = (used + 127) & ~127u;
        CHECK(used + p.size() <= kShapeBytes);
        if (!p.empty()) memcpy((uint8_t*)gxb_test_memory + kShapes + used, p.data(), p.size());
        gpu.at[i] = kShapes + used, gpu.size[i] = (uint32_t)p.size(), used += (uint32_t)p.size();
    }
    uint8_t* const file = (uint8_t*)take(c.part[0].size(), 32);
    memcpy(file, c.part[0].data(), c.part[0].size());
    if (const char* wrong = arc::fill_file(file, (uint32_t)c.part[0].size(), gpu)) return stopped = wrong, nullptr;
    return file;
}
void packs() {
    Machine m(false);                               /* chip.h checks what is drawn; picture.h doesn't know all their textures */
    int models = 0, moves = 0, tables = 0;
    for (const Converted& c : converted_files()) {
        uint8_t* const file = open_file(c, m.shapes_used);
        if (!file) printf("%s: %s\n", c.name.c_str(), stopped.c_str()), rec::fail("the file loader refuses a converted file");
        if (ends(c.name, ".bmt")) { CHECK(b_materials(file)), tables++; continue; }
        if (!is_model(c.name)) { CHECK(b_animation(file)), moves++; continue; }
        void* const data = b_load(file);
        CHECK(data && b_shape_count(data) > 0);
        void* const made = b_model(data, 0);
        void* const buffer = b_buffer(made, 1);
        b_add(buffer, made);
        float place[3][4];
        const float scale[3] = {1, 1, 1};
        m.camera({{{1, 1, 1}}, {{1500, -3000, 0}}, {{0, 0, -5000}}});
        matrix(Pose{}).floats(place), b_place(made, place, scale);
        b_joints(made), b_look(made);
        const unsigned before = gx::gx_stats.draws;
        b_draw(buffer, 0), b_draw(buffer, 1), m.done();
        CHECK(gx::gx_stats.draws > before && !gx::gx_stats.dropped);
        models++;
    }
    printf("  %d models, %d tables of materials, %d animations, %u draws\n", models, tables, moves, Machine::draws());
    CHECK(models > 5 && moves > 5);
}

/* ---- broken files: an error or a picture, never a read outside ---- */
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
    return &none;
}
char doing[256];
void last_words() { (void)!write(2, doing, strlen(doing)); }
void broken() {
    Machine m(false);
    gx::gx_set_driver(no_gpu());
    AT_DEATH(last_words);
    signal(SIGALRM, [](int) { last_words(), _exit(3); });
    std::vector<Converted> all = converted_files();
    const auto own = [&](const std::string& name, const Written& w) { all.push_back({name, {w.file, {}, w.vertices, w.commands}}); };
    own("toys.bdl", write(toys(m))), own("snake.bdl", write(snake(m, 10, false)));
    Model old = toys(m);
    old.kind = "bmd3", own("toys.bmd", write(old));
    std::mt19937 random(seed);
    may_stop = true;
    struct Count { unsigned opened = 0, refused = 0; } counts[2];
    std::map<std::string, int> reasons;
    const uint32_t heap = heap_used;
    /* True: opened, moved and drawn */
    const auto run = [&](const Converted& c) {
        for (auto it = pieces.lower_bound(gxb_test_memory + heap); it != pieces.end(); it = pieces.erase(it)) FORBID((void*)it->first, it->second);
        heap_used = heap;
        uint32_t used = 0;
        uint8_t* const file = open_file(c, used);
        if (!file) return false;
        if (setjmp(back_to)) return false;
        if (ends(c.name, ".bmt")) return b_materials(file) != nullptr;
        if (!is_model(c.name)) {
            void* const move = b_animation(file);
            if (!move) return stopped = "not taken for an animation", false;
            for (const float f : kFrames) b_frame(move, f), b_read(move);
            return true;
        }
        void* const data = b_load(file);
        if (!data) return stopped = "not taken for a model", false;
        void* const made = b_model(data, 0);
        void* const buffer = b_buffer(made, 1);
        b_add(buffer, made), b_joints(made), b_look(made), b_draw(buffer, 0), b_draw(buffer, 1), GXFlush();
        return true;
    };
    for (const Converted& c : all) if (!run(c)) printf("%s: %s\n", c.name.c_str(), stopped.c_str()), rec::fail("a good file is refused");
    int rounds = 0;
    for (int i = 0; i < 12000; i++, rounds++) {
        Converted c = all[random() % all.size()];
        std::vector<uint8_t>& b = c.part[0];
        snprintf(doing, sizeof doing, "\nround %d with %s, seed %u\n", i, c.name.c_str(), seed);
        alarm(20);
        const int changes = 1 + (int)(random() % 3);
        for (int k = 0; k < changes; k++) {
            /* The size in the header is what the reader goes by, and the file loader knows the true one */
            size_t at = random() % b.size();
            if (random() % 2) at = random() % std::min<size_t>(b.size(), 512);
            if (at >= 8 && at < 12) continue;
            static const uint8_t kValues[] = {0, 1, 2, 0x10, 0x7F, 0x80, 0xFF};
            b[at] = random() % 2 ? kValues[random() % 7] : (uint8_t)random();
        }
        Count& n = counts[is_model(c.name)];
        if (run(c)) n.opened++;
        else n.refused++, reasons[stopped]++;
    }
    alarm(0), may_stop = false, doing[0] = 0;
    printf("  %d damaged files: of the models %u drew and %u were refused, of the rest %u and %u, for %zu reasons\n", rounds, counts[1].opened, counts[1].refused,
           counts[0].opened, counts[0].refused, reasons.size());
    CHECK(counts[1].refused > 100 && counts[0].refused > 100 && counts[1].opened > 100);
}

const struct { const char* name; void (*f)(); } kTests[] = {{"rigid", rigid}, {"skinned", skinned}, {"strips", strips}, {"billboards", billboards},
    {"materials", materials}, {"surroundings", surroundings}, {"joints", joints}, {"colors", colors},
    {"moving_textures", moving_textures}, {"tev_registers", tev_registers}, {"patterns", patterns}, {"hidden", hidden}, {"crowd", crowd}, {"packs", packs}, {"broken", broken}, {"cost", cost}};

} /* namespace */

int main(int argc, char** argv) {
    std::vector<std::string> only;
    setvbuf(stdout, nullptr, _IOLBF, 0);
    b_stop = stop;
    start_memory();
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--seed" && i + 1 < argc) seed = (uint32_t)atoi(argv[++i]);
        else if (a == "--pictures" && i + 1 < argc) pictures = argv[++i];
        else if (a == "--converted" && i + 1 < argc) converted = argv[++i];
        else only.push_back(a);
    }
    for (const auto& t : kTests) {
        bool run = only.empty() && strcmp(t.name, "cost");      /* run.py runs that one in a program without sanitizers */
        for (const auto& o : only) run |= o == t.name;
        if (!run) continue;
        printf("%s\n", t.name);
        t.f();
    }
    printf("all passed\n");
    return 0;
}

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What is drawn, for both programs: the original code on wii_gx.cpp and ours on the chip's model. Same files, same numbers of
 * chance, same steps, so the particles are the same too. */
#ifndef GXB_TESTS_PARTICLE_SCENES_H
#define GXB_TESTS_PARTICLE_SCENES_H
#include <math.h>
#include <stdlib.h>

#include <memory>
#include <random>

#include "bridge.h"
#include "effects.h"
#include "sdk/gx/gx_calls.h"

namespace scenes {
using effects::Effect;
const uint32_t kPixels = 0x02A00000;

inline uint32_t argb(int a, int r, int g, int b) { return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b; }
struct Art {
    files::Pixels pixels{kPixels, 1u << 20};
    std::vector<std::unique_ptr<files::Texture>> all;
    std::vector<const files::Texture*> list;
    void texture(const char* name, int w, int h, uint32_t (*color)(double x, double y)) {
        all.push_back(std::make_unique<files::Texture>());
        files::Texture& t = *all.back();
        t.name = name, t.w = w, t.h = h;
        const double around = 6.283185307179586;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) t.argb.push_back(color(x * around / w, y * around / h));
        files::convert(pixels, t, files::A8R8G8B8, 6);
        list.push_back(&t);
    }
    /* soft and without a seam, so that a hundredth of a texel doesn't matter; none looks the same turned or mirrored */
    Art() {
        texture("spot", 64, 64, [](double x, double y) { const int i = (int)(63.75 * (1 - cos(x)) * (1 - cos(y))); return argb(i, 255, 255 - i / 4, 200); });
        texture("waves", 64, 32, [](double x, double y) { return argb(255, 128 + (int)(100 * sin(x)), 128 + (int)(100 * sin(y)), 128 + (int)(60 * cos(x + y))); });
        texture("glass", 32, 32, [](double x, double y) { return argb(140 + (int)(80 * sin(x + 1)), 200 + (int)(50 * sin(y)), 120, 160 + (int)(80 * cos(x))); });
        texture("white", 8, 8, [](double, double) { return argb(255, 255, 255, 255); });
        texture("rust", 32, 64, [](double x, double y) { return argb(200 + (int)(50 * cos(y)), 220, 110 + (int)(60 * sin(x)), 40 + (int)(30 * sin(y))); });
        /* of one kind, as the pictures of a flipbook are */
        texture("puff0", 32, 32, [](double x, double y) { return argb(130 + (int)(90 * cos(y)), 230, 120 + (int)(60 * sin(x)), 60); });
        texture("puff1", 32, 32, [](double x, double y) { return argb(130 + (int)(90 * cos(x)), 60, 230, 120 + (int)(60 * sin(y))); });
        texture("puff2", 32, 32, [](double x, double y) { return argb(130 + (int)(90 * sin(y)), 120 + (int)(60 * cos(x)), 60, 230); });
        /* read as offsets, by bent effects only: the renderer rewrites it */
        texture("offsets", 32, 32, [](double x, double y) { return argb(128 + (int)(110 * sin(x)), 128, 128, 128 + (int)(110 * cos(y))); });
    }
};
enum Picture { SPOT, WAVES, GLASS, WHITE, RUST, PUFF, OFFSETS = PUFF + 3 };

struct Emit {
    int effect;
    std::array<float, 3> at;
    std::vector<BridgeEmitter> change;              /* none or one */
};
struct Scene {
    std::string name;
    std::vector<Effect> effects;
    std::vector<Emit> emits;
    std::vector<uint8_t> file;
    int steps = 25, wrap = 1, hide = 0, allowed = 4, least = 2000;
    bool flat = false, stops = false;               /* flat: without perspective, as the game's 2D effects */
    float turn = 0.4f, tilt = 0.3f, away = 400;
};

inline BridgeEmitter plain() { return {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}, {1, 1, 1}, {1, 1}, {255, 255, 255, 255}, {255, 255, 255, 255}, 1}; }

inline void camera(const Scene& s, float eye[3][4]) {
    const float a = cosf(s.turn), b = sinf(s.turn), c = cosf(s.tilt), d = sinf(s.tilt);
    const float m[3][4] = {{a, 0, -b, 10}, {-d * b, c, -d * a, -5}, {c * b, d, c * a, -s.away}};
    memcpy(eye, m, sizeof m);
    const float n = 10, f = 10000;
    if (s.flat) {
        const float p[4][4] = {{1 / 304.0f, 0, 0, 0.02f}, {0, 1 / 228.0f, 0, -0.01f}, {0, 0, -1 / (f - n), -f / (f - n)}, {0, 0, 0, 1}};
        GXSetProjection(p, 1);
    } else {
        const float p[4][4] = {{1 / 1.4f, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -n / (f - n), -f * n / (f - n)}, {0, 0, -1, 0}};
        GXSetProjection(p, 0);
    }
}
/* Opens, moves and draws. How many particles there are */
inline void* open(const Scene& s, std::vector<void*>* emitters = nullptr, int particles = 1200) {
    b_archive(s.file.data(), (unsigned)s.file.size());
    void* const manager = b_open(s.file.data(), particles, 64);
    const char* const one = getenv("EMIT");         /* only this one, to find out which is wrong */
    for (const Emit& e : s.emits) {
        if (one && !strchr(one, (int)('0' + (&e - &s.emits[0])))) continue;
        void* const emitter = b_emit(manager, e.effect, e.at.data(), 0);
        if (!emitter) printf("no emitter for effect %d\n", e.effect), exit(1);
        for (const BridgeEmitter& c : e.change) b_change(emitter, &c);
        if (emitters) emitters->push_back(emitter);
    }
    return manager;
}
inline void draw(const Scene& s, void* manager) {
    /* a lamp that throws the picture, as MR::isExistEffectTexture...'s light would */
    float eye[3][4];
    camera(s, eye);
    static const float light[3][4] = {{0.8f, 0, -0.5f, 0}, {0, -0.9f, -0.5f, 0}, {0, 0, -1, 0}};
    b_draw(manager, eye, light, 0);
}
inline int play(const Scene& s) {
    std::vector<void*> emitters;
    void* const manager = open(s, &emitters);
    for (int i = 0; i < s.steps; i++) {
        b_step(manager, 0);
        if (s.stops && i == s.steps / 2) for (void* e : emitters) b_stop_emitting(e);
    }
    if (s.hide) for (void* e : emitters) b_hide(e, s.hide);
    draw(s, manager);
    return b_particles(manager);
}

/* ---- effects ---- */
/* some particles in a box, flying apart */
inline Effect cloud(int type, float room = 150) {
    Effect e;
    e.shape.type = type;
    e.volume = (int)room, e.rate = 1, e.life = 40, e.from_middle = 1.2f, e.from_axis = 0.8f, e.speed_chance = 0.5f;
    e.texture = 0, e.textures = {WAVES};
    e.mode = 0;
    return e;
}
/* one after the other along a way that bends: what a rope is made for */
inline Effect trail(int type) {
    Effect e = cloud(type);
    e.source = effects::DOT, e.along = 14, e.from_middle = e.from_axis = 0, e.speed_chance = 0, e.way = {{1, 0.8f, 0.2f}};
    e.forces = {{0, {{0, 0, 0}}, {{0, -1, 0.2f}}, 0.9f, 0, 0}};
    return e;
}
/* 65536 is once around */
inline void turning(Effect& e, float speed = 700) {
    if (e.extra.empty()) e.extra.push_back({});
    Effect::Extra& x = e.extra[0];
    x.turns = true, x.angle = 4000, x.angle_chance = 20000, x.speed = speed, x.speed_chance = 0.3f, x.forward = 0.5f;
}

struct Maker {
    const Art& art;
    std::vector<Scene> list;
    Scene& add(const std::string& name, const std::vector<Effect>& effects) {
        Scene s;
        s.name = name, s.effects = effects;
        const int n = (int)effects.size(), across = n <= 3 ? n : n <= 8 ? (n + 1) / 2 : 4, rows = (n + across - 1) / across;
        for (int i = 0; i < n; i++)
            s.emits.push_back({i, {{((float)(i % across) - (float)(across - 1) / 2) * 800 / (float)across, ((float)(rows - 1) / 2 - (float)(i / across)) * 560 / (float)rows, 0}}, {}});
        list.push_back(s);
        return list.back();
    }
};

inline std::vector<Scene> all(const Art& art, uint32_t seed, int random) {
    using namespace effects;
    Maker m{art, {}};
    static const char* const names[11] = {"point", "line", "billboard", "direction", "cross", "rope", "crossrope", "rotation", "crossrotation", "directed", "upright"};
    /* each kind: every way to point, every axis to turn about, both planes, still and turning */
    for (int type = 0; type < 11; type++) {
        const bool rope = type == ROPE || type == CROSS_ROPE, turns = type == DIRECTION || type == CROSS || type == ROTATION || type == CROSS_ROTATION;
        const bool points_somewhere = turns ? type < ROTATION : rope || type == DIRECTED;
        std::vector<Effect> list;
        for (int i = 0; i < (points_somewhere ? 5 : turns ? 5 : 2); i++) {
            Effect e = rope ? trail(type) : cloud(type);
            e.shape.way = points_somewhere ? i : 0, e.shape.flat = i & 1;
            e.width = 1.2f, e.height = 0.8f;
            if (type == POINT) e.width = i ? 5 : 1.5f;
            if (type == LINE) e.width = 2, e.height = 1.5f;
            if (rope) e.width = 0.7f, e.height = 0.4f;
            if (i == EMITTER && points_somewhere) e.way = {{0.6f, 1, 0.3f}};
            list.push_back(e);
        }
        m.add(names[type], list);
        for (size_t i = 0; i < list.size(); i++) turning(list[i]), list[i].shape.axis = (int)i, list[i].shape.flat = !(i & 1);
        m.add(std::string(names[type]) + "_turning", list);
    }
    {   /* how colors, textures and what is behind are mixed */
        std::vector<Effect> list;
        for (int color = 0; color < 6; color++) {
            Effect e = cloud(BILLBOARD);
            e.color = color, e.alpha = color & 1, e.textures = {GLASS}, e.first = {{220, 120, 60, 200}}, e.second = {{60, 90, 200, 255}}, e.mode = 1;
            list.push_back(e);
        }
        m.add("mixes", list);
        for (Effect& e : list) {
            e.first_keys = {{0, {{255, 40, 40, 255}}}, {10, {{40, 255, 40, 200}}}, {20, {{40, 40, 255, 100}}}};
            e.second_keys = {{0, {{0, 0, 0, 255}}}, {20, {{120, 100, 40, 255}}}};
            e.colors_again = LIFE, e.last_color = 20;
        }
        m.add("colors", list);
        for (size_t i = 0; i < 5; i++) list[i].colors_again = (int)i, list[i].chance = 7, list[i].color_mask = 255, list[i].last_color = 20 + (int)i;
        list[5].colors_together = true, list[5].colors_again = BACK;
        Scene& s = m.add("colors_again", list);
        s.steps = 33;
        for (Emit& e : s.emits) {
            BridgeEmitter c = plain();
            const unsigned char first[4] = {200, 255, 128, 220}, second[4] = {255, 128, 60, 90};
            memcpy(c.first, first, 4), memcpy(c.second, second, 4);
            e.change = {c};
        }
        for (Effect& e : list) {
            Effect::Extra x;
            x.fades = true, x.fade_in = 0.3f, x.fade_out = 0.6f, x.alpha_in = 0.1f, x.alpha = 0.9f, x.alpha_out = 0;
            x.flickers = &e - &list[0] >= 3, x.wave = 0.2f, x.wave_chance = 0.3f, x.wave_height = 0.5f;
            e.extra = {x};
        }
        m.add("fades", list).steps = 30;
        for (Effect& e : list) e.first_keys.clear(), e.second_keys.clear();
        m.add("fades_alone", list).steps = 30;
    }
    {
        std::vector<Effect> list;
        const int modes[12][2] = {{ONE, ONE}, {SRC_ALPHA, ONE}, {SRC_ALPHA, NOT_SRC_ALPHA}, {ZERO, OTHER}, {OTHER, ZERO}, {DST, ONE},
                                  {NOT_DST, ONE}, {ZERO, NOT_OTHER}, {ONE, NOT_SRC_ALPHA}, {NOT_SRC_ALPHA, SRC_ALPHA}, {8, ZERO}, {ONE, 9}};
        for (const auto& mode : modes) {
            Effect e = cloud(BILLBOARD, 100);
            e.mode = 1, e.src = mode[0], e.dst = mode[1], e.textures = {GLASS}, e.first = {{160, 160, 120, 180}}, e.alpha = 1;
            list.push_back(e);
        }
        m.add("blends", list);
        for (int i = 0; i < 12; i++) {               /* one color, or a bit off by one would show */
            const int ops[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 14};
            list[(size_t)i].mode = 2, list[(size_t)i].logic = ops[i], list[(size_t)i].textures = {WHITE}, list[(size_t)i].first = {{0xC3, 0x5A, 0x99, 255}};
        }
        m.add("logic", list);
        /* pairs that come to one test: the chip has one, and what the GX layer makes of the others is tests/gx's */
        const int tests[8][5] = {{6, 128, 0, 7, 0}, {1, 100, 0, 7, 0}, {6, 60, 0, 6, 150}, {1, 60, 1, 1, 180}, {0, 90, 2, 5, 150}, {7, 0, 0, 7, 0}, {5, 100, 3, 7, 0}, {0, 0, 1, 7, 0}};
        list.resize(8);
        for (int i = 0; i < 8; i++) {
            Effect& e = list[(size_t)i];
            e.mode = i & 1, e.src = SRC_ALPHA, e.dst = i & 2 ? ONE : NOT_SRC_ALPHA, e.textures = {i & 4 ? SPOT : GLASS}, e.first = {{250, 200, 120, 255}};
            e.compare0 = tests[i][0], e.ref0 = tests[i][1], e.both = tests[i][2], e.compare1 = tests[i][3], e.ref1 = tests[i][4], e.width = e.height = 1.5f;
        }
        m.add("clear_parts", list);
        for (int i = 0; i < 8; i++) list[(size_t)i] = cloud(i & 1 ? CROSS_ROTATION : BILLBOARD), list[(size_t)i].z = true, list[(size_t)i].z_write = i < 6, list[(size_t)i].z_compare = i < 4 ? 2 : i < 6 ? 1 : 6;
        m.add("depth", list);
    }
    {   /* a texture for each age, or each particle */
        std::vector<Effect> list;
        for (int i = 0; i < 6; i++) {
            Effect e = cloud(i == 3 ? DIRECTION : i == 4 ? CROSS : BILLBOARD);
            e.textures = {WAVES, GLASS, RUST, SPOT}, e.frames = {0, 1, 2, 1, 3}, e.frames_again = i, e.chance = 0, e.frame_mask = 255, e.rate = 1.5f;
            if (i == 5) e.frames_together = true, e.frames_again = REPEAT;
            list.push_back(e);
        }
        m.add("frames", list);
        for (Effect& e : list) e.mode = 1;
        m.add("frames_over", list);
        for (Effect& e : list) e.dst = ONE, e.first = {{100, 120, 90, 160}};
        m.add("frames_added", list);
        for (Effect& e : list) e.textures = {PUFF, PUFF + 1, PUFF + 2, PUFF}, e.chance = 255, e.color = 3, e.second = {{0, 60, 90, 255}};
        m.add("flipbook_added", list);
        for (Effect& e : list) e.dst = NOT_SRC_ALPHA, e.first = {{255, 255, 255, 255}};
        list[1].second_keys = {{0, {{0, 0, 0, 255}}}, {20, {{120, 100, 40, 255}}}}, list[1].last_color = 20;
        list[2].more = {{false, true, 0, 1}};       /* two textures at once */
        m.add("flipbook", list);
    }
    {   /* a texture that moves, tiles, is thrown on, and a second one */
        std::vector<Effect> list;
        for (int i = 0; i < 8; i++) {
            Effect e = i == 6 ? trail(ROPE) : cloud(i == 5 ? ROTATION : BILLBOARD);
            e.width = e.height = 1.5f;
            if (i != 7) e.move = {0.1f, 0.2f, 1, 1, 0, 0.01f, -0.02f, 0.01f, 0, 0};
            if (i == 1 || i == 6) e.move[4] = 5000, e.move[9] = 300;
            e.tile_s = i & 1, e.tile_t = i & 2;
            if (i >= 3) e.more = {{false, true, 0, 1}}, e.textures = {WAVES, GLASS};
            if (i == 4) e.color = 3, e.second = {{100, 30, 0, 255}}, e.second_keys = {{0, {{0, 0, 0, 255}}}, {20, {{120, 100, 40, 255}}}}, e.last_color = 20;
            list.push_back(e);
        }
        m.add("moving", list);
        m.add("mirrored", list).wrap = 2;
        m.add("clamped", list).wrap = 0;
        for (Effect& e : list) e.project = true;
        m.add("thrown", list);
        for (Effect& e : list) if (e.more.empty()) e.more.push_back({});
        for (Effect& e : list) e.more[0].bends = true, e.more[0].bend = (int)e.textures.size(), e.textures.push_back(OFFSETS);
        /* what is behind, thrown on and bent: between the corners of a rope that comes nearer a little off (docs/renderer.md) */
        m.add("haze", list).allowed = 8;
        for (Effect& e : list) e.project = false;
        m.add("bent", list);
    }
    {
        std::vector<Effect> list;
        for (int i = 0; i < 9; i++) {
            Effect e = i % 3 == 2 ? trail(CROSS_ROPE) : cloud(i % 3 ? CROSS_ROTATION : BILLBOARD, 100);
            turning(e);
            Effect::Extra& x = e.extra[0];
            x.sizes = true, x.apart = i & 1, x.middle_x = i % 3, x.middle_y = i / 3, x.size_in = 0.3f, x.size_out = 0.7f, x.in_x = 0.2f, x.out_x = 0.1f, x.in_y = 1.5f, x.out_y = 0.4f;
            x.again_x = i % 3, x.again_y = i / 3, x.cycle_x = 11, x.cycle_y = 7, x.size_chance = 0.5f;
            if (i % 3 == 2) e.width = 0.8f, e.height = 0.5f;
            list.push_back(e);
        }
        m.add("sizes", list);
        list.clear();
        for (int type = 0; type < 11; type++) {
            Effect e = cloud(BILLBOARD, 40);
            e.width = e.height = 0.4f, e.rate = 0.2f, e.life = 60, e.from_middle = 3, e.textures = {WHITE, GLASS}, e.first = {{90, 90, 90, 255}};
            Effect::Child c;
            c.shape = {type, type % 5, type % 5, type & 1};
            c.texture = 1, c.every = type % 3, c.count = 1 + type % 2, c.speed = 1, c.gravity = 0.05f, c.life = 14, c.width = 1.2f, c.height = 0.7f, c.turns = type & 1, c.turn = 1500;
            c.shrinks = type % 3 == 1, c.fades = type % 4 == 1, c.own_alpha = type % 4 != 2, c.own_color = type % 4 != 3, c.own_size = type % 5 != 1, c.alpha = 0.7f, c.color = 0.8f, c.size = 0.9f;
            c.first = {{255, 200, 90, 200}}, c.second = {{30, 60, 90, 255}}, c.forces = type & 2;
            if (type == ROPE || type == CROSS_ROPE) c.count = 1, c.speed = 0.4f;
            e.children_first = type & 1, e.color = type % 3 ? 1 : 3, e.mode = 1;
            e.child = {c};
            if (type == 7) e.children_hidden = true;
            if (type == 8) e.hidden = true;
            list.push_back(e);
        }
        m.add("children", list);
    }
    {   /* ropes: long, short, backwards, with the colors of others */
        std::vector<Effect> list;
        for (int i = 0; i < 6; i++) {
            Effect e = trail(i & 1 ? CROSS_ROPE : ROPE);
            e.oldest_first = i & 2, e.width = 0.6f, e.height = 0.3f, e.clip = i & 1;
            if (i >= 4) e.mode = 1, e.textures = {GLASS}, e.color = 3, e.second = {{0, 80, 120, 255}};
            if (i == 5) e.first_keys = {{0, {{255, 40, 40, 255}}}, {20, {{40, 40, 255, 100}}}}, e.last_color = 20;
            if (i == 3) e.delay = 24;                 /* one particle: no rope */
            list.push_back(e);
        }
        m.add("ropes", list);
        Effect e = trail(ROPE);
        e.rate = 25, e.along = 9, e.width = 0.5f, e.life = 60, e.sweep = 1;
        m.add("long_rope", {e}).steps = 45;
        e.rate = 16;                                /* 512: a piece of the ring and one more */
        m.add("rope_of_512", {e}).steps = 32;
        Scene& s = m.add("oldest_first", {cloud(BILLBOARD, 300), cloud(BILLBOARD, 300)});
        s.effects[1].oldest_first = true;
    }
    {   /* more than one piece of the ring holds */
        Effect e = cloud(BILLBOARD, 300);
        e.rate = 30, e.width = e.height = 0.3f, e.textures = {PUFF, PUFF + 1, PUFF + 2}, e.chance = 255, e.mode = 1, e.dst = ONE, e.first = {{60, 60, 60, 128}}, e.frames = {0, 1, 2}, e.frames_again = CHANCE, e.frame_mask = 255;
        m.add("many", {e});
        Effect f = e;
        f.dst = NOT_SRC_ALPHA, f.shape.type = CROSS_ROTATION, turning(f);
        m.add("many_over", {f});
    }
    for (int i = 0; i < 2; i++) {                    /* the emitter's own: size, turn, colors, drawn twice, some hidden */
        std::vector<Effect> list = {cloud(BILLBOARD), cloud(CROSS), cloud(POINT), cloud(LINE), trail(CROSS_ROPE), cloud(UPRIGHT)};
        for (Effect& e : list) e.mode = 1, e.dst = ONE, e.first = {{80, 90, 100, 200}}, e.first_keys = i ? std::vector<Key>{{0, {{100, 90, 80, 255}}}} : e.first_keys, e.width = e.height = 0.8f;
        Scene& s = m.add(i ? "emitters_flat" : "emitters", list);
        for (size_t k = 0; k < s.emits.size(); k++) {
            BridgeEmitter c = plain();
            c.turn[0][0] = 0.6f, c.turn[0][1] = -0.8f, c.turn[1][0] = 0.8f, c.turn[1][1] = 0.6f;
            c.size[0] = 1.2f, c.size[1] = 0.7f, c.particle[0] = 1.3f, c.particle[1] = 0.6f + (float)k * 0.2f, c.times = 1 + (int)k % 2;
            const unsigned char first[4] = {200, 255, 128, 220};
            memcpy(c.first, first, 4);
            s.emits[k].change = {c};
        }
        s.hide = 3, s.stops = i, s.flat = i;
        if (i) for (Emit& e : s.emits) for (float& x : e.at) x *= 0.6f;
    }

    /* ---- by chance ---- */
    std::mt19937 dice(seed * 7919);
    const auto roll = [&](int n) { return (int)(dice() % (uint32_t)n); };
    const auto between = [&](float a, float b) { return a + (b - a) * (float)(dice() % 10001) / 10000; };
    const auto color = [&] { return Rgba{{(uint8_t)roll(256), (uint8_t)roll(256), (uint8_t)roll(256), (uint8_t)(100 + roll(156))}}; };
    for (int n = 0; n < random; n++) {
        std::vector<Effect> list;
        for (int k = 0; k < 6; k++) {
            const int type = roll(11);
            Effect e = type == ROPE || type == CROSS_ROPE ? trail(type) : cloud(type, between(20, 200));
            e.shape = {type, roll(5), roll(5), roll(2)};
            if (type == POINT || type == LINE) e.width = between(1, 6), e.height = between(0.5f, 2);
            else e.width = between(0.3f, 1.6f), e.height = between(0.3f, 1.6f);
            e.color = roll(6), e.alpha = roll(2), e.first = color(), e.second = color();
            for (int i = 0; i < 4; i++) e.textures.push_back(roll(2) ? roll(5) : PUFF + roll(3));
            e.texture = roll(5);
            e.mode = roll(4) ? 1 : 0;
            const int modes[6][2] = {{SRC_ALPHA, NOT_SRC_ALPHA}, {SRC_ALPHA, ONE}, {ONE, ONE}, {ZERO, OTHER}, {ONE, NOT_SRC_ALPHA}, {NOT_DST, ONE}};
            const int mode = roll(6);
            e.src = modes[mode][0], e.dst = modes[mode][1];
            if (!roll(4)) e.compare0 = roll(2) ? 1 + roll(2) : 5 + roll(2), e.ref0 = roll(256), e.both = 3 * roll(2), e.compare1 = 7;
            if (!roll(3)) e.z = true, e.z_write = roll(2), e.z_compare = 1 + roll(2);
            e.oldest_first = roll(2), e.children_first = roll(2), e.clip = roll(2), e.tile_s = roll(2), e.tile_t = roll(2);
            if (!roll(8)) e.hidden = true;
            if (!roll(8)) e.children_hidden = true;
            if (!roll(4)) e.project = type != POINT && type != LINE;
            if (!roll(3)) e.move = {between(-1, 1), between(-1, 1), between(0.5f, 1.5f), between(0.5f, 1.5f), between(-30000, 30000), between(-0.05f, 0.05f), between(-0.05f, 0.05f), between(0, 0.02f), between(0, 0.02f), between(-1000, 1000)};
            if (type != ROPE && type != CROSS_ROPE && !roll(3)) {
                /* two at least: with one, the original divides by 0 on its way back and takes a byte from behind the list */
                for (int i = 0, many = 2 + roll(8); i < many; i++) e.frames.push_back((uint8_t)roll(5));
                e.frames_again = roll(5), e.frames_together = !roll(4), e.frame_mask = roll(256);
            }
            for (auto* keys : {&e.first_keys, &e.second_keys}) {
                if (roll(2)) continue;
                for (int i = 0, at = 0, many = 1 + roll(5); i < many; i++, at += 1 + roll(12)) keys->push_back({at, color()}), e.last_color = std::max(e.last_color, at);
            }
            e.last_color += 1 + roll(4), e.colors_again = roll(5), e.colors_together = !roll(4), e.chance = roll(256), e.color_mask = roll(256);
            if (roll(3)) {
                Effect::Extra x;
                x.sizes = roll(2), x.apart = roll(2), x.again_x = roll(3), x.again_y = roll(3), x.middle_x = roll(3), x.middle_y = roll(3);
                x.size_in = between(0, 0.5f), x.size_out = between(0.5f, 1), x.in_x = between(0, 2), x.out_x = between(0, 2), x.in_y = between(0, 2), x.out_y = between(0, 2);
                x.size_chance = between(0, 0.5f), x.cycle_x = 1 + roll(20), x.cycle_y = 1 + roll(20);
                x.fades = roll(2), x.flickers = roll(2), x.fade_in = between(0, 0.5f), x.fade_out = between(0.5f, 1), x.alpha_in = between(0, 1), x.alpha = between(0.5f, 1), x.alpha_out = between(0, 1);
                x.wave = between(0, 0.5f), x.wave_chance = between(0, 1), x.wave_height = between(0, 1);
                x.turns = roll(2), x.angle = between(-32768, 32767), x.angle_chance = between(0, 32767), x.speed = between(-2000, 2000), x.speed_chance = between(0, 1), x.forward = between(0, 1);
                e.extra = {x};
            }
            if (!roll(3)) {
                Effect::Child c;
                const int kind = roll(11);
                c.shape = {kind, roll(5), roll(5), roll(2)};
                c.own_size = roll(2), c.own_alpha = roll(2), c.own_color = roll(2), c.clip = roll(2), c.forces = roll(2), c.shrinks = roll(2), c.fades = roll(2), c.turns = roll(2);
                c.spread = between(0, 5), c.speed = between(0, 2), c.speed_chance = between(0, 1), c.inherits = between(0, 1), c.gravity = between(0, 0.2f);
                c.width = between(0.2f, 1), c.height = between(0.2f, 1), c.size = between(0.3f, 1), c.alpha = between(0.3f, 1), c.color = between(0.3f, 1);
                c.first = color(), c.second = color(), c.start = between(0, 0.8f), c.life = 1 + roll(20), c.count = roll(3), c.every = roll(6), c.texture = roll(5), c.turn = roll(2000);
                if (kind == POINT || kind == LINE) c.width = between(1, 6);
                e.child = {c};
            }
            if (!roll(4)) {                       /* offsets are their own texture, which nothing shows */
                while (e.textures.size() < 5) e.textures.push_back(SPOT);
                e.more = {{roll(2) != 0, roll(2) != 0, (int)e.textures.size(), roll(5)}}, e.textures.push_back(OFFSETS);
            }
            e.source = type == ROPE || type == CROSS_ROPE ? (int)DOT : roll(7), e.even = roll(2), e.dense = !roll(4), e.follow = roll(2), e.child_follow = roll(2);
            e.sweep = between(0.1f, 1), e.hollow = between(0, 0.9f), e.divide = roll(6), e.any_way = between(0, 1.5f), e.spread = between(0, 1), e.rate = between(0.3f, 1.5f), e.rate_chance = between(0, 1);
            if (e.dense && e.source != DOT) e.rate = 0.02f;
            e.life = 5 + roll(40), e.life_chance = between(0, 1), e.pause = roll(3), e.drag = between(0.9f, 1);
            for (int i = roll(4); i > 0; i--) {
                Effect::Force x = {roll(9), {{between(-50, 50), between(-50, 50), between(-50, 50)}}, {{between(-1, 1), between(-1, 1), between(0.1f, 1)}}, between(-0.15f, 0.15f), between(0, 0.1f), between(0, 100)};
                e.forces.push_back(x);
            }
            if (!roll(3)) e.curves.push_back({roll(11), roll(2) != 0, {0, between(0, 2), 0, 0, 20, between(0, 2), 0, 0}});
            if (k == 0) {                            /* ropes take the colors that the one before left, so the first leaves known ones */
                e.first_keys.clear(), e.second_keys.clear(), e.child.clear();
                for (Effect::Extra& x : e.extra) x.fades = x.flickers = false;
            }
            list.push_back(e);
        }
        Scene& s = m.add("random" + std::to_string(n), list);
        s.steps = 10 + roll(40), s.wrap = roll(3), s.hide = roll(3) ? 0 : 2 + roll(5), s.stops = !roll(4);
        s.turn = between(-3, 3), s.tilt = between(-1.2f, 1.2f), s.away = 800, s.least = 0, s.flat = !roll(5);
        for (Emit& e : s.emits) {
            if (roll(2)) continue;
            BridgeEmitter c = plain();
            const float a = between(-3, 3);
            c.turn[1][1] = c.turn[2][2] = cosf(a), c.turn[2][1] = sinf(a), c.turn[1][2] = -sinf(a);
            for (float& x : c.size) x = between(0.5f, 1.5f);
            for (float& x : c.particle) x = between(0.5f, 1.5f);
            for (unsigned char* p : {c.first, c.second}) for (int i = 0; i < 4; i++) p[i] = (unsigned char)(100 + roll(156));
            c.times = 1 + roll(2);
            e.change = {c};
        }
    }
    for (Scene& s : m.list) s.file = effects::write(s.effects, art.list, s.wrap);
    return m.list;
}
}  // namespace scenes
#endif

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Made-up particle effects, written as the PC tool leaves a .jpc (docs/prep-tool.md): little-endian, texture records behind the last
 * block. The offsets are Petari's (JPA*Data); src/port/layout_asserts.cpp proves those in the Xbox build. */
#ifndef GXB_TESTS_PARTICLE_EFFECTS_H
#define GXB_TESTS_PARTICLE_EFFECTS_H
#include <algorithm>

#include "../layout2d/files.h"

namespace effects {
using files::Bytes;
using files::kind;
using Rgba = std::array<uint8_t, 4>;

enum Type { POINT, LINE, BILLBOARD, DIRECTION, CROSS, ROPE, CROSS_ROPE, ROTATION, CROSS_ROTATION, DIRECTED, UPRIGHT };
enum Way { VELOCITY, PLACE, PLACE_BACK, EMITTER, PREVIOUS };
enum Blend { ZERO, ONE, OTHER, NOT_OTHER, DST, NOT_DST, SRC_ALPHA, NOT_SRC_ALPHA };
enum Source { CUBE, SPHERE, CYLINDER, TORUS, DOT, CIRCLE, ROW };
/* how an animation goes on: once, again, there and back, by the particle's life, by chance */
enum Again { ONCE, REPEAT, BACK, LIFE, CHANCE };

struct Shape { int type = BILLBOARD, way = VELOCITY, axis = 0, flat = 0; };
struct Key { int frame; Rgba color; };

struct Effect {
    /* BSP1 */
    Shape shape;
    float width = 1, height = 1;
    int color = 1, alpha = 0;                       /* JPABaseShape::st_ca, st_aa */
    int mode = 1, src = SRC_ALPHA, dst = NOT_SRC_ALPHA, logic = 3;
    int compare0 = 7, ref0 = 0, both = 0, compare1 = 7, ref1 = 0;       /* 7: always */
    bool z = false, z_write = false;
    int z_compare = 2;                              /* less or equal */
    bool project = false, oldest_first = false, children_first = false, clip = false, tile_s = false, tile_t = false, hidden = false, children_hidden = false;
    std::vector<uint8_t> frames;
    int texture = 0, frames_again = REPEAT;
    bool frames_together = false;                   /* by the emitter's age, not the particle's */
    Rgba first = {255, 255, 255, 255}, second = {0, 0, 0, 255};
    std::vector<Key> first_keys, second_keys;
    int colors_again = ONCE, last_color = 0;
    bool colors_together = false;
    int chance = 0, color_mask = 0, frame_mask = 0;
    std::vector<float> move;                        /* place, size, angle, then what each adds in a step */

    /* ESP1 */
    struct Extra {
        bool sizes = false, apart = false, fades = false, flickers = false, turns = false;
        int again_x = 0, again_y = 0, middle_x = 1, middle_y = 1;
        float size_in = 0, size_out = 1, in_x = 1, out_x = 1, in_y = 1, out_y = 1, size_chance = 0;
        int cycle_x = 1, cycle_y = 1;
        float fade_in = 0, fade_out = 1, alpha_in = 1, alpha = 1, alpha_out = 1, wave = 0, wave_chance = 0, wave_height = 0;
        float angle = 0, angle_chance = 0, speed = 0, speed_chance = 0, forward = 1;
    };
    std::vector<Extra> extra;

    /* SSP1 */
    struct Child {
        Shape shape;
        bool own_size = true, own_alpha = true, own_color = true, clip = false, forces = false, shrinks = false, fades = false, turns = false;
        float spread = 0, speed = 0, speed_chance = 0, inherits = 0, gravity = 0, width = 1, height = 1, size = 1, alpha = 1, color = 1;
        Rgba first = {255, 255, 255, 255}, second = {0, 0, 0, 255};
        float start = 0;
        int life = 20, count = 1, every = 3, texture = 0, turn = 0;
    };
    std::vector<Child> child;

    /* ETX1 */
    struct Second { bool bends = false, multiplies = true; int bend = 0, texture = 0; };
    std::vector<Second> more;

    /* BEM1 */
    int source = CUBE;
    bool even = false, dense = false, follow = false, child_follow = false;
    std::array<float, 3> size = {{1, 1, 1}}, at = {{0, 0, 0}}, way = {{0, 1, 0}};
    float from_middle = 0, from_axis = 0, any_way = 0, along = 1, spread = 0, speed_chance = 0, rate = 1, rate_chance = 0, life_chance = 0, sweep = 1, hollow = 0, drag = 1;
    int frames_long = 0, delay = 0, life = 30, volume = 100, divide = 3, pause = 0;

    /* FLD1: the kind, then its numbers. KFA1: what it changes, then keys of 4 */
    struct Force { int kind; std::array<float, 3> at, way; float strength, chance, value; };
    std::vector<Force> forces;
    struct Curve { int id; bool loops; std::vector<float> keys; };
    std::vector<Curve> curves;
    std::vector<int> textures = {0};
};

inline uint32_t shape_flags(const Shape& s) { return (uint32_t)(s.type | s.way << 4 | s.axis << 7 | s.flat << 10); }
inline void put(Bytes& f, const Rgba& c) { f.raw(c.data(), 4); }
inline void put(Bytes& f, const std::array<float, 3>& v) { for (float x : v) f.f32(x); }

/* `number`: what the game asks for the effect by */
inline void write_effect(Bytes& f, const Effect& e, int number) {
    f.u16(number);
    const size_t blocks = f.size();
    f.u16(0), f.u8((int)e.forces.size()), f.u8((int)e.curves.size()), f.u8((int)e.textures.size()), f.u8(0);
    int count = 0;
    const auto begin = [&](const char (&name)[5]) { count++; return files::block(f, kind(name)); };

    size_t at = begin("BEM1");
    f.u32((uint32_t)((e.dense ? 1 : 0) | (e.even ? 2 : 0) | (e.follow ? 8 : 0) | (e.child_follow ? 16 : 0) | e.source << 8)), f.u32(0);
    put(f, e.size), put(f, e.at), put(f, e.way);
    for (float x : {e.from_middle, e.from_axis, e.any_way, e.along, e.spread, e.speed_chance, e.rate, e.rate_chance, e.life_chance, e.sweep, e.hollow, e.drag, 0.0f}) f.f32(x);
    for (int x : {0, 0, 0, e.frames_long, e.delay, e.life, e.volume, e.divide}) f.u16(x);
    f.u8(e.pause);
    files::close(f, at);

    at = begin("BSP1");
    f.u32(shape_flags(e.shape) | (e.colors_together ? 1u << 12 : 0) | (e.frames_together ? 1u << 14 : 0) | (uint32_t)e.color << 15 | (uint32_t)e.alpha << 18 |
          (e.project ? 1u << 20 : 0) | (e.oldest_first ? 1u << 21 : 0) | (e.children_first ? 1u << 22 : 0) | (e.clip ? 1u << 23 : 0) | (e.move.empty() ? 0 : 1u << 24) |
          (e.tile_s ? 1u << 25 : 0) | (e.tile_t ? 1u << 26 : 0) | (e.hidden ? 1u << 27 : 0) | (e.children_hidden ? 1u << 28 : 0));
    const size_t keys = f.size();
    f.u16(0), f.u16(0), f.f32(e.width), f.f32(e.height);
    f.u16(e.mode | e.src << 2 | e.dst << 6 | e.logic << 10), f.u8(e.compare0 | e.both << 3 | e.compare1 << 5), f.u8(e.ref0), f.u8(e.ref1);
    f.u8((e.z ? 1 : 0) | e.z_compare << 1 | (e.z_write ? 16 : 0));
    f.u8((e.frames.empty() ? 0 : 1) | e.frames_again << 2), f.u8((int)e.frames.size()), f.u8(e.texture);
    f.u8((e.first_keys.empty() ? 0 : 2) | (e.second_keys.empty() ? 0 : 8) | e.colors_again << 4), f.u8((int)e.first_keys.size()), f.u8((int)e.second_keys.size());
    f.u16(e.last_color), put(f, e.first), put(f, e.second), f.u8(e.chance), f.u8(e.color_mask), f.u8(e.frame_mask), f.align(4);
    for (float x : e.move) f.f32(x);
    for (uint8_t x : e.frames) f.u8(x);
    f.align(4);
    for (const auto* list : {&e.first_keys, &e.second_keys}) {
        if (list->empty()) continue;
        f.set(keys + (list == &e.first_keys ? 0 : 2), (uint16_t)(f.size() - at));
        for (const Key& k : *list) f.u16(k.frame), put(f, k.color);
        f.align(4);
    }
    files::close(f, at);

    for (const Effect::Extra& x : e.extra) {
        at = begin("ESP1");
        f.u32((x.sizes ? 1u : 0) | (x.apart ? 2u : 0) | (uint32_t)x.again_x << 8 | (uint32_t)x.again_y << 10 | (uint32_t)x.middle_x << 12 | (uint32_t)x.middle_y << 14 |
              (x.fades ? 1u << 16 : 0) | (x.flickers ? 1u << 17 : 0) | (x.turns ? 1u << 24 : 0));
        for (float v : {x.size_in, x.size_out, x.in_x, x.out_x, x.in_y, x.out_y, x.size_chance}) f.f32(v);
        f.u16(x.cycle_x), f.u16(x.cycle_y);
        for (float v : {x.fade_in, x.fade_out, x.alpha_in, x.alpha, x.alpha_out, x.wave, x.wave_chance, x.wave_height, x.angle, x.angle_chance, x.speed, x.speed_chance, x.forward}) f.f32(v);
        files::close(f, at);
    }
    for (const Effect::Child& c : e.child) {
        at = begin("SSP1");
        f.u32(shape_flags(c.shape) | (c.own_size ? 0 : 1u << 16) | (c.own_alpha ? 0 : 1u << 17) | (c.own_color ? 0 : 1u << 18) | (c.clip ? 1u << 20 : 0) |
              (c.forces ? 1u << 21 : 0) | (c.shrinks ? 1u << 22 : 0) | (c.fades ? 1u << 23 : 0) | (c.turns ? 1u << 24 : 0));
        for (float v : {c.spread, c.speed, c.speed_chance, c.inherits, c.gravity, c.width, c.height, c.size, c.alpha, c.color}) f.f32(v);
        put(f, c.first), put(f, c.second), f.f32(c.start), f.u16(c.life), f.u16(c.count), f.u8(c.every), f.u8(c.texture), f.u16(c.turn);
        files::close(f, at);
    }
    for (const Effect::Second& s : e.more) {
        at = begin("ETX1");
        f.u32((s.bends ? 1u : 0) | (s.multiplies ? 0x100u : 0));
        for (float v : {0.5f, 0.1f, 0.0f, -0.2f, 0.6f, 0.0f}) f.f32(v);
        f.u8(-2), f.u8(s.bend), f.u8(s.texture), f.align(4);
        files::close(f, at);
    }
    for (const Effect::Force& x : e.forces) {
        at = begin("FLD1");
        f.u32((uint32_t)x.kind), put(f, x.at), put(f, x.way);
        for (float v : {x.strength, x.chance, x.value, 0.0f, 1.0f, 0.0f, 1.0f}) f.f32(v);
        f.u8(1), f.align(4);
        files::close(f, at);
    }
    for (const Effect::Curve& x : e.curves) {
        at = begin("KFA1");
        f.u8(x.id), f.u8((int)x.keys.size() / 4), f.u8(0), f.u8(x.loops);
        for (float v : x.keys) f.f32(v);
        files::close(f, at);
    }
    at = begin("TDB1");
    for (int t : e.textures) f.u16(t);
    files::close(f, at);
    f.set(blocks, (uint16_t)count);
}

/* As prep/core/src/conv/jpc.rs packs the effects, but in small groups, and nothing gets smaller. */
inline std::vector<uint8_t> pack(const std::vector<uint8_t>& plain, size_t most = 1500) {
    const auto word = [&](size_t at) { uint32_t v; memcpy(&v, &plain[at], 4); return v; };
    const auto half = [&](size_t at) { return plain[at] | plain[at + 1] << 8; };
    std::vector<size_t> starts = {16}, groups;
    const int count = half(8);
    for (int i = 0; i < count; i++) {
        if (groups.empty() || i == 0) groups.push_back(0);
        size_t at = starts.back() + 8;
        for (int k = half(starts.back() + 2); k; k--) at += word(at + 4);
        starts.push_back(at);
        if (i && at - starts[groups.back()] > most) groups.push_back((size_t)i);
    }
    Bytes f;
    f.raw("JPAC", 4), f.u32(kind("2-1G")), f.u32(word(8)), f.u32(0), f.u32((uint32_t)groups.size());
    for (int i = 0; i < count; i++) f.u16(half(starts[(size_t)i]));
    f.align(4);
    const size_t table = f.size();
    groups.push_back((size_t)count);
    for (size_t g = 0; g < groups.size(); g++) f.u32(0), f.u32((uint32_t)groups[g]);
    for (size_t g = 0; g < groups.size(); g++) {
        f.set(table + g * 8, (uint32_t)f.size());
        if (g + 1 == groups.size()) break;
        const size_t from = starts[groups[g]], size = starts[groups[g + 1]] - from;
        f.raw("Yaz0", 4), f.u8((int)(size >> 24)), f.u8((int)(size >> 16 & 255)), f.u8((int)(size >> 8 & 255)), f.u8((int)(size & 255)), f.u32(0), f.u32(0);
        for (size_t i = 0; i < size; i++) {
            if (i % 8 == 0) f.u8(0xFF);
            f.u8(plain[from + i]);
        }
        f.align(4);
    }
    f.set(12, (uint32_t)f.size());
    f.raw(&plain[word(12)], plain.size() - word(12));
    return f.b;
}

inline std::vector<uint8_t> write(const std::vector<Effect>& effects, const std::vector<const files::Texture*>& textures, int wrap = 1) {
    Bytes f;
    // As the tool writes it: letters, then the version as a number
    f.raw("JPAC", 4), f.u32(kind("2-10")), f.u16((int)effects.size()), f.u16((int)textures.size()), f.u32(0);
    for (size_t i = 0; i < effects.size(); i++) write_effect(f, effects[i], (int)i);
    f.align(32);
    f.set(12, (uint32_t)f.size());
    std::vector<size_t> places;
    for (const files::Texture* t : textures) {
        const size_t at = files::block(f, kind("TEX1"));
        places.push_back(at);
        f.u32(0), f.name(t->name, 0x14);
        f.u8(6), f.u8(1), f.u16(t->w), f.u16(t->h), f.u8(wrap), f.u8(wrap);
        f.u8(0), f.u8(0), f.u16(0), f.u32(0), f.u8(0), f.u8(0), f.u8(0), f.u8(0);
        f.u8(1), f.u8(1), f.u8(0), f.u8(0), f.u8(1), f.u8(0), f.u16(0), f.u32(0);
        files::close(f, at);
    }
    for (size_t i = 0; i < textures.size(); i++) {
        f.align(4);
        f.set(places[i] + 0x3C, (uint32_t)(f.size() - places[i] - 0x20));
        f.put(textures[i]->record);
    }
#ifndef GXB_EFFECTS_AS_ON_THE_WII
    return pack(f.b);
#else
    return f.b;
#endif
}
}  // namespace effects
#endif

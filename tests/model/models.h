/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Models and animations made here, written as the PC tool converts them (docs/model-format.md, docs/mesh-format.md): J3D blocks in
 * little-endian, one MSH1 block in place of VTX1 and SHP1, no MDL3. */
#ifndef GXB_TESTS_MODEL_MODELS_H
#define GXB_TESTS_MODEL_MODELS_H
#include <math.h>

#include <algorithm>
#include <array>
#include <functional>
#include <utility>

#include "../layout2d/files.h"
#include "gxb/mesh.h"

namespace models {
using files::Bytes;
using Color8 = std::array<uint8_t, 4>;

struct Matrix {                                     /* 3 x 4 */
    double m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    Matrix operator*(const Matrix& o) const {
        Matrix r;
        for (int i = 0; i < 3; i++)
            for (int k = 0; k < 4; k++) {
                r.m[i][k] = k == 3 ? m[i][3] : 0;
                for (int j = 0; j < 3; j++) r.m[i][k] += m[i][j] * o.m[j][k];
            }
        return r;
    }
    std::array<double, 3> at(const std::array<double, 3>& v, double w = 1) const {
        std::array<double, 3> r;
        for (int i = 0; i < 3; i++) r[(size_t)i] = m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2] + m[i][3] * w;
        return r;
    }
    void floats(float out[3][4]) const { for (int i = 0; i < 12; i++) out[i / 4][i % 4] = (float)m[i / 4][i % 4]; }
};
/* Scale, then x, y, z turns in GX's units (65536 for a whole one), then the place: J3D's order */
struct Pose { std::array<float, 3> scale = {{1, 1, 1}}; std::array<int, 3> turn = {{0, 0, 0}}; std::array<float, 3> place = {{0, 0, 0}}; };
inline Matrix matrix(const Pose& p) {
    const auto turn = [](int axis, int t) {
        Matrix r;
        const int a = (axis + 1) % 3, b = (axis + 2) % 3;
        const double angle = t * 3.14159265358979323846 / 32768;
        r.m[a][a] = r.m[b][b] = cos(angle), r.m[a][b] = -sin(angle), r.m[b][a] = sin(angle);
        return r;
    };
    Matrix s, t;
    for (int i = 0; i < 3; i++) s.m[i][i] = p.scale[(size_t)i], t.m[i][3] = p.place[(size_t)i];
    return t * turn(2, p.turn[2]) * turn(1, p.turn[1]) * turn(0, p.turn[0]) * s;
}
/* Of a matrix that turns, moves and scales */
inline Matrix inverse(const Matrix& a) {
    Matrix r;
    const auto& m = a.m;
    const double d = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                     m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 3; k++) {
            const int a1 = (k + 1) % 3, a2 = (k + 2) % 3, b1 = (i + 1) % 3, b2 = (i + 2) % 3;
            r.m[i][k] = (m[a1][b1] * m[a2][b2] - m[a1][b2] * m[a2][b1]) / d;
        }
    for (int i = 0; i < 3; i++) r.m[i][3] = -(r.m[i][0] * m[0][3] + r.m[i][1] * m[1][3] + r.m[i][2] * m[2][3]);
    return r;
}

struct Vertex { std::array<float, 3> p, n; Color8 c; float u, v; int slot; };
struct Batch { std::vector<uint16_t> palette, index; bool strip = false; };
struct Shape {
    std::vector<Vertex> v;
    std::vector<Batch> batches;
    bool skinned = false, floats = false, colors = true, uv = true;
    int type = GXB_MTX_SINGLE, frac = 2, uv_frac = 12;
    std::vector<uint16_t> source;                   /* which position of the source each vertex had, for fur. All shapes or none */
    int attributes() const { return (skinned ? GXB_GX_PNMTXIDX : 0) | GXB_GX_POS | GXB_GX_NRM | (colors ? GXB_GX_CLR(0) : 0) | (uv ? GXB_GX_TEX(0) : 0); }
};
struct Move { float sx = 1, sy = 1, tx = 0, ty = 0; int turn = 0; };       /* of a texture, around its middle */
struct Material {
    std::string name;
    int mode = 1, cull = 2;                         /* 1: solid, 2: holes, 4: see-through */
    Color8 color = {{255, 255, 255, 255}}, ambient = {{50, 50, 50, 255}};
    bool vertex_color = true, light = false;
    int texture = 0, second = -1;                   /* -1: none. The second has a number and nothing else: NormalMapBase draws with it */
    int source = 4, mapping = 0;                    /* GXTexGenSrc: 0 position, 1 normal, 4 the vertex's; J3DTexMtxInfo's kind */
    Move move;
    bool registers = false;                         /* times register 0, times constant 0 */
    std::array<int, 4> c0 = {{255, 255, 255, 255}};
    Color8 k0 = {{255, 255, 255, 255}};
    bool projected = false;                         /* its matrix has three rows, and the texture is found by dividing */
    std::array<float, 6> bend = {};                 /* the texture is moved by the second one, which is where the vertices say; */
    int bend_power = 0;                             /* the matrix times 2 to this. No bend: all 0 */
    bool bends() const { return second >= 0 && std::any_of(bend.begin(), bend.end(), [](float v) { return v != 0; }); }
};
struct Joint { std::string name; int parent; Pose pose; std::vector<int> shapes; };   /* a shape's number is its material's */
struct Envelope { std::vector<std::pair<int, float>> parts; };
struct Model {
    std::string kind = "bdl4";
    std::vector<Joint> joints;
    std::vector<Envelope> envelopes;
    std::vector<Material> materials;
    std::vector<Shape> shapes;
    std::vector<files::Texture*> textures;          /* all repeat */

    /* Joints in the model, from the poses given or the model's own */
    std::vector<Matrix> places(const std::vector<Pose>& poses) const {
        std::vector<Matrix> out;
        for (size_t i = 0; i < joints.size(); i++) {
            const Matrix own = matrix(poses.empty() ? joints[i].pose : poses[i]);
            out.push_back(joints[i].parent < 0 ? own : out[(size_t)joints[i].parent] * own);
        }
        return out;
    }
    std::vector<Matrix> bind() const { return places({}); }
    /* What palettes count: joints, then envelopes */
    std::vector<Matrix> draw_matrices(const std::vector<Pose>& poses = {}) const {
        const std::vector<Matrix> now = places(poses), at_rest = bind();
        std::vector<Matrix> out = now;
        for (const Envelope& e : envelopes) {
            Matrix sum;
            for (auto& row : sum.m) for (double& x : row) x = 0;
            for (const auto& [joint, weight] : e.parts) {
                const Matrix one = now[(size_t)joint] * inverse(at_rest[(size_t)joint]);
                for (int i = 0; i < 12; i++) sum.m[i / 4][i % 4] += one.m[i / 4][i % 4] * weight;
            }
            out.push_back(sum);
        }
        return out;
    }
};
struct Written { std::vector<uint8_t> file, vertices, commands; };

inline size_t start_block(Bytes& f, uint32_t kind, size_t header) {
    const size_t at = files::block(f, kind);
    while (f.size() < at + header) f.u8(0);
    return at;
}
inline void end_block(Bytes& f, size_t at) { f.align(32), f.set(at + 4, (uint32_t)(f.size() - at)); }
template <class F> void table(Bytes& f, size_t block, size_t field, F write) {
    f.align(4);
    f.set(block + field, (uint32_t)(f.size() - block));
    write();
}
inline void names(Bytes& f, const std::vector<std::string>& list) {
    f.u16((int)list.size()), f.u16(0xFFFF);
    size_t at = 4 + list.size() * 4;
    for (const auto& n : list) {
        uint16_t hash = 0;
        for (const char c : n) hash = (uint16_t)(hash * 3 + (uint8_t)c);
        f.u16(hash), f.u16((int)at), at += n.size() + 1;
    }
    for (const auto& n : list) f.raw(n.c_str(), n.size() + 1);
}

inline uint32_t packed(const std::array<float, 3>& n) {
    const double l = sqrt((double)n[0] * n[0] + (double)n[1] * n[1] + (double)n[2] * n[2]);
    const auto put = [&](float v, double most) { return (uint32_t)(int)floor((l > 0 ? v / l : 0) * most + 0.5); };
    return (put(n[0], 1023) & 0x7FF) | (put(n[1], 1023) & 0x7FF) << 11 | (put(n[2], 511) & 0x3FF) << 22;
}

/* The block's data. One layout for each shape, though prep would share them */
inline void write_mesh(const Model& m, Bytes& out, std::vector<uint8_t>& vertices, std::vector<uint8_t>& commands) {
    Bytes gpu, cmd;
    std::vector<GxbMeshLayout> layouts;
    std::vector<GxbMeshShape> shapes;
    std::vector<GxbMeshBatch> batches;
    std::vector<uint16_t> palette;
    GxbMesh head = {};
    for (const Shape& s : m.shapes) {
        GxbMeshLayout l = {};
        memset(l.nv_format, GXB_NV_OFF, sizeof l.nv_format);
        const auto slot = [&](int n, int format, int size) {
            l.attr_count++, l.attr_mask = (uint16_t)(l.attr_mask | 1 << n);
            l.nv_format[n] = (uint8_t)format, l.offset[n] = l.stride, l.stride = (uint8_t)(l.stride + size);
        };
        if (!s.floats) slot(GXB_SLOT_POS, GXB_NV_S16X4, 8);
        else if (s.skinned) slot(GXB_SLOT_POS, GXB_NV_F32X4, 16);
        else slot(GXB_SLOT_POS, GXB_NV_F32X3, 12);
        l.pos_frac = (uint8_t)(s.floats ? 0 : s.frac);
        slot(GXB_SLOT_NRM, GXB_NV_CMP, 4);
        if (s.colors) slot(GXB_SLOT_COL0, GXB_NV_RGBA8, 4);
        if (s.uv) slot(GXB_SLOT_TEX(0), GXB_NV_S16X2, 4), l.tex_frac[0] = (uint8_t)s.uv_frac;
        GxbMeshShape r = {};
        gpu.align(32);
        r.vtx_off = (uint32_t)gpu.size(), r.first_vertex = head.vertex_count, r.vertex_count = (uint16_t)s.v.size();
        r.layout = (uint16_t)layouts.size(), r.first_batch = (uint16_t)batches.size(), r.batch_count = (uint16_t)s.batches.size();
        r.gx_attrs = (uint32_t)s.attributes(), r.mtx_type = (uint8_t)(s.skinned ? GXB_MTX_MULTI : s.type), r.src_group_count = r.batch_count;
        r.cull_radius = -1;
        if (!s.skinned) {                /* as galaxy_prep's cull_sphere */
            double lo[3] = {1e30, 1e30, 1e30}, hi[3] = {-1e30, -1e30, -1e30}, far = 0;
            for (const Vertex& v : s.v)
                for (int i = 0; i < 3; i++) lo[i] = std::min(lo[i], (double)v.p[i]), hi[i] = std::max(hi[i], (double)v.p[i]);
            for (int i = 0; i < 3; i++) r.cull_center[i] = s.type || s.v.empty() ? 0.0f : (float)((lo[i] + hi[i]) / 2);
            for (const Vertex& v : s.v) {
                double d = 0;
                for (int i = 0; i < 3; i++) d += (v.p[i] - (double)r.cull_center[i]) * (v.p[i] - (double)r.cull_center[i]);
                far = std::max(far, d);
            }
            r.cull_radius = (float)(sqrt(far) * 1.00001 + 1.0 / (1 << s.frac));
        }
        for (const Vertex& v : s.v) {
            const int row = s.skinned ? v.slot * 3 : 0;
            if (s.floats) {
                for (float x : v.p) gpu.f32(x);
                if (s.skinned) gpu.f32((float)row);
            } else {
                for (float x : v.p) gpu.u16((int)lround(x * (1 << s.frac)));
                gpu.u16(row);
            }
            gpu.u32(packed(v.n));
            if (s.colors) gpu.raw(v.c.data(), 4);
            if (s.uv) gpu.u16((int)lround(v.u * (1 << s.uv_frac))), gpu.u16((int)lround(v.v * (1 << s.uv_frac)));
        }
        for (const Batch& b : s.batches) {
            GxbMeshBatch w = {};
            w.cmd_off = (uint32_t)cmd.size(), w.index_count = (uint32_t)b.index.size(), w.palette_first = (uint32_t)palette.size();
            w.palette_count = (uint16_t)b.palette.size(), w.prim = b.strip ? GXB_PRIM_TRIANGLE_STRIP : GXB_PRIM_TRIANGLES;
            w.src_group_first = (uint16_t)(batches.size() - r.first_batch), w.src_group_count = 1;
            palette.insert(palette.end(), b.palette.begin(), b.palette.end());
            cmd.u32(GXB_CMD_BEGIN_END), cmd.u32(w.prim);
            const size_t pairs = b.index.size() / 2;
            for (size_t i = 0; i < pairs;) {
                const size_t n = std::min<size_t>(pairs - i, GXB_CMD_MAX_WORDS);
                cmd.u32(GXB_CMD_ELEMENT16 | (uint32_t)n << 18);
                for (size_t k = 0; k < n; k++, i++) cmd.u32((uint32_t)b.index[i * 2] | (uint32_t)b.index[i * 2 + 1] << 16);
            }
            if (b.index.size() & 1) cmd.u32(GXB_CMD_ELEMENT32), cmd.u32(b.index.back());
            cmd.u32(GXB_CMD_BEGIN_END), cmd.u32(0), cmd.u32(GXB_CMD_RETURN);
            batches.push_back(w);
        }
        head.vertex_count += (uint32_t)s.v.size();
        layouts.push_back(l), shapes.push_back(r);
    }
    gpu.align(32), cmd.align(32);
    const size_t start = out.size();
    head.magic = GXB_MESH_MAGIC, head.version = GXB_MESH_VERSION, head.header_size = sizeof head;
    head.gpu_size = (uint32_t)gpu.size(), head.cmd_size = (uint32_t)cmd.size();
    head.shapes_off = sizeof head, head.shape_count = (uint16_t)shapes.size();
    head.layouts_off = head.shapes_off + (uint32_t)(shapes.size() * sizeof shapes[0]), head.layout_count = (uint16_t)layouts.size();
    head.batches_off = head.layouts_off + (uint32_t)(layouts.size() * sizeof layouts[0]), head.batch_count = (uint16_t)batches.size();
    head.palette_off = head.batches_off + (uint32_t)(batches.size() * sizeof batches[0]), head.palette_count = (uint32_t)palette.size();
    head.draw_mtx_count = (uint16_t)(m.joints.size() + m.envelopes.size()), head.src_pos_count = head.vertex_count;
    std::vector<uint16_t> source;
    for (const Shape& s : m.shapes) source.insert(source.end(), s.source.begin(), s.source.end());
    if (!source.empty()) {
        head.flags = GXB_MESH_HAS_SRC_POS, head.src_pos_off = head.palette_off + (uint32_t)palette.size() * 2;
        head.src_pos_count = *std::max_element(source.begin(), source.end()) + 1u;
    }
    memcpy(head.first_pos, m.shapes[0].v[0].p.data(), 12), memcpy(head.first_nrm, m.shapes[0].v[0].n.data(), 12);
    out.put(head);
    out.raw(shapes.data(), shapes.size() * sizeof shapes[0]), out.raw(layouts.data(), layouts.size() * sizeof layouts[0]);
    out.raw(batches.data(), batches.size() * sizeof batches[0]), out.raw(palette.data(), palette.size() * 2);
    out.raw(source.data(), source.size() * 2);
    out.align(32);
    head.cpu_size = (uint32_t)(out.size() - start), out.set(start, head);
    vertices = gpu.b, commands = cmd.b;
}

inline void write_materials(const Model& m, Bytes& f) {
    const size_t b = start_block(f, 'MAT3', 0x84), n = m.materials.size();
    f.set(b + 8, (uint16_t)n);
    const auto each = [&](size_t field, const std::function<void(const Material&)>& put) {
        table(f, b, field, [&] { for (const Material& x : m.materials) put(x); });
    };
    table(f, b, 0x0C, [&] {
        for (size_t i = 0; i < n; i++) {
            const Material& x = m.materials[i];
            const size_t at = f.size();
            for (int k = 0; k < 0x14C; k++) f.u8(0xFF);
            const auto one = [&](size_t offset, size_t value) { f.set(at + offset, (uint16_t)value); };
            const uint8_t first[8] = {(uint8_t)x.mode, (uint8_t)i, 0, (uint8_t)(x.bends() ? 2 : x.texture >= 0), (uint8_t)x.registers, 0, (uint8_t)(x.mode == 4), 0};
            memcpy(&f.b[at], first, 8);
            one(0x08, i), one(0x0C, i * 2), one(0x0E, i * 2 + 1), one(0x14, i);
            if (x.texture >= 0) one(0x28, i), one(0x48, i), one(0x84, i);
            if (x.second >= 0) one(0x86, n + i);
            if (x.bends()) one(0x2A, n);
            one(0xBC, x.texture >= 0 ? 0 : 1), one(0xE4, x.texture >= 0 ? 0 : 1), one(0x104, 0);
            if (x.registers) one(0xBE, 2), one(0xC0, 2), one(0xE6, 2), one(0xE8, 3), one(0x106, 0), one(0x108, 0);
            for (size_t k = 0; k < 4; k++) one(0x94 + k * 2, i), one(0xDC + k * 2, i), one(0x124 + k * 2, 0);
            one(0x144, 0), one(0x146, x.mode == 2), one(0x148, x.mode == 4), one(0x14A, 0);
        }
    });
    table(f, b, 0x10, [&] { for (size_t i = 0; i < n; i++) f.u16((int)i); });
    table(f, b, 0x14, [&] { std::vector<std::string> l; for (const auto& x : m.materials) l.push_back(x.name); names(f, l); });
    if (std::any_of(m.materials.begin(), m.materials.end(), [](const Material& x) { return x.bends(); })) each(0x18, [&](const Material& x) {
        const size_t at = f.size();
        for (int v : {(int)x.bends(), (int)x.bends(), 255, 255, 1, 1, 255, 255}) f.u8(v);      /* one of coordinate 1 and map 1 */
        for (int k = 0; k < 12; k++) f.u8(255);
        for (int k = 0; k < 3; k++) {
            for (float v : x.bend) f.f32(v);
            for (int v : {x.bend_power, 255, 255, 255}) f.u8(v);
        }
        for (int k = 0; k < 4; k++) for (int v : {0, 0, 255, 255}) f.u8(v);
        for (int k = 0; k < 16; k++) for (int v : {0, 0, k || !x.bends() ? 0 : 7, k || !x.bends() ? 0 : 1, 0, 0, 0, 0, 0, 255, 255, 255}) f.u8(v);
        while (f.size() < at + 0x138) f.u8(0);
    });
    each(0x1C, [&](const Material& x) { f.u32((uint32_t)x.cull); });
    each(0x20, [&](const Material& x) { f.raw(x.color.data(), 4); });
    table(f, b, 0x24, [&] { f.u8(1); });
    /* light, source of the color, which lights, how it falls off with the angle and the distance, source of the ambient color */
    each(0x28, [&](const Material& x) {
        for (int k = 0; k < 2; k++) {
            const bool on = x.light && !k;
            for (int v : {(int)on, (int)x.vertex_color, (int)on, on ? 2 : 0, 2, 0, 255, 255}) f.u8(v);
        }
    });
    each(0x2C, [&](const Material& x) { f.raw(x.ambient.data(), 4); });
    table(f, b, 0x34, [&] { f.u8(0), f.u8(1), f.u8(2); });
    table(f, b, 0x38, [&] {
        for (const Material& x : m.materials) f.u8(!x.projected), f.u8(x.source), f.u8(30), f.u8(255);
        for (int v : {1, 4, 60, 255}) f.u8(v);
    });
    each(0x40, [&](const Material& x) {
        f.u8(!x.projected), f.u8(x.mapping), f.u16(0xFFFF);
        f.f32(0.5f), f.f32(0.5f), f.f32(0.5f), f.f32(x.move.sx), f.f32(x.move.sy);
        f.u16(x.move.turn), f.u16(0xFFFF), f.f32(x.move.tx), f.f32(x.move.ty);
        for (int k = 0; k < 16; k++) f.f32(k % 5 ? 0.0f : 1.0f);
    });
    table(f, b, 0x48, [&] {
        for (const Material& x : m.materials) f.u16(x.texture < 0 ? 0 : x.texture);
        for (const Material& x : m.materials) f.u16(x.second < 0 ? 0 : x.second);
    });
    table(f, b, 0x4C, [&] { for (int v : {0, 0, 4, 255, 255, 255, 4, 255, 255, 255, 255, 255}) f.u8(v); });
    each(0x50, [&](const Material& x) { for (int v : x.c0) f.u16(v); });
    each(0x54, [&](const Material& x) { f.raw(x.k0.data(), 4); });
    table(f, b, 0x58, [&] { f.u8(1), f.u8(3); });
    table(f, b, 0x5C, [&] {
        static const int stages[4][20] = {{255, 15, 8, 10, 15, 0, 0, 0, 1, 0, 7, 4, 5, 7, 0, 0, 0, 1, 0, 255},     /* texture x color */
                                          {255, 15, 15, 15, 10, 0, 0, 0, 1, 0, 7, 7, 7, 5, 0, 0, 0, 1, 0, 255},    /* color */
                                          {255, 15, 0, 2, 15, 0, 0, 0, 1, 0, 7, 0, 1, 7, 0, 0, 0, 1, 0, 255},      /* x register 0 */
                                          {255, 15, 0, 14, 15, 0, 0, 0, 1, 0, 7, 0, 6, 7, 0, 0, 0, 1, 0, 255}};    /* x constant 0 */
        for (const auto& s : stages) for (int v : s) f.u8(v);
    });
    table(f, b, 0x60, [&] { f.u8(0), f.u8(0), f.u16(0xFFFF); });
    table(f, b, 0x64, [&] { for (int v : {0, 1, 2, 3}) f.u8(v); });
    table(f, b, 0x68, [&] {
        f.u16(0), f.u16(320);
        for (float v : {0.0f, 0.0f, 0.1f, 10000.0f}) f.f32(v);
        f.u32(0x00FFFFFF);
        for (int i = 0; i < 10; i++) f.u16(256);
    });
    /* always; at least half */
    table(f, b, 0x6C, [&] { for (int v : {7, 0, 0, 7, 0, 255, 255, 255, 6, 128, 0, 7, 255, 255, 255, 255}) f.u8(v); });
    table(f, b, 0x70, [&] { for (int v : {0, 1, 0, 3, 1, 4, 5, 3}) f.u8(v); });
    table(f, b, 0x74, [&] { for (int v : {1, 3, 1, 255, 1, 3, 0, 255}) f.u8(v); });
    table(f, b, 0x78, [&] { f.u8(0); });
    table(f, b, 0x7C, [&] { f.u8(1); });
    table(f, b, 0x80, [&] { f.u8(0), f.u8(255), f.u16(0xFFFF), f.f32(1), f.f32(1), f.f32(1); });
    end_block(f, b);
}

inline void write_node(const Model& m, int joint, Bytes& f) {
    f.u16(0x10), f.u16(joint), f.u16(1), f.u16(0);
    for (int s : m.joints[(size_t)joint].shapes) for (int v : {0x11, s, 1, 0, 0x12, s, 2, 0}) f.u16(v);
    for (size_t i = 0; i < m.joints.size(); i++) if (m.joints[i].parent == joint) write_node(m, (int)i, f);
    f.u16(2), f.u16(0);
}

inline uint32_t letters(const std::string& s) { return (uint32_t)s[0] << 24 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 8 | (uint32_t)s[3]; }

inline Written write(const Model& m) {
    Written w;
    Bytes f;
    f.u32('J3D2'), f.u32(letters(m.kind)), f.u32(0), f.u32(7);
    for (int i = 0; i < 4; i++) f.u32(0xFFFFFFFF);
    size_t b = start_block(f, 'INF1', 0x18);
    uint32_t vertices = 0;
    for (const Shape& s : m.shapes) vertices += (uint32_t)s.v.size();
    f.set(b + 0x0C, (uint32_t)m.shapes.size()), f.set(b + 0x10, vertices);
    table(f, b, 0x14, [&] { write_node(m, 0, f), f.u32(0); });
    end_block(f, b);
    b = start_block(f, 'EVP1', 0x1C);
    if (!m.envelopes.empty()) {
        f.set(b + 8, (uint16_t)m.envelopes.size());
        table(f, b, 0x0C, [&] { for (const auto& e : m.envelopes) f.u8((int)e.parts.size()); });
        f.set(b + 0x10, (uint32_t)(f.size() - b));  /* right behind the sizes, on the disc too: an odd place if their number is odd */
        for (const auto& e : m.envelopes) for (const auto& p : e.parts) f.u16(p.first);
        table(f, b, 0x14, [&] { for (const auto& e : m.envelopes) for (const auto& p : e.parts) f.f32(p.second); });
        table(f, b, 0x18, [&] { for (const Matrix& x : m.bind()) { float v[3][4]; inverse(x).floats(v); f.raw(v, sizeof v); } });
    }
    end_block(f, b);
    b = start_block(f, 'DRW1', 0x14);
    const size_t joints = m.joints.size(), envelopes = m.envelopes.size();
    f.set(b + 8, (uint16_t)(joints + envelopes * 2));          /* the second time is what J3D drops */
    table(f, b, 0x0C, [&] { for (size_t i = 0; i < joints + envelopes * 2; i++) f.u8(i >= joints); });
    table(f, b, 0x10, [&] { for (size_t i = 0; i < joints + envelopes * 2; i++) f.u16((int)(i < joints ? i : (i - joints) % envelopes)); });
    end_block(f, b);
    b = start_block(f, 'JNT1', 0x18);
    f.set(b + 8, (uint16_t)joints);
    table(f, b, 0x0C, [&] {
        for (const Joint& j : m.joints) {
            f.u16(0), f.u8(0), f.u8(0xFF);
            for (float v : j.pose.scale) f.f32(v);
            for (int v : j.pose.turn) f.u16(v);
            f.u16(0xFFFF);
            for (float v : j.pose.place) f.f32(v);
            for (float v : {100.0f, -50.0f, -50.0f, -50.0f, 50.0f, 50.0f, 50.0f}) f.f32(v);
        }
    });
    table(f, b, 0x10, [&] { for (size_t i = 0; i < joints; i++) f.u16((int)i); });
    table(f, b, 0x14, [&] { std::vector<std::string> l; for (const auto& j : m.joints) l.push_back(j.name); names(f, l); });
    end_block(f, b);
    b = start_block(f, 'MSH1', 32);
    write_mesh(m, f, w.vertices, w.commands);
    end_block(f, b);
    write_materials(m, f);
    b = start_block(f, 'TEX1', 0x14);
    f.set(b + 8, (uint16_t)m.textures.size());
    f.align(32);
    f.set(b + 0x0C, (uint32_t)(f.size() - b));
    const size_t n = m.textures.size();
    for (size_t i = 0; i < n; i++) {
        const files::Texture& t = *m.textures[i];
        f.u8(t.record.gx_format), f.u8(1), f.u16(t.w), f.u16(t.h);
        f.u8(1), f.u8(1), f.u8(0), f.u8(0), f.u16(0), f.u32(0), f.u32(0);
        f.u8(1), f.u8(1), f.u8(0), f.u8(0), f.u8(1), f.u8(0), f.u16(0);
        f.u32((uint32_t)((n - i) * 32 + i * sizeof(GxbTexture)));   /* from this struct to its record */
    }
    for (const files::Texture* t : m.textures) f.put(t->record);
    table(f, b, 0x10, [&] { std::vector<std::string> l; for (const auto* t : m.textures) l.push_back(t->name); names(f, l); });
    end_block(f, b);
    f.set(8, (uint32_t)f.size());
    w.file = f.b;
    return w;
}

/* ---- animations ---- */

struct Key { float frame, value, slope; };
using Track = std::vector<Key>;                     /* of one number; a single key holds it */

/* Tracks that share one pool of numbers, as J3D reads them. T is their type in the file */
template <typename T> struct Pool {
    std::vector<T> values;
    void add(Bytes& rows, const Track& t) {         /* frame, value, slope for each key */
        rows.u16((int)t.size()), rows.u16((int)values.size()), rows.u16(0);
        if (t.size() == 1) values.push_back((T)t[0].value);
        else for (const Key& k : t) values.push_back((T)k.frame), values.push_back((T)k.value), values.push_back((T)k.slope);
    }
    void full(Bytes& rows, const std::vector<float>& v) {      /* a value for each frame */
        rows.u16((int)v.size()), rows.u16((int)values.size());
        for (float x : v) values.push_back((T)x);
    }
    void put(Bytes& f, size_t block, size_t field) const { table(f, block, field, [&] { f.raw(values.data(), values.size() * sizeof(T)); }); }
};
inline double value(const Track& t, double frame) { /* a cubic between two keys with their slopes */
    if (t.size() == 1 || frame <= t.front().frame) return t.front().value;
    if (frame >= t.back().frame) return t.back().value;
    size_t i = 1;
    while (t[i].frame <= frame) i++;
    const Key &a = t[i - 1], &b = t[i];
    const double d = b.frame - a.frame, x = (frame - a.frame) / d, y = 1 - x;
    return a.value * (1 + 2 * x) * y * y + b.value * (3 - 2 * x) * x * x + d * (a.slope * x * y * y - b.slope * x * x * y);
}
template <class F> std::vector<uint8_t> animation(const std::string& kind, uint32_t tag, size_t header, int frames, size_t frames_at, F fill) {
    Bytes f;
    f.u32('J3D1'), f.u32(letters(kind)), f.u32(0), f.u32(1);
    for (int i = 0; i < 4; i++) f.u32(0xFFFFFFFF);
    const size_t b = start_block(f, tag, header);
    f.b[b + 8] = 2;
    f.set(b + frames_at, (uint16_t)frames);
    fill(f, b);
    end_block(f, b);
    f.set(8, (uint32_t)f.size());
    return f.b;
}
inline void rows_at(Bytes& f, size_t b, size_t field, const Bytes& rows) { table(f, b, field, [&] { f.raw(rows.b.data(), rows.size()); }); }

using JointTracks = std::array<Track, 9>;           /* scale, turns, place: x, y, z each */
inline std::vector<uint8_t> joints_keyed(int frames, const std::vector<JointTracks>& joints) {
    return animation("bck1", 'ANK1', 0x24, frames, 0x0A, [&](Bytes& f, size_t b) {
        Pool<float> scale, place;
        Pool<int16_t> turn;
        Bytes rows;
        for (const JointTracks& j : joints)
            for (size_t axis = 0; axis < 3; axis++) scale.add(rows, j[axis]), turn.add(rows, j[3 + axis]), place.add(rows, j[6 + axis]);
        f.set(b + 0x0C, (uint16_t)joints.size());
        rows_at(f, b, 0x14, rows);
        scale.put(f, b, 0x18), turn.put(f, b, 0x1C), place.put(f, b, 0x20);
    });
}
inline std::vector<uint8_t> joints_full(int frames, const std::vector<std::array<std::vector<float>, 9>>& joints) {
    return animation("bca1", 'ANF1', 0x24, frames, 0x0A, [&](Bytes& f, size_t b) {
        Pool<float> scale, place;
        Pool<int16_t> turn;
        Bytes rows;
        for (const auto& j : joints)
            for (size_t axis = 0; axis < 3; axis++) scale.full(rows, j[axis]), turn.full(rows, j[3 + axis]), place.full(rows, j[6 + axis]);
        f.set(b + 0x0C, (uint16_t)joints.size());
        rows_at(f, b, 0x14, rows);
        scale.put(f, b, 0x18), turn.put(f, b, 0x1C), place.put(f, b, 0x20);
    });
}
using Names = std::vector<std::string>;
inline void targets(Bytes& f, size_t b, size_t ids, size_t name, const Names& materials) {
    table(f, b, ids, [&] { for (size_t i = 0; i < materials.size(); i++) f.u16((int)i); });
    table(f, b, name, [&] { names(f, materials); });
}
/* For each material: the first texture matrix's scale x, scale y, turn, place x, place y */
inline std::vector<uint8_t> texture_matrix(int frames, const Names& materials, const std::vector<std::array<Track, 5>>& moves) {
    return animation("btk1", 'TTK1', 0x60, frames, 0x0A, [&](Bytes& f, size_t b) {
        Pool<float> scale, place;
        Pool<int16_t> turn;
        Bytes rows;
        const Track one = {{0, 1, 0}}, none = {{0, 0, 0}};
        for (const auto& m : moves) {               /* J3D has a third axis, and turns around that */
            scale.add(rows, m[0]), turn.add(rows, none), place.add(rows, m[3]);
            scale.add(rows, m[1]), turn.add(rows, none), place.add(rows, m[4]);
            scale.add(rows, one), turn.add(rows, m[2]), place.add(rows, none);
        }
        f.set(b + 0x0C, (uint16_t)(moves.size() * 3)), f.set(b + 0x0E, (uint16_t)scale.values.size());
        f.set(b + 0x10, (uint16_t)turn.values.size()), f.set(b + 0x12, (uint16_t)place.values.size());
        rows_at(f, b, 0x14, rows);
        targets(f, b, 0x18, 0x1C, materials);
        table(f, b, 0x20, [&] { for (size_t i = 0; i < moves.size(); i++) f.u8(0); });
        table(f, b, 0x24, [&] { for (size_t i = 0; i < moves.size() * 3; i++) f.f32(0.5f); });
        scale.put(f, b, 0x28), turn.put(f, b, 0x2C), place.put(f, b, 0x30);
    });
}
using ColorTrack = std::array<Track, 4>;
/* Register 0 and constant 0 of each material */
inline std::vector<uint8_t> registers(int frames, const Names& materials, const std::vector<ColorTrack>& c, const std::vector<ColorTrack>& k) {
    return animation("brk1", 'TRK1', 0x58, frames, 0x0A, [&](Bytes& f, size_t b) {
        const auto put = [&](const std::vector<ColorTrack>& list, size_t count, size_t counts, size_t at, size_t ids, size_t name, size_t pools) {
            Pool<int16_t> pool[4];
            Bytes rows;
            for (const ColorTrack& t : list) {
                for (size_t i = 0; i < 4; i++) pool[i].add(rows, t[i]);
                rows.u8(0), rows.u8(255), rows.u16(0xFFFF);
            }
            f.set(b + count, (uint16_t)list.size());
            rows_at(f, b, at, rows);
            targets(f, b, ids, name, materials);
            for (size_t i = 0; i < 4; i++) f.set(b + counts + i * 2, (uint16_t)pool[i].values.size()), pool[i].put(f, b, pools + i * 4);
        };
        put(c, 0x0C, 0x10, 0x20, 0x28, 0x30, 0x38), put(k, 0x0E, 0x18, 0x24, 0x2C, 0x34, 0x48);
    });
}
inline std::vector<uint8_t> colors_keyed(int frames, const Names& materials, const std::vector<ColorTrack>& list) {
    return animation("bpk1", 'PAK1', 0x34, frames, 0x0C, [&](Bytes& f, size_t b) {
        Pool<int16_t> pool[4];
        Bytes rows;
        for (const ColorTrack& t : list) for (size_t i = 0; i < 4; i++) pool[i].add(rows, t[i]);
        f.set(b + 0x0E, (uint16_t)list.size());
        rows_at(f, b, 0x18, rows);
        targets(f, b, 0x1C, 0x20, materials);
        for (size_t i = 0; i < 4; i++) f.set(b + 0x10 + i * 2, (uint16_t)pool[i].values.size()), pool[i].put(f, b, 0x24 + i * 4);
    });
}
inline std::vector<uint8_t> colors_full(int frames, const Names& materials, const std::vector<std::array<std::vector<float>, 4>>& list) {
    return animation("bpa1", 'PAF1', 0x34, frames, 0x0C, [&](Bytes& f, size_t b) {
        Pool<uint8_t> pool[4];
        Bytes rows;
        for (const auto& t : list) for (size_t i = 0; i < 4; i++) pool[i].full(rows, t[i]);
        f.set(b + 0x0E, (uint16_t)list.size());
        rows_at(f, b, 0x18, rows);
        targets(f, b, 0x1C, 0x20, materials);
        for (size_t i = 0; i < 4; i++) f.set(b + 0x10 + i * 2, (uint16_t)pool[i].values.size()), pool[i].put(f, b, 0x24 + i * 4);
    });
}
inline std::vector<uint8_t> pattern(int frames, const Names& materials, const std::vector<std::vector<float>>& textures) {
    return animation("btp1", 'TPT1', 0x20, frames, 0x0A, [&](Bytes& f, size_t b) {
        Pool<uint16_t> pool;
        Bytes rows;
        for (const auto& t : textures) pool.full(rows, t), rows.u8(0), rows.u8(255), rows.u16(0xFFFF);
        f.set(b + 0x0C, (uint16_t)textures.size()), f.set(b + 0x0E, (uint16_t)pool.values.size());
        rows_at(f, b, 0x10, rows);
        pool.put(f, b, 0x14);
        targets(f, b, 0x18, 0x1C, materials);
    });
}
inline std::vector<uint8_t> visibility(int frames, const std::vector<std::vector<float>>& shapes) {
    return animation("bva1", 'VAF1', 0x18, frames, 0x0A, [&](Bytes& f, size_t b) {
        Pool<uint8_t> pool;
        Bytes rows;
        for (const auto& t : shapes) pool.full(rows, t);
        f.set(b + 0x0C, (uint16_t)shapes.size()), f.set(b + 0x0E, (uint16_t)pool.values.size());
        rows_at(f, b, 0x10, rows);
        pool.put(f, b, 0x14);
    });
}

} /* namespace models */
#endif

// SPDX-License-Identifier: GPL-3.0-or-later
// Builds a made-up skinned tube the way docs/mesh-format.md says, then checks
// that gxb/mesh.h accepts it and rejects it once damaged. Run by test_mesh.py.
#include "gxb/mesh.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <new>
#include <string>
#include <vector>

static int s_failed;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); s_failed = 1; } } while (0)

struct Section {   // 32-byte aligned, exactly sized so ASan sees a read past the end
    uint8_t* raw = nullptr;
    uint32_t size = 0;
    explicit Section(const std::vector<uint8_t>& v) : size(uint32_t(v.size())) {
        raw = static_cast<uint8_t*>(::operator new(size, std::align_val_t(32)));
        memcpy(raw, v.data(), size);
    }
    Section(const Section&) = delete;
    Section& operator=(const Section&) = delete;
    ~Section() { ::operator delete(raw, std::align_val_t(32)); }
};

struct SrcVertex { uint8_t slot; uint16_t pos, nrm, tex; };   // one display-list vertex, slot = PNMTXIDX / 3
struct SrcGroup { std::vector<uint16_t> mtx; std::vector<std::vector<SrcVertex>> strips; };
struct Source {
    std::vector<int16_t> pos, nrm, tex;   // 3, 3 and 2 a vertex
    int pos_frac, nrm_frac, tex_frac;
    uint16_t draw_mtx_count;
    std::vector<SrcGroup> groups;
};

struct Built { std::vector<uint8_t> cpu, gpu, cmd; };

template <class T> static uint32_t put(std::vector<uint8_t>& v, const T* p, size_t n) {
    uint32_t at = uint32_t(v.size());
    v.insert(v.end(), reinterpret_cast<const uint8_t*>(p), reinterpret_cast<const uint8_t*>(p + n));
    return at;
}
static void pad32(std::vector<uint8_t>& v) { v.resize((v.size() + 31) & ~size_t(31)); }

static uint32_t pack_normal(const int16_t* n) {
    double x = n[0], y = n[1], z = n[2], len = std::sqrt(x * x + y * y + z * z);
    auto q = [&](double c, double m) { return int32_t(std::floor((len > 0 ? c / len : 0) * m + 0.5)); };
    return (uint32_t(q(x, 1023)) & 0x7FF) | (uint32_t(q(y, 1023)) & 0x7FF) << 11 | (uint32_t(q(z, 511)) & 0x3FF) << 22;
}

static void put_segment(std::vector<uint32_t>& w, uint32_t prim, const std::vector<uint16_t>& idx) {
    w.push_back(GXB_CMD_BEGIN_END);
    w.push_back(prim);
    size_t i = 0;
    while (idx.size() - i >= 2) {
        uint32_t pairs = uint32_t((idx.size() - i) / 2);
        if (pairs > GXB_CMD_MAX_WORDS) pairs = GXB_CMD_MAX_WORDS;
        w.push_back(GXB_CMD_ELEMENT16 | pairs << 18);
        for (uint32_t k = 0; k < pairs; k++, i += 2) w.push_back(idx[i] | uint32_t(idx[i + 1]) << 16);
    }
    if (i < idx.size()) { w.push_back(GXB_CMD_ELEMENT32); w.push_back(idx[i]); }
    w.push_back(GXB_CMD_BEGIN_END);
    w.push_back(0);
    w.push_back(GXB_CMD_RETURN);
}

static Built build(const Source& src) {
    struct Batch { std::vector<uint16_t> palette, list, strip; uint16_t first, count; };
    std::vector<Batch> batches;
    std::vector<uint8_t> vtx;
    std::vector<uint16_t> src_pos;
    std::map<std::string, uint16_t> known;
    uint16_t carried[10];
    memset(carried, 0xFF, sizeof carried);

    for (size_t g = 0; g < src.groups.size(); g++) {
        const SrcGroup& grp = src.groups[g];
        bool used[10] = {};
        for (auto& s : grp.strips) for (auto& v : s) used[v.slot] = true;
        std::vector<uint16_t> want;
        auto add = [](std::vector<uint16_t>& p, uint16_t m) {
            for (uint16_t x : p) if (x == m) return;
            p.push_back(m);
        };
        for (size_t i = 0; i < 10; i++) {
            bool listed = i < grp.mtx.size() && grp.mtx[i] != 0xFFFF;
            if (listed) carried[i] = grp.mtx[i];
            if (listed || used[i]) add(want, carried[i]);
        }
        std::vector<uint16_t> merged = batches.empty() ? want : batches.back().palette;
        for (uint16_t m : want) add(merged, m);
        if (batches.empty() || merged.size() > GXB_MESH_PALETTE_MAX)
            batches.push_back({ want, {}, {}, uint16_t(g), 0 });
        else
            batches.back().palette = merged;
        Batch& b = batches.back();
        b.count++;

        for (auto& s : grp.strips) {
            std::vector<uint16_t> run;
            for (auto& v : s) {
                uint16_t row = 0;
                while (b.palette[row] != carried[v.slot]) row++;
                int16_t p[4] = { src.pos[v.pos * 3], src.pos[v.pos * 3 + 1], src.pos[v.pos * 3 + 2], int16_t(row * 3) };
                uint32_t n = pack_normal(&src.nrm[v.nrm * 3]);
                std::string key(reinterpret_cast<char*>(p), 8);
                key.append(reinterpret_cast<char*>(&n), 4);
                key.append(reinterpret_cast<const char*>(&src.tex[v.tex * 2]), 4);
                auto it = known.emplace(key, uint16_t(known.size()));
                if (it.second) { put(vtx, key.data(), key.size()); src_pos.push_back(v.pos); }
                run.push_back(it.first->second);
            }
            for (size_t i = 0; i + 2 < run.size(); i++) {
                uint16_t a = run[i + (i & 1)], c = run[i + 1 - (i & 1)], d = run[i + 2];
                if (a != c && c != d && a != d) b.list.insert(b.list.end(), { a, c, d });
            }
            if (!b.strip.empty()) {
                bool odd = b.strip.size() & 1;
                b.strip.push_back(b.strip.back());
                b.strip.push_back(run[0]);
                if (odd) b.strip.push_back(run[0]);
            }
            b.strip.insert(b.strip.end(), run.begin(), run.end());
        }
    }

    GxbMeshLayout lay = {};
    memset(lay.nv_format, GXB_NV_OFF, sizeof lay.nv_format);
    lay.stride = 16;
    lay.attr_count = 3;
    lay.attr_mask = 1 << GXB_SLOT_POS | 1 << GXB_SLOT_NRM | 1 << GXB_SLOT_TEX(0);
    lay.nv_format[GXB_SLOT_POS] = GXB_NV_S16X4;
    lay.nv_format[GXB_SLOT_NRM] = GXB_NV_CMP;
    lay.nv_format[GXB_SLOT_TEX(0)] = GXB_NV_S16X2;
    lay.offset[GXB_SLOT_NRM] = 8;
    lay.offset[GXB_SLOT_TEX(0)] = 12;
    lay.pos_frac = uint8_t(src.pos_frac);
    lay.tex_frac[0] = uint8_t(src.tex_frac);

    GxbMeshShape shp = {};
    shp.vertex_count = uint16_t(known.size());
    shp.batch_count = uint16_t(batches.size());
    shp.gx_attrs = GXB_GX_PNMTXIDX | GXB_GX_POS | GXB_GX_NRM | GXB_GX_TEX(0);
    shp.mtx_type = GXB_MTX_MULTI;
    shp.src_group_count = uint16_t(src.groups.size());
    shp.cull_radius = -1;

    std::vector<GxbMeshBatch> out;
    std::vector<uint16_t> palette;
    std::vector<uint32_t> words;
    for (Batch& b : batches) {
        bool strip = b.strip.size() * 4 <= b.list.size() * 3;
        const std::vector<uint16_t>& idx = strip ? b.strip : b.list;
        GxbMeshBatch o = {};
        o.cmd_off = uint32_t(words.size() * 4);
        o.index_count = uint32_t(idx.size());
        o.palette_first = uint32_t(palette.size());
        o.src_group_first = b.first;
        o.src_group_count = b.count;
        o.palette_count = uint16_t(b.palette.size());
        o.prim = strip ? GXB_PRIM_TRIANGLE_STRIP : GXB_PRIM_TRIANGLES;
        palette.insert(palette.end(), b.palette.begin(), b.palette.end());
        put_segment(words, o.prim, idx);
        CHECK(words.size() * 4 - o.cmd_off == (gxb_mesh_cmd_words(o.index_count) + 1) * 4);
        out.push_back(o);
    }

    Built r;
    r.gpu = vtx;
    put(r.cmd, words.data(), words.size());
    pad32(r.gpu);
    pad32(r.cmd);
    GxbMesh m = {};
    put(r.cpu, &m, 1);
    m.shapes_off = put(r.cpu, &shp, 1);
    m.layouts_off = put(r.cpu, &lay, 1);
    m.batches_off = put(r.cpu, out.data(), out.size());
    m.palette_off = put(r.cpu, palette.data(), palette.size());
    m.src_pos_off = put(r.cpu, src_pos.data(), src_pos.size());
    pad32(r.cpu);
    m.magic = GXB_MESH_MAGIC;
    m.version = GXB_MESH_VERSION;
    m.header_size = sizeof m;
    m.flags = GXB_MESH_HAS_SRC_POS;
    m.cpu_size = uint32_t(r.cpu.size());
    m.gpu_size = uint32_t(r.gpu.size());
    m.cmd_size = uint32_t(r.cmd.size());
    m.palette_count = uint32_t(palette.size());
    m.shape_count = m.layout_count = 1;
    m.batch_count = uint16_t(out.size());
    m.draw_mtx_count = src.draw_mtx_count;
    m.vertex_count = uint32_t(src_pos.size());
    m.src_pos_count = uint32_t(src.pos.size() / 3);
    for (int i = 0; i < 3; i++) {
        m.first_pos[i] = float(std::ldexp(src.pos[i], -src.pos_frac));
        m.first_nrm[i] = float(std::ldexp(src.nrm[i], -src.nrm_frac));
    }
    memcpy(r.cpu.data(), &m, sizeof m);
    return r;
}

// 32 around, 24 bands, a texture seam, a joint for every two rings
enum { AROUND = 32, BANDS = 24 };
static Source tube(int strip_tris) {
    Source s;
    s.pos_frac = 4; s.nrm_frac = 14; s.tex_frac = 12;
    for (int r = 0; r <= BANDS; r++)
        for (int a = 0; a <= AROUND; a++) {
            double t = a * 6.283185307179586 / AROUND, k = 60 + 20 * std::sin(r * 0.4);
            if (a < AROUND) {
                s.pos.insert(s.pos.end(), { int16_t(std::lround(k * std::cos(t) * 16)), int16_t(r * 10 * 16),
                                            int16_t(std::lround(k * std::sin(t) * 16)) });
                double slope = -8 * std::cos(r * 0.4) / 10, l = std::sqrt(1 + slope * slope);
                s.nrm.insert(s.nrm.end(), { int16_t(std::lround(std::cos(t) / l * 16384)), int16_t(std::lround(slope / l * 16384)),
                                            int16_t(std::lround(std::sin(t) / l * 16384)) });
            }
            s.tex.insert(s.tex.end(), { int16_t(a * 4096 / AROUND), int16_t(r * 4096 / BANDS) });
        }
    s.draw_mtx_count = BANDS / 2 + 1;
    // Group 0 has matrices 0..9. Group 1 replaces slots 0..2 and still uses the 9 in slot 9.
    s.groups.resize(2);
    for (uint16_t i = 0; i < 10; i++) s.groups[0].mtx.push_back(i);
    s.groups[1].mtx = { 10, 11, 12, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
    for (int r = 0; r < BANDS; r++) {
        SrcGroup& g = s.groups[r < 19 ? 0 : 1];
        int quads = strip_tris / 2;
        for (int a0 = 0; a0 < AROUND; a0 += quads) {
            std::vector<SrcVertex> strip;
            for (int a = a0; a <= a0 + quads && a <= AROUND; a++)
                for (int k = 0; k < 2; k++) {
                    int ring = r + k, mtx = ring / 2, at = ring * AROUND + a % AROUND;
                    strip.push_back({ uint8_t(mtx < 10 ? mtx : mtx - 10), uint16_t(at), uint16_t(at),
                                      uint16_t(ring * (AROUND + 1) + a) });
                }
            g.strips.push_back(strip);
        }
    }
    return s;
}

static uint32_t gx_bytes(const Source& s) {
    uint32_t n = 0;
    for (const auto* v : { &s.pos, &s.nrm, &s.tex }) n += (uint32_t(v->size()) * 2 + 31) & ~31u;
    for (auto& g : s.groups) {
        uint32_t dl = 0;
        for (auto& st : g.strips) dl += 3 + 7 * uint32_t(st.size());
        n += (dl + 31) & ~31u;
    }
    return n;
}

static GxbMeshError check(const Section& c, const Section& g, const Section& d) {
    GxbMeshError e = gxb_mesh_validate(c.raw, c.size, g.size, d.size);
    return e ? e : gxb_mesh_validate_deep(reinterpret_cast<const GxbMesh*>(c.raw), g.raw, d.raw);
}

template <class F> static void damaged(const Built& b, const char* what, GxbMeshError want, F hurt) {
    Section c(b.cpu), g(b.gpu), d(b.cmd);
    GxbMesh* m = reinterpret_cast<GxbMesh*>(c.raw);
    hurt(m, const_cast<GxbMeshShape*>(gxb_mesh_shapes(m)), const_cast<GxbMeshLayout*>(gxb_mesh_layouts(m)),
         const_cast<GxbMeshBatch*>(gxb_mesh_batches(m)), g.raw, reinterpret_cast<uint32_t*>(d.raw));
    GxbMeshError got = check(c, g, d);
    if (got != want) { printf("FAIL %s: error %d, expected %d\n", what, got, want); s_failed = 1; }
}
#define HURT(want, stmt) \
    damaged(b, #stmt, want, [&](GxbMesh* m, GxbMeshShape* s, GxbMeshLayout* l, GxbMeshBatch* t, uint8_t* g, uint32_t* w) { \
        (void)m; (void)s; (void)l; (void)t; (void)g; (void)w; stmt; })

int main() {
    for (int tris : { 64, 6, 2 }) {
        Source src = tube(tris);
        Built b = build(src);
        Section c(b.cpu), g(b.gpu), d(b.cmd);
        CHECK(check(c, g, d) == GXB_MESH_OK);
        const GxbMesh* m = reinterpret_cast<const GxbMesh*>(c.raw);
        const GxbMeshBatch* t = gxb_mesh_batches(m);
        CHECK(m->batch_count == 1 && t->src_group_count == 2 && t->palette_count == 13);
        CHECK(t->prim == (tris == 2 ? GXB_PRIM_TRIANGLES : GXB_PRIM_TRIANGLE_STRIP));
        printf("tube, %2d-triangle strips: GX %u, GXBM %u = cpu %u (source map %u) + gpu %u + cmd %u; %u vertices, %u indices\n",
               tris, gx_bytes(src), c.size + g.size + d.size, c.size, m->vertex_count * 2, g.size, d.size,
               m->vertex_count, t->index_count);
    }

    const Built b = build(tube(6));
    const uint32_t big = 0xFFFFFFF0u;
    HURT(GXB_MESH_E_MAGIC, m->magic ^= 1);
    HURT(GXB_MESH_E_VERSION, m->version++);
    HURT(GXB_MESH_E_VERSION, m->header_size = 92);
    HURT(GXB_MESH_E_SIZE, m->cpu_size += 32);
    HURT(GXB_MESH_E_SIZE, m->gpu_size -= 32);
    HURT(GXB_MESH_E_SIZE, m->cmd_size = 0);
    HURT(GXB_MESH_E_TABLE, m->shapes_off = big);
    HURT(GXB_MESH_E_TABLE, m->shape_count = 0xFFFF);
    HURT(GXB_MESH_E_TABLE, m->layouts_off += 2);
    HURT(GXB_MESH_E_TABLE, m->batches_off = 0);
    HURT(GXB_MESH_E_TABLE, m->palette_count = 0x80000001u);
    HURT(GXB_MESH_E_TABLE, m->src_pos_off = m->cpu_size - 2);
    HURT(GXB_MESH_E_TABLE, m->vertex_count = 0x7FFFFFFF);
    HURT(GXB_MESH_E_TABLE, m->flags = 0);
    HURT(GXB_MESH_E_PALETTE, m->draw_mtx_count = 12);
    HURT(GXB_MESH_E_LAYOUT, l->stride = 12);
    HURT(GXB_MESH_E_LAYOUT, l->nv_format[GXB_SLOT_NRM] = 0x31);
    HURT(GXB_MESH_E_LAYOUT, l->offset[GXB_SLOT_TEX(0)] = 14);
    HURT(GXB_MESH_E_LAYOUT, l->attr_mask |= 2);
    HURT(GXB_MESH_E_SHAPE, s->layout = 1);
    HURT(GXB_MESH_E_SHAPE, s->batch_count = 2);
    HURT(GXB_MESH_E_SHAPE, s->first_vertex = 1);
    HURT(GXB_MESH_E_SHAPE, s->gx_attrs |= GXB_GX_CLR(0));
    HURT(GXB_MESH_E_SHAPE, s->cull_radius = NAN);
    HURT(GXB_MESH_E_SHAPE, m->vertex_count--);
    HURT(GXB_MESH_E_SHAPE, m->batch_count = 0);
    HURT(GXB_MESH_E_VERTICES, s->vtx_off = m->gpu_size);
    HURT(GXB_MESH_E_VERTICES, s->vtx_off = 4);
    HURT(GXB_MESH_E_VERTICES, s->vertex_count = 0xFFFF);
    HURT(GXB_MESH_E_BATCH, t->index_count = 2);
    HURT(GXB_MESH_E_BATCH, t->index_count = big);
    HURT(GXB_MESH_E_BATCH, t->prim = 8);
    HURT(GXB_MESH_E_BATCH, t->src_group_count = 3);
    HURT(GXB_MESH_E_PALETTE, t->palette_count = 17);
    HURT(GXB_MESH_E_PALETTE, t->palette_first = big);
    HURT(GXB_MESH_E_COMMAND, t->cmd_off = m->cmd_size);
    HURT(GXB_MESH_E_COMMAND, t->index_count += 512);
    HURT(GXB_MESH_E_COMMAND, w[0] = 0);
    HURT(GXB_MESH_E_COMMAND, w[2] += 1u << 18);
    HURT(GXB_MESH_E_COMMAND, w[gxb_mesh_cmd_words(t->index_count)] = 0);
    HURT(GXB_MESH_E_INDEX, w[3] = 0xFFFF0000u);
    HURT(GXB_MESH_E_MATRIX, g[6] = 13 * 3);
    HURT(GXB_MESH_E_MATRIX, g[6] = 1);
    HURT(GXB_MESH_E_SOURCE, m->src_pos_count = 5);

    // Whatever lands in the CPU section, nothing reads outside the three sections (ASan is watching).
    Section c(b.cpu), g(b.gpu), d(b.cmd);
    uint32_t seed = 1, passed = 0, tables = reinterpret_cast<GxbMesh*>(c.raw)->src_pos_off;
    auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    for (int i = 0; i < 100000; i++) {
        uint32_t at = rnd() % (tables / 2) * 2, bytes = 2 + 2 * (rnd() & 1);
        if (at + bytes > tables) bytes = 2;
        uint32_t v = rnd() & 1 ? rnd() : rnd() % 64 * 0x3FFFFFFu;
        memcpy(c.raw + at, &v, bytes);
        if (check(c, g, d) == GXB_MESH_OK) passed++;
        memcpy(c.raw + at, b.cpu.data() + at, bytes);
    }
    CHECK(check(c, g, d) == GXB_MESH_OK);
    printf("100000 random edits: %u harmless, the rest rejected\n", passed);
    if (!s_failed) puts("OK");
    return s_failed;
}

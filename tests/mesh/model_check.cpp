// SPDX-License-Identifier: GPL-3.0-or-later
// Checks one converted model with the console's own header, then draws it on the CPU and compares every triangle.
//
// Usage: model_check <base>: reads <base>.cpu, .gpu, .cmd (the mesh) and .tri (what the source model draws, from the
// slow decoder in prep/core/src/conv/j3d/testkit.rs). test_model.py makes the files.

#include "gxb/mesh.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

typedef std::vector<uint8_t> Bytes;

static Bytes load(const std::string& path) {
    Bytes b;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) {
        printf("can't open %s\n", path.c_str());
        exit(1);
    }
    uint8_t part[65536];
    for (size_t n; (n = fread(part, 1, sizeof part, f)) != 0;) b.insert(b.end(), part, part + n);
    fclose(f);
    return b;
}

template <class T> static T get(const uint8_t* p) {
    T v;
    memcpy(&v, p, sizeof v);
    return v;
}

// In the order of the .tri file.
struct Corner {
    uint32_t matrix;
    float pos[3], nrm[3][3], tex[8][2];
    uint8_t col[2][4];
};
static_assert(sizeof(Corner) == 4 + 12 + 36 + 64 + 8, "Corner has no gaps");

static int bits(uint32_t word, unsigned shift, unsigned count) {
    int v = int(word >> shift & ((1u << count) - 1));
    return v >= 1 << (count - 1) ? v - (1 << count) : v;
}

static Corner fetch(const GxbMesh* m, const GxbMeshShape* s, const GxbMeshBatch* b, const uint8_t* gpu, unsigned index) {
    const GxbMeshLayout* l = &gxb_mesh_layouts(m)[s->layout];
    const uint8_t* v = gpu + s->vtx_off + index * l->stride;
    Corner c;
    memset(&c, 0, sizeof c);
    unsigned row = 0;
    for (unsigned slot = 0; slot < 16; slot++) {
        if (!(l->attr_mask >> slot & 1)) continue;
        const uint8_t* p = v + l->offset[slot];
        const unsigned format = l->nv_format[slot];
        if (slot == 0) {
            for (int i = 0; i < 3; i++)
                c.pos[i] = format == GXB_NV_S16X4 ? std::ldexp(float(get<int16_t>(p + i * 2)), -int(l->pos_frac))
                                                  : get<float>(p + i * 4);
            if (format == GXB_NV_S16X4) row = get<uint16_t>(p + 6);
            if (format == GXB_NV_F32X4) row = unsigned(get<float>(p + 12));
        } else if (slot == 2 || slot == 5 || slot == 6) {
            float* n = c.nrm[slot == 2 ? 0 : slot - 4];
            const uint32_t w = get<uint32_t>(p);
            for (int i = 0; i < 3; i++)
                n[i] = format == GXB_NV_CMP ? bits(w, i * 11, i == 2 ? 10 : 11) / (i == 2 ? 511.0f : 1023.0f)
                                             : get<float>(p + i * 4);
        } else if (slot == 3 || slot == 4) {
            memcpy(c.col[slot - 3], p, 4);
        } else {
            const unsigned n = slot == 8 ? 7 : slot - 9;
            for (int i = 0; i < 2; i++)
                c.tex[n][i] = format == GXB_NV_S16X2 ? std::ldexp(float(get<int16_t>(p + i * 2)), -int(l->tex_frac[n]))
                                                      : get<float>(p + i * 4);
        }
    }
    c.matrix = gxb_mesh_palette(m)[b->palette_first + row / 3];
    return c;
}

static bool same_place(const Corner& a, const Corner& b) {
    return a.matrix == b.matrix && !memcmp(a.pos, b.pos, sizeof a.pos);
}

static bool close(const Corner& want, const Corner& got) {
    if (want.matrix != got.matrix || memcmp(want.col, got.col, sizeof want.col)) return false;
    for (int i = 0; i < 3; i++)
        if (want.pos[i] != got.pos[i]) return false;
    for (int n = 0; n < 3; n++) {
        const float *a = want.nrm[n], *b = got.nrm[n];
        if (!memcmp(a, b, 12)) continue;
        // Packed ones are stored with length 1.
        const double length = std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2]);
        for (int i = 0; i < 3; i++)
            if (std::fabs((length > 0 ? a[i] / length : 0) - b[i]) > 0.00105) return false;
    }
    for (int n = 0; n < 8; n++)
        for (int i = 0; i < 2; i++)
            if (std::fabs(want.tex[n][i] - got.tex[n][i]) > 1.0f / 8192) return false;
    return true;
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string base = argv[1];
    const Bytes cpu = load(base + ".cpu"), gpu = load(base + ".gpu"), cmd = load(base + ".cmd"), tri = load(base + ".tri");

    GxbMeshError e = gxb_mesh_validate(cpu.data(), uint32_t(cpu.size()), uint32_t(gpu.size()), uint32_t(cmd.size()));
    if (e != GXB_MESH_OK) {
        printf("gxb_mesh_validate: error %d\n", int(e));
        return 1;
    }
    const GxbMesh* m = reinterpret_cast<const GxbMesh*>(cpu.data());
    e = gxb_mesh_validate_deep(m, gpu.data(), cmd.data());
    if (e != GXB_MESH_OK) {
        printf("gxb_mesh_validate_deep: error %d\n", int(e));
        return 1;
    }

    size_t at = 0, total = 0;
    for (unsigned n = 0; n < m->shape_count; n++) {
        const GxbMeshShape* s = &gxb_mesh_shapes(m)[n];
        std::vector<Corner> got;
        for (unsigned i = 0; i < s->batch_count; i++) {
            const GxbMeshBatch* b = &gxb_mesh_batches(m)[s->first_batch + i];
            // The deep check has been over the command words, so only the indices are of interest.
            std::vector<unsigned> index;
            const uint8_t* w = cmd.data() + b->cmd_off + 8;
            while (index.size() < b->index_count) {
                const uint32_t head = get<uint32_t>(w);
                w += 4;
                const unsigned words = head >> 18 & 0x7FF;
                for (unsigned k = 0; k < words; k++, w += 4) {
                    index.push_back(get<uint16_t>(w));
                    if ((head & 0x1FFC) == 0x1800) index.push_back(get<uint16_t>(w + 2));
                }
            }
            const bool strip = b->prim == GXB_PRIM_TRIANGLE_STRIP;
            for (size_t k = 0; k + 2 < index.size(); k += strip ? 1 : 3) {
                const unsigned turned = strip && k % 2;
                const Corner a = fetch(m, s, b, gpu.data(), index[k + turned]);
                const Corner c = fetch(m, s, b, gpu.data(), index[k + 1 - turned]);
                const Corner d = fetch(m, s, b, gpu.data(), index[k + 2]);
                if (same_place(a, c) || same_place(c, d) || same_place(a, d)) continue;
                got.push_back(a);
                got.push_back(c);
                got.push_back(d);
            }
        }
        if (at + 4 > tri.size()) return printf("the .tri file is short\n"), 1;
        const size_t want = get<uint32_t>(&tri[at]);
        at += 4;
        if (want * 3 != got.size()) {
            printf("shape %u: %zu triangles, not %zu\n", n, got.size() / 3, want);
            return 1;
        }
        if (at + got.size() * sizeof(Corner) > tri.size()) return printf("the .tri file is short\n"), 1;
        for (size_t k = 0; k < got.size(); k++, at += sizeof(Corner)) {
            if (!close(get<Corner>(&tri[at]), got[k])) {
                printf("shape %u: triangle %zu, corner %zu differs\n", n, k / 3, k % 3);
                return 1;
            }
        }
        total += want;
    }
    if (at != tri.size()) return printf("the mesh has too few shapes\n"), 1;
    printf("%zu triangles\n", total);
    return 0;
}

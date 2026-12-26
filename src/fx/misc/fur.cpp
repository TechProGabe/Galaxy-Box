// SPDX-License-Identifier: GPL-3.0-or-later
//
// Fur: the way each vertex goes from shell to shell, and how many shells a picture can pay for. See gxb/misc.h.
//
// The rules are CShader's. A source position goes along the normal of the last vertex that uses it, by the length that the map has at
// that vertex's texture coordinate. Where the map is 0 it goes one unit inwards instead, which hides it under the skin. Where a shape
// without fur uses the same position, it stays. Everything goes by position and not by vertex, or the shells would tear at seams.
#include <math.h>
#include <string.h>

#include "gxb/mem.h"
#include "gxb/misc.h"
#include "sdk/gx/backend.h"

namespace {

using uint = unsigned;
enum : uint16_t { kStays = 0xFFFF };
struct Way {
    int16_t x, y, z, in;               // over 32767, times the shell's length; `in`: times 1
};
struct Pair {
    uint16_t position, vertex;
};

float finite(float v) { return v - v == 0 ? v : 0; }

// What the CPU needs of a shape's vertices
struct Reader {
    const uint8_t* vertex;
    const GxbMeshLayout* layout;
    bool whole;                        // has a normal and a coordinate, without which there is no fur
    bool s16;                          // the source's coordinates were whole numbers, which CShader treats differently
    Reader(const GxbMesh* mesh, const GxbMeshShape& s) : vertex(static_cast<const uint8_t*>(gxb_gpu_cached(mesh->rt_gpu_base + s.vtx_off))),
                                                         layout(&gxb_mesh_layouts(mesh)[s.layout]) {
        whole = layout->attr_mask >> GXB_SLOT_NRM & 1 && layout->attr_mask >> GXB_SLOT_TEX(0) & 1;
        // The converter makes whole numbers of floats too, with 12 binary places or more. Models have 8 or so
        s16 = layout->nv_format[GXB_SLOT_TEX(0)] == GXB_NV_S16X2 && layout->tex_frac[0] < 12;
    }
    const uint8_t* at(uint i, uint slot) const { return vertex + i * layout->stride + layout->offset[slot]; }
    void normal(uint i, float n[3]) const {
        if (layout->nv_format[GXB_SLOT_NRM] == GXB_NV_CMP) {
            int32_t v;
            memcpy(&v, at(i, GXB_SLOT_NRM), 4);
            n[0] = static_cast<float>(static_cast<int32_t>(static_cast<uint32_t>(v) << 21) >> 21) / 1023.0f;
            n[1] = static_cast<float>(static_cast<int32_t>(static_cast<uint32_t>(v) << 10) >> 21) / 1023.0f;
            n[2] = static_cast<float>(v >> 22) / 511.0f;
        } else {
            memcpy(n, at(i, GXB_SLOT_NRM), 12);
        }
        const float length = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        for (int k = 0; k < 3; k++) n[k] = length > 0 ? finite(n[k] / length) : 0;
    }
    void coordinate(uint i, float t[2]) const {
        if (layout->nv_format[GXB_SLOT_TEX(0)] == GXB_NV_S16X2) {
            int16_t v[2];
            memcpy(v, at(i, GXB_SLOT_TEX(0)), 4);
            for (int k = 0; k < 2; k++) t[k] = ldexpf(v[k], -layout->tex_frac[0]);
        } else {
            memcpy(t, at(i, GXB_SLOT_TEX(0)), 8);
            for (int k = 0; k < 2; k++) t[k] = finite(t[k]);
        }
    }
};

bool before(const Pair& a, const Pair& b) { return a.position != b.position ? a.position < b.position : a.vertex < b.vertex; }

// A heap sort: in place, and as quick on a mesh that is in order already
void sort(Pair* p, uint n) {
    const auto sink = [p](uint at, uint end) {
        const Pair moved = p[at];
        for (uint next; (next = at * 2 + 1) < end; at = next) {
            if (next + 1 < end && before(p[next], p[next + 1])) next++;
            if (!before(moved, p[next])) break;
            p[at] = p[next];
        }
        p[at] = moved;
    };
    for (uint i = n / 2; i--;) sink(i, n);
    for (uint end = n; end-- > 1;) {
        const Pair last = p[end];
        p[end] = p[0], p[0] = last;
        sink(0, end);
    }
}

// Which vertex speaks for a position, sorted by position
struct Table {
    Pair* pair;
    uint count;
    Pair* find(uint16_t position) const {
        uint low = 0;
        for (uint high = count; low < high;) {
            const uint middle = (low + high) / 2;
            if (pair[middle].position < position) low = middle + 1;
            else high = middle;
        }
        Pair* const p = pair + low;
        return p != pair + count && p->position == position ? p : nullptr;
    }
};

uint texel(uint size, float at, uint wrap) {
    if (at > 1) at = wrap == 0 ? 1 : at - (ceilf(at) - 1);      // CShader doesn't turn a mirrored one around either
    if (at < 0) at -= floorf(at);
    return static_cast<uint>(static_cast<float>(size - 1) * at);
}
float hair(const GxbFurMap& m, float u, float v) {
    if (!m.texels) return 1;
    const uint x = texel(m.width, u, m.wrap_s), y = texel(m.height, v, m.wrap_t);
    return static_cast<float>(m.texels[x % 8 + y % 4 * 8 + (x / 8 + m.width / 8u * (y / 4)) * 32]) / 255.0f;
}

struct {
    float pixels;                      // that are left for this picture
    int wanted, drawn;
    float bright, hides, skin;         // of the shells mixed so far: the first times what they hide, and what is seen through them
} now;

// Shell pixels in a picture, all fur together. Each moves about 16 bytes (tests/misc, cost), so this many take 5 ms at half the speed the
// memory could have, out of the 28 there are for a picture.
constexpr float kPixels = 1000000;
constexpr float kPicture = 640 * 456;
enum { kFew = 2, kMost = 16 };

}  // namespace

extern "C" unsigned gxb_fur_bytes(const GxbMesh* mesh, unsigned shape) {
    const GxbMeshShape& s = gxb_mesh_shapes(mesh)[shape];
    return mesh->src_pos_off && s.vertex_count < kStays ? s.vertex_count * static_cast<uint>(sizeof(Way)) : 0;
}

extern "C" void gxb_fur_make(void* stream, const GxbMesh* mesh, unsigned shape, const GxbFurMap* map, int (*bald)(const void* names, unsigned shape), const void* names) {
    const GxbMeshShape& s = gxb_mesh_shapes(mesh)[shape];
    const uint16_t* const position = gxb_mesh_src_pos(mesh, &s);
    const uint n = s.vertex_count;
    const Reader read(mesh, s);
    Way* const out = static_cast<Way*>(stream);
    if (!read.whole) {
        memset(out, 0, n * sizeof(Way));
        gxb_mem_cpu_wrote(out, n * sizeof(Way));
        return;
    }

    // The table lies in the back half of what will be the stream, so that this needs no memory of its own
    Table table = {reinterpret_cast<Pair*>(out) + n, 0};
    for (uint i = 0; i < n; i++) table.pair[i] = {position[i], static_cast<uint16_t>(i)};
    sort(table.pair, n);
    for (uint i = 0; i < n; i++)
        if (i + 1 == n || table.pair[i + 1].position != table.pair[i].position) table.pair[table.count++] = table.pair[i];
    for (uint k = 0; k < mesh->shape_count; k++) {
        const GxbMeshShape& other = gxb_mesh_shapes(mesh)[k];
        if (k == shape || !bald(names, k)) continue;
        const uint16_t* const touched = gxb_mesh_src_pos(mesh, &other);
        for (uint i = 0; i < other.vertex_count; i++)
            if (Pair* const p = table.find(touched[i])) p->vertex = kStays;
    }

    // Whole numbers are spread over the map by as many of its repeats as the shape uses
    float span[2] = {1, 1};
    if (read.s16) {
        float low[2] = {0, 0}, high[2] = {0, 0};
        for (uint i = 0; i < table.count; i++) {
            const Pair& p = table.pair[i];
            if (p.vertex == kStays) continue;
            float t[2];
            read.coordinate(p.vertex, t);
            for (int k = 0; k < 2; k++) low[k] = fminf(low[k], t[k]), high[k] = fmaxf(high[k], t[k]);
        }
        for (int k = 0; k < 2; k++) span[k] = fmaxf(floorf(0.45f + high[k] - low[k]), 1);
    }

    // First which vertex, into the front, then from the last to the first what becomes of it: nothing is overwritten that is still read
    uint16_t* const chosen = reinterpret_cast<uint16_t*>(out);
    for (uint i = 0; i < n; i++) chosen[i] = table.find(position[i])->vertex;
    for (uint i = n; i--;) {
        const uint v = chosen[i];
        Way w = {0, 0, 0, 0};
        if (v != kStays) {
            float way[3], t[2];
            read.normal(v, way), read.coordinate(v, t);
            for (int k = 0; read.s16 && k < 2; k++) {
                t[k] /= span[k];
                if (t[k] < 0) t[k] += 1;
            }
            const float length = hair(*map, t[0], t[1]), by = (length == 0 ? -1 : length) * 32767;
            w = {static_cast<int16_t>(lrintf(way[0] * by)), static_cast<int16_t>(lrintf(way[1] * by)), static_cast<int16_t>(lrintf(way[2] * by)),
                 static_cast<int16_t>(length == 0)};
        }
        out[i] = w;
    }
    gxb_mem_cpu_wrote(out, n * sizeof(Way));
}

extern "C" void gxb_fur_begin(void) { now.pixels = kPixels; }

extern "C" int gxb_fur_layers(int wanted, float radius, float length, float distance, float focal) {
    // How much of the picture it can cover at most, and how long a hair is on it, at its nearest
    const float near = fmaxf(distance - radius, 10), across = distance > radius ? 2 * radius * focal / near : 640;
    const float covers = fminf(fminf(across, 640) * fminf(across, 456) * 0.785f, kPicture), hair = length * focal / near;
    // More than one shell a pixel can't be told apart
    float layers = fminf(static_cast<float>(wanted < kMost ? wanted : kMost), ceilf(hair) + 1);
    if (covers > 0) layers = fminf(layers, floorf(now.pixels / covers));
    const int most = wanted < kFew ? wanted : kFew;
    const int n = layers > static_cast<float>(most) ? static_cast<int>(layers) : most;
    now.pixels = fmaxf(now.pixels - covers * static_cast<float>(n), 0);
    now.wanted = wanted, now.drawn = n;
    return n;
}

extern "C" int gxb_fur_first(int n) { return n * now.wanted / now.drawn; }
extern "C" int gxb_fur_last(int n) { return (n + 1) * now.wanted / now.drawn - 1; }

extern "C" void gxb_fur_mix(int first, float bright, float hides, float skin, unsigned char mixed[3]) {
    const auto byte = [](float v) { return static_cast<unsigned char>(v < 0 ? 0 : v > 255 ? 255 : v); };
    if (first) {
        now.bright = bright, now.hides = hides, now.skin = skin;
    } else {
        // The hair's texture says between 0 and 1 how much of `hides` counts, about this much where there is hair. There and where there
        // is none, two shells together hide what they hid one after the other. The upper one's color is mostly what is seen.
        constexpr float kHair = 0.4f;
        const float below = (now.skin + now.hides * kHair) / 255, above = (skin + hides * kHair) / 255;
        const float both = 1 - (1 - fminf(below, 1)) * (1 - fminf(above, 1));
        if (both > 0) now.bright = (now.bright * fminf(below, 1) * (1 - fminf(above, 1)) + bright * fminf(above, 1)) / both;
        now.skin = 255 - (255 - now.skin) * (255 - skin) / 255;
        now.hides = (both * 255 - now.skin) / kHair;
    }
    mixed[0] = byte(now.bright), mixed[1] = byte(now.hides), mixed[2] = byte(now.skin);
}

extern "C" void gxb_fur_shell(const void* stream, float length) { gxb::gx::gx_set_shell(stream ? gxb_gpu_address(stream) : 0, length); }

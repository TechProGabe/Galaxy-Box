// SPDX-License-Identifier: GPL-3.0-or-later
//
// Draws the particles of an emitter: JPAResource::drawP and drawC without a matrix, a color and a display list for each one.
//
// The Wii gave its chip a matrix and one to three registers per particle, then a list with four small corners. Here the CPU works
// the corners out and writes them into the ring with the particle's color, so that a whole emitter is one draw, and emitters in a row
// with the same state are too. Everything is in the camera's space and GX_PNMTX0 stays the identity: a matrix per emitter would
// keep those apart. docs/renderer.md, "Particles", has the counts and why this isn't a vertex program.
//
// The formulas are those of Petari's JPABaseShape.cpp and Game/System/Overwrite.cpp, whose versions of the functions the game
// uses. What was `C0` in the TEV (the particle's first color) is the vertex color, `C1` stays a register where it can.
#include "sdk/gx/hw.h"  // first: its integer types have to come before Petari's

#include "gxb/texture.h"

#include <JSystem/JMath/JMATrigonometric.hpp>
#include <JSystem/JParticle/JPABaseShape.hpp>
#include <JSystem/JParticle/JPAChildShape.hpp>
#include <JSystem/JParticle/JPAEmitter.hpp>
#include <JSystem/JParticle/JPAEmitterManager.hpp>
#include <JSystem/JParticle/JPAExTexShape.hpp>
#include <JSystem/JParticle/JPAExtraShape.hpp>
#include <JSystem/JParticle/JPAParticle.hpp>
#include <JSystem/JParticle/JPAResource.hpp>
#include <JSystem/JParticle/JPAResourceManager.hpp>

namespace {
using gxb::gx::RingSpan;
using gxb::gx::Source;
using Node = JPANode<JPABaseParticle>;
using Particle = JPABaseParticle;
using Vector = JGeometry::TVec3<f32>;

// --- four floats at once: SSE on the console, which has no integers in its registers. The fourth is 0 in places and directions ---
typedef float V4 __attribute__((vector_size(16)));
typedef int32_t Bits4 __attribute__((vector_size(16)));
typedef float V2 __attribute__((vector_size(8), aligned(4), may_alias));

inline V4 xyz(const Vector& v) { return V4{v.x, v.y, v.z, 0}; }
inline void keep(Vector& to, V4 v) { to.x = v[0], to.y = v[1], to.z = v[2]; }
inline V4 cross(V4 a, V4 b) {
    const V4 r = a * __builtin_shufflevector(b, b, 1, 2, 0, 3) - __builtin_shufflevector(a, a, 1, 2, 0, 3) * b;
    return __builtin_shufflevector(r, r, 1, 2, 0, 3);
}
inline V4 unit(V4 v) {
    const V4 s = v * v;
    return v * (1.0f / __builtin_sqrtf(s[0] + s[1] + s[2]));
}
// MR::isNearZero: a small cube, not a ball, and what isn't a number is in it
inline bool small(float v) { return !(v > 0.001f || v < -0.001f); }
inline bool small(V4 v) { return small(v[0]) && small(v[1]) && small(v[2]); }
// A color in the fourth lane. Only moved and ORed: as a float it may be anything, and arithmetic would change it
inline V4 fourth(uint32_t color) {
    float f;
    memcpy(&f, &color, 4);
    const V4 v = {f, 0, 0, 0};
    return __builtin_shufflevector(v, v, 1, 1, 1, 0);
}
inline V4 with(V4 place, V4 color) { return (V4)((Bits4)place | (Bits4)color); }

struct Axes {  // the columns of a matrix
    V4 x, y, z;
    V4 turn(V4 v) const { return x * v[0] + y * v[1] + z * v[2]; }
};

// --- colors, as four bytes in a word: red is the lowest ---
inline uint32_t word(const GXColor& c) {
    uint32_t v;
    memcpy(&v, &c, 4);
    return v;
}
// COLOR_MULTI on all four
inline uint32_t times(uint32_t c, uint32_t by) {
    if (by == 0xFFFFFFFF) return c;
    return (c & 255) * ((by & 255) + 1) >> 8 | ((c >> 8 & 255) * ((by >> 8 & 255) + 1) & 0xFF00) |
           ((c >> 16 & 255) * ((by >> 16 & 255) + 1) << 8 & 0xFF0000) | ((c >> 24) * ((by >> 24) + 1) << 16 & 0xFF000000);
}
inline uint32_t faded(uint32_t c, uint32_t alpha) { return (c & 0xFFFFFF) | ((c >> 24) * (alpha + 1) << 16 & 0xFF000000); }

// What the two TEV registers would hold. Ropes read them, though nobody sets them for a rope whose particles have colors of their
// own: it gets those of the particle before it, as on the Wii.
uint32_t c0, c1;

enum Shape : uint8_t { kPoint, kLine, kFlat, kDirection, kRope, kCrossRope, kRotation, kDirected, kUpright, kNothing };
enum Corner : uint8_t { kColor1 = 1, kRawUv = 2 };  // what a vertex has besides place, color and uv
enum : uint32_t { kMost = 256, kRopeMost = 512 };    // particles in one piece of the ring: at most 24 KB

struct Job {
    JPAEmitterWorkData* work;
    JPABaseEmitter* emitter;
    JPAResource* res;
    JPABaseShape* base;
    Shape shape;
    bool turned, crossed, flat;       // flat: the quad lies in the XZ plane
    bool backwards;                   // from the oldest to the newest
    bool own_c0, faded_c0, own_c1;    // the particle's color; the emitter's with the particle's alpha
    bool second_c1;                   // C1 differs between particles and is used: a color of the vertex
    bool frames, any_order;           // a texture for each particle; in an order that doesn't matter
    bool one_texture;                 // besides that one there is none
    bool moves;                       // the texture moves with the particle's age
    uint8_t extra, stride;
    uint32_t global0, global1;
    uint32_t emitter0;                // the emitter's own first color, for faded_c0
    float left, top;                  // of the quad, in its own units: it is 50 wide and high
    float uv[8];                      // of its corners, before the texture moves
    Axes eye;
    V4 eye_at;
};

// --- draws ---

void describe(const Job& j, const RingSpan& span, Source* s) {
    static uint8_t format[16], offset[16];
    __builtin_memset(format, GXB_NV_OFF, sizeof format);
    format[GXB_SLOT_POS] = GXB_NV_F32X3, offset[GXB_SLOT_POS] = 0;
    format[GXB_SLOT_COL0] = GXB_NV_RGBA8, offset[GXB_SLOT_COL0] = 12;
    format[GXB_SLOT_TEX(0)] = GXB_NV_F32X2, offset[GXB_SLOT_TEX(0)] = 16;
    s->attrs = GXB_GX_POS | GXB_GX_CLR(0) | GXB_GX_TEX(0);
    if (j.extra & kRawUv) format[GXB_SLOT_TEX(1)] = GXB_NV_F32X2, offset[GXB_SLOT_TEX(1)] = 24, s->attrs |= GXB_GX_TEX(1);
    if (j.extra & kColor1) format[GXB_SLOT_COL1] = GXB_NV_RGBA8, offset[GXB_SLOT_COL1] = j.stride - 4, s->attrs |= GXB_GX_CLR(1);
    s->format = format, s->offset = offset;
    s->stride = j.stride;
    s->gpu = span.gpu;
    s->slots = 1;
}
void push(const Job& j, RingSpan span, uint32_t first, uint32_t vertices, uint8_t prim) {
    if (!vertices) return;
    span.gpu += first * j.stride;
    Source s = {};
    describe(j, span, &s);
    s.prim = prim, s.count = vertices;
    gxb::gx::sdk_flush();
    gxb::gx::draw(s);
}
// A particle that wasn't moved yet has no texture
inline uint8_t frame_of(const Job& j, const Particle& p) { return p.mTexAnmIdx < j.res->mTDB1Num ? p.mTexAnmIdx : 0; }
void load(const Job& j, uint8_t frame) {
    j.work->mpResMgr->load(j.res->getTexIdx(frame), GX_TEXMAP0);
}
// The address of a frame's pixels, if nothing else about its texture differs from `like`: then one method changes the frame. Else 0
uint32_t address_of(const Job& j, uint8_t frame, uint8_t like) {
    const auto image = [&](uint8_t f) { return j.work->mpResMgr->mpTexArr[j.res->getTexIdx(f)]->getJUTTexture()->getTexInfo(); };
    const auto record = [](const ResTIMG* t) {
        return reinterpret_cast<const GxbTexture*>(reinterpret_cast<const u8*>(t) + (t->mImageDataOffset ? t->mImageDataOffset : sizeof(ResTIMG)));
    };
    const ResTIMG *const a = image(frame), *const b = image(like);
    const GxbTexture *const x = record(a), *const y = record(b);
    if (x->magic != GXB_TEX_MAGIC || memcmp(a, b, offsetof(ResTIMG, mImageDataOffset)) || memcmp(x, y, offsetof(GxbTexture, pixel_offset)) ||
        memcmp(&x->src_width, &y->src_width, offsetof(GxbTexture, height) + sizeof x->height - offsetof(GxbTexture, src_width)))
        return 0;
    return x->rt_gpu_address;
}

// Quads that each have a texture, frame[] for one. In their order, or by texture if it doesn't matter (sums don't care).
// The GX layer looks at everything again when a texture changes, some 3,000 instructions. The pictures of a flipbook differ only
// in where they are, and with one texture that is unit 0: then the whole piece is one draw with an address here and there in its
// words. The first one comes back at the end, because the layer remembers that it is set.
void push_frames(const Job& j, const RingSpan& span, uint8_t* frame, uint32_t quads) {
    if (!quads) return;
    const uint8_t first = frame[0];
    uint32_t address[256];
    __builtin_memset(address, 0, j.res->mTDB1Num * 4u);
    bool alike = j.one_texture, one = true;
    for (uint32_t i = 0; i < quads; i++) {
        const uint8_t f = frame[i];
        one &= f == first;
        if (alike && !address[f]) address[f] = address_of(j, f, first), alike = address[f];
    }
    load(j, first);
    if (one) return push(j, span, 0, quads * 4, GX_QUADS);  // may join other emitters

    uint32_t words[512], n = 0, now = address[first];
    const auto flush = [&] {
        if (alike && now != address[first]) words[n++] = 1u << 18 | 0x1B00, words[n++] = now = address[first];
        Source s = {};
        describe(j, span, &s);
        s.words = words, s.nwords = n;
        gxb::gx::sdk_flush();
        gxb::gx::draw(s);
        n = 0;
    };
    // NV097_SET_TEXTURE_OFFSET, _SET_BEGIN_END quads, _DRAW_ARRAYS for each run, _SET_BEGIN_END end. docs/renderer.md, "Vertices"
    uint32_t arrays = 0;
    const auto begin = [&](uint8_t f) {
        if (!alike) load(j, f);
        else if (address[f] != now) words[n++] = 1u << 18 | 0x1B00, words[n++] = now = address[f];
        words[n++] = 1u << 18 | 0x17FC, words[n++] = 8;
        arrays = n++;
    };
    const auto end = [&] {
        words[arrays] = 0x40000000u | (n - arrays - 1) << 18 | 0x1810;
        words[n++] = 1u << 18 | 0x17FC, words[n++] = 0;
        if (!alike || n > 512 - 24) flush();
    };
    const auto run = [&](uint32_t from) {  // of one texture, from there on
        const uint8_t f = frame[from];
        uint32_t to = from + 1;
        while (to < quads && frame[to] == f) to++;
        for (uint32_t at = from; at < to; at += 64) words[n++] = ((to - at < 64 ? to - at : 64) * 4 - 1) << 24 | at * 4;
        return to;
    };
    if (!j.any_order) {
        for (uint32_t i = 0; i < quads;) begin(frame[i]), i = run(i), end();
    } else {
        uint32_t seen[8] = {};
        for (uint32_t i = 0; i < quads; i++) {
            const uint8_t f = frame[i];
            if (seen[f >> 5] >> (f & 31) & 1) continue;
            seen[f >> 5] |= 1u << (f & 31);
            begin(f);
            for (uint32_t k = i; k < quads;) {
                if (frame[k] != f) {
                    k++;
                    continue;
                }
                k = run(k);
                if (n > 512 - 24) end(), begin(f);
            }
            end();
        }
    }
    if (n) flush();
}

// --- textures that move ---

struct Move {
    float ss, st, s, ts, tt, t;
};
// JPALoadCalcTexCrdMtxAnm
Move moved(const JPABaseShape* b, float age) {
    const float ps = 0.5f * (1.0f + b->getTilingS()), pt = 0.5f * (1.0f + b->getTilingT());
    const float x = ps + age * b->getIncTransX() + b->getInitTransX(), y = pt + age * b->getIncTransY() + b->getInitTransY();
    const float sx = age * b->getIncScaleX() + b->getInitScaleX(), sy = age * b->getIncScaleY() + b->getInitScaleY();
    const s16 angle = static_cast<s16>(static_cast<s32>(age * b->getIncRot() + b->getInitRot()));
    const float sn = JMASSin(angle), cs = JMASCos(angle);
    return {sx * cs, -sx * sn, ps + sx * (sn * y - cs * x), sy * sn, sy * cs, pt - sy * (sn * x + cs * y)};
}
void corners(const Move& m, const float* raw, float* uv) {
    const float s = raw[4], t = raw[5];
    uv[0] = m.s, uv[1] = m.t;
    uv[2] = m.s + m.ss * s, uv[3] = m.t + m.ts * s;
    uv[4] = uv[2] + m.st * t, uv[5] = uv[3] + m.tt * t;
    uv[6] = m.s + m.st * t, uv[7] = m.t + m.tt * t;
}

// --- vertices ---

inline uint8_t* corner(uint8_t* to, V4 at, const float* uv) {
    *reinterpret_cast<V2*>(to) = __builtin_shufflevector(at, at, 0, 1);
    *reinterpret_cast<V2*>(to + 8) = __builtin_shufflevector(at, at, 2, 3);
    *reinterpret_cast<V2*>(to + 16) = *reinterpret_cast<const V2*>(uv);
    return to + 24;
}
inline uint8_t* more(uint8_t* to, uint8_t extra, const float* raw, uint32_t second) {
    if (extra & kRawUv) *reinterpret_cast<V2*>(to) = *reinterpret_cast<const V2*>(raw), to += 8;
    if (extra & kColor1) memcpy(to, &second, 4), to += 4;
    return to;
}
// u and v: what the quad's own x and y axes are, seen by the camera
inline uint8_t* quad(uint8_t* to, const Job& j, V4 middle, V4 u, V4 v, V4 color, uint32_t second, const float* uv) {
    const V4 a = middle + u * j.left + v * j.top, e = u * 50.0f, f = v * -50.0f, b = a + e;
    if (__builtin_expect(!j.extra, 1)) {
        to = corner(to, with(a, color), uv);
        to = corner(to, with(b, color), uv + 2);
        to = corner(to, with(b + f, color), uv + 4);
        return corner(to, with(a + f, color), uv + 6);
    }
    const V4 at[4] = {a, b, b + f, a + f};
    for (int i = 0; i < 4; i++) to = more(corner(to, with(at[i], color), uv + i * 2), j.extra, j.uv + i * 2, second);
    return to;
}

// --- where a particle points ---

// p_direction. False: nowhere
inline V4 direction(const Job& j, const Node* node) {
    const Particle& p = node->mData;
    switch (j.work->mDirType) {
    case 0: return xyz(p.mVelocity);
    case 1: return xyz(p.mLocalPosition);
    case 2: return -xyz(p.mLocalPosition);
    case 3: return xyz(j.work->mGlobalEmtrDir);
    default: break;
    }
    if (node->mpPrev) return xyz(node->mpPrev->mData.mPosition) - xyz(p.mPosition);
    Vector from;
    j.emitter->calcEmitterGlobalPosition(&from);
    return xyz(from) - xyz(p.mPosition);
}
// p_rot's matrices, as columns
inline Axes turned(uint32_t type, float s, float c) {
    switch (type) {
    case 1: return {{1, 0, 0, 0}, {0, c, s, 0}, {0, -s, c, 0}};
    case 2: return {{c, s, 0, 0}, {-s, c, 0, 0}, {0, 0, 1, 0}};
    case 3: {
        const float third = 0.333333f * (1.0f - c), more = 0.57735f * s, a = third + c, m = third - more, p = third + more;
        return {{a, p, m, 0}, {m, a, p, 0}, {p, m, a, 0}};
    }
    default: return {{c, 0, s, 0}, {0, 1, 0, 0}, {-s, 0, c, 0}};
    }
}

inline uint32_t color0(const Job& j, const Particle& p) {
    if (j.own_c0) return faded(times(word(p.mPrmClr), j.global0), p.mPrmColorAlphaAnm);
    return j.faded_c0 ? faded(j.emitter0, p.mPrmColorAlphaAnm) : c0;
}
inline uint32_t color1(const Job& j, const Particle& p) { return times(word(p.mEnvClr), j.global1 | 0xFF000000); }

// How far a pixel is, sideways and up, at distance 1 from the camera; and the nearest that is drawn
struct Pixel {
    float x, y, near;
    bool ortho;
    float w(V4 at) const { return ortho ? 1.0f : -at[2]; }
};
Pixel pixel() {
    using gxb::gx::as_float;
    const uint32_t* const x = gxb::gx::hw.xf;
    const float width = as_float(x[0x1A]) * as_float(x[0x20]), height = as_float(x[0x1B]) * as_float(x[0x22]);
    Pixel p;
    p.ortho = x[0x26];
    p.x = width != 0 ? 1.0f / __builtin_fabsf(width) : 0, p.y = height != 0 ? 1.0f / __builtin_fabsf(height) : 0;
    const float a = as_float(x[0x24]), b = as_float(x[0x25]);
    p.near = p.ortho || a == 1.0f ? 0 : b / (a - 1.0f);
    if (!(p.near > 1e-3f)) p.near = 1e-3f;
    return p;
}
// GXSetPointSize and GXSetLineWidth take sixths of a pixel, in a byte
inline float size_of(float size) { return static_cast<float>(static_cast<u8>(static_cast<s32>(size))) * (1.0f / 6.0f); }

// A line as GX draws it: `wide` pixels sideways if it is steep, up and down if it isn't. NULL: behind the camera
uint8_t* line(uint8_t* to, const Job& j, const Pixel& pixel, V4 a, V4 b, float wide, V4 color, uint32_t second) {
    float wa = pixel.w(a), wb = pixel.w(b), ta = 0, tb = 1;
    if (wa < pixel.near && wb < pixel.near) return nullptr;
    if (wa < pixel.near) ta = (pixel.near - wa) / (wb - wa), a += (b - a) * ta, wa = pixel.near;
    else if (wb < pixel.near) tb = (pixel.near - wa) / (wb - wa), b = a + (b - a) * tb, wb = pixel.near;
    const float dx = __builtin_fabsf(a[0] * wb - b[0] * wa) * pixel.y, dy = __builtin_fabsf(a[1] * wb - b[1] * wa) * pixel.x;
    const V4 aside = dy > dx ? V4{pixel.x, 0, 0, 0} : V4{0, -pixel.y, 0, 0};
    const V4 far_a = aside * (wide * 0.5f * wa), far_b = aside * (wide * 0.5f * wb);
    const V4 at[4] = {a - far_a, a + far_a, b + far_b, b - far_b};
    const float uv[8] = {0, ta, 1, ta, 1, tb, 0, tb};
    for (int i = 0; i < 4; i++) to = more(corner(to, with(at[i], color), uv + i * 2), j.extra, uv + i * 2, second);
    return to;
}

inline const Node* first(const Job& j) { return j.backwards ? j.work->mpAlivePtcl->mpLast : j.work->mpAlivePtcl->mpFirst; }
inline const Node* last(const Job& j) { return j.backwards ? j.work->mpAlivePtcl->mpFirst : j.work->mpAlivePtcl->mpLast; }
inline const Node* after(const Job& j, const Node* n) { return j.backwards ? n->mpPrev : n->mpNext; }

// Everything but ropes
void draw_quads(const Job& j) {
    JPAEmitterWorkData* const work = j.work;
    const float wide = work->mGlobalPtclScl.x, high = work->mGlobalPtclScl.y;
    Pixel pixel = {};
    if (j.shape <= kLine) gxb::gx::sdk_flush(), pixel = ::pixel();
    // sideways, for shapes that turn to the camera but stay upright
    const float up_y = work->mYBBCamMtx[1][1], up_z = work->mYBBCamMtx[2][1];
    const V4 camera = {work->mPosCamMtx[2][0], work->mPosCamMtx[2][1], work->mPosCamMtx[2][2], 0};
    const bool sized = j.shape <= kLine && (work->mpEmtr->checkStatus(0x80) || (j.res->getEsp() && j.res->getEsp()->isEnableScaleAnm()));
    const uint32_t quads = j.crossed ? 2 : 1;
    float moving[8];
    int32_t age = -0x10000;

    const Node* node = first(j);
    for (uint32_t left = work->mpAlivePtcl->mNum; node && left;) {
        const uint32_t many = left < kMost ? left : kMost;
        left -= many;
        RingSpan span;
        if (!gxb::gx::ring_get(many * quads * 4 * j.stride, j.stride, &span)) return;
        uint8_t* to = span.cpu;
        uint32_t made = 0;
        uint8_t frame[kMost * 2];

        for (uint32_t i = 0; i < many && node; i++) {
            const Node* const me = node;
            node = after(j, node);
            __builtin_prefetch(node), __builtin_prefetch(reinterpret_cast<const char*>(node) + 0x68), __builtin_prefetch(reinterpret_cast<const char*>(node) + 0x88);
            Particle& p = const_cast<Particle&>(me->mData);
            if (p.mStatus & JPAPtclStts_Invisible) continue;

            const float sx = wide * p.mParticleScaleX, sy = high * p.mParticleScaleY;
            const V4 middle = j.eye.turn(xyz(p.mPosition)) + j.eye_at;
            if (!(middle[2] - middle[2] == 0)) continue;  // a force that divided by 0. The Wii drew nothing either
            const V4 color = fourth(color0(j, p));
            const uint32_t second = j.second_c1 ? color1(j, p) : 0;
            const float* uv = j.uv;
            if (j.moves) {
                if (p.mAge != age) age = p.mAge, corners(moved(j.base, static_cast<float>(age)), j.uv, moving);
                uv = moving;
            }

            float s = 0, c = 1;
            if (j.turned) s = JMASSin(p.mRotateAngle), c = JMASCos(p.mRotateAngle);
            V4 u, v, u2 = {};
            switch (j.shape) {
            case kFlat:
                u = V4{c * sx, s * sx, 0, 0}, v = V4{-s * sy, c * sy, 0, 0};
                break;
            case kUpright:
                u = V4{c * sx, s * sx * up_y, s * sx * up_z, 0}, v = V4{-s * sy, c * sy * up_y, c * sy * up_z, 0};
                break;
            case kDirected: {
                const V4 side = cross(direction(j, me), camera);
                if (small(side)) continue;
                const V4 d = j.eye.turn(unit(side));
                u = V4{d[0] * sx, d[1] * sx, 0, 0}, v = V4{-d[1] * sy, d[0] * sy, 0, 0};
                break;
            }
            case kRotation:
            case kDirection: {
                Axes a = j.eye;
                if (j.shape == kDirection) {
                    V4 d = direction(j, me);
                    if (small(d)) continue;
                    d = unit(d);
                    V4 side = cross(xyz(p.mBaseAxis), d);
                    if (small(side)) continue;
                    side = unit(side);
                    const V4 axis = cross(d, side);  // already 1 long
                    keep(p.mBaseAxis, axis);
                    a = {j.eye.turn(axis), j.eye.turn(d), j.eye.turn(side)};
                }
                if (j.turned) {
                    const Axes r = turned(work->mRotType, s, c);
                    a = {a.turn(r.x), a.turn(r.y), a.turn(r.z)};
                }
                u = a.x * sx, v = j.flat ? a.z * -sy : a.y * sy, u2 = a.z * sx;
                break;
            }
            case kPoint: {
                const float w = pixel.w(middle), size = size_of(sized ? p.mParticleScaleX * (25.0f * wide) : 25.0f * wide) * w * (1.0f / 50.0f);
                if (w < pixel.near || !(size > 0)) continue;
                u = V4{size * pixel.x, 0, 0, 0}, v = V4{0, size * pixel.y, 0, 0};
                break;
            }
            default: {
                const V4 way = xyz(p.mVelocity);
                const float size = size_of(sized ? p.mParticleScaleX * (25.0f * wide) : 25.0f * wide);
                const V4 squares = way * way;  // TVec3::setLength() gives up here, which left a line without a length
                if (squares[0] + squares[1] + squares[2] <= JGeometry::TUtil<f32>::epsilon()) continue;
                if (small(way) || !(size > 0)) continue;
                const V4 end = middle - j.eye.turn(unit(way) * (25.0f * sy));
                uint8_t* const next = line(to, j, pixel, middle, end, size, color, second);
                if (!next) continue;
                to = next, u = v = V4{};
                break;
            }
            }

            if (j.frames)
                for (uint32_t q = 0; q < quads; q++) frame[made + q] = frame_of(j, p);
            made += quads;
            if (j.shape == kLine) continue;
            to = quad(to, j, middle, u, v, color, second, uv);
            if (quads == 2) to = quad(to, j, middle, u2, v, color, second, uv);
        }
        if (j.frames) push_frames(j, span, frame, made);
        else push(j, span, 0, made * 4, GX_QUADS);
    }
}

// JPADrawStripe, and each half of JPADrawStripeX: a rope from particle to particle, by its half widths on both sides. Ropes that
// cross follow another rule where the rope runs along its own side.
void draw_rope(const Job& j, float left, float right, bool upright) {
    const uint32_t count = j.work->mpAlivePtcl->mNum;
    const V4 color = fourth(c0);
    float t = j.backwards ? 1.0f : 0.0f;
    const float step = (j.backwards ? -1.0f : 1.0f) / (static_cast<float>(count) - 1.0f);
    const Move move = j.moves ? moved(j.base, static_cast<float>(j.emitter->mTick)) : Move{1, 0, 0, 0, 1, 0};
    const Node* node = first(j);
    V4 before[2] = {};
    float before_t = 0;
    uint32_t made = 0;

    for (uint32_t done = 0; done < count && node;) {
        // a rope of several pieces: each starts with the last pair of the one before
        const uint32_t again = made ? 1 : 0, many = count - done < kRopeMost - 1 ? count - done : kRopeMost - 1;
        RingSpan span;
        if (!gxb::gx::ring_get((many + again) * 2 * j.stride, j.stride, &span)) return;
        uint8_t* to = span.cpu;
        const auto pair = [&](const V4* at, float along) {
            for (int side = 0; side < 2; side++) {
                const float raw[2] = {static_cast<float>(side), along};
                const float uv[2] = {move.ss * raw[0] + move.st * along + move.s, move.ts * raw[0] + move.tt * along + move.t};
                to = more(corner(to, with(at[side], color), uv), j.extra, raw, c1);
            }
        };
        if (again) pair(before, before_t);
        made = again;
        for (uint32_t i = 0; i < many && node; i++) {
            Particle& p = const_cast<Particle&>(node->mData);
            const V4 middle = j.eye.turn(xyz(p.mPosition)) + j.eye_at;
            const float here = t;
            t += step;
            if (!(middle[2] - middle[2] == 0)) {  // as in draw_quads()
                node = after(j, node);
                continue;
            }
            V4 d = direction(j, node);
            d = small(d) ? V4{0, 1, 0, 0} : unit(d);
            V4 side = cross(xyz(p.mBaseAxis), d);
            side = small(side) ? V4{1, 0, 0, 0} : unit(side);
            if (j.shape == kCrossRope) {  // MR::isSameDirection
                const V4 apart = cross(d, side);
                const auto near = [](float v) { return !(v > 0.01f || v < -0.01f); };
                if (near(apart[0]) && near(apart[1]) && near(apart[2])) side = V4{0, 1, 0, 0};
            }
            const V4 axis = unit(cross(d, side));
            keep(p.mBaseAxis, axis);
            const float s = JMASSin(p.mRotateAngle), c = JMASCos(p.mRotateAngle), scale = upright ? p.mParticleScaleY : p.mParticleScaleX;
            const V4 across = j.eye.turn(upright ? side * -s + axis * c : side * c + axis * s) * scale;
            before[0] = middle - across * left, before[1] = middle + across * right, before_t = here;
            pair(before, here), made++;
            node = after(j, node);
        }
        done += many;
        if (made > 1) push(j, span, 0, made * 2, GX_TRIANGLESTRIP);
    }
}

// --- what is the same for all of an emitter's particles ---

Shape shape_of(uint32_t type) {
    static const Shape shapes[11] = {kPoint, kLine, kFlat, kDirection, kDirection, kRope, kCrossRope, kRotation, kRotation, kDirected, kUpright};
    return type < 11 ? shapes[type] : kNothing;
}

// setPTev, setCTev and JPABaseShape::setGX's colors: one or two textures, and C1 from the vertex where it has to be
void stages(const Job& j, const JPAExTexShape* more) {
    const uint32_t type = j.base->mpData->mFlags >> 15 & 7;
    const GXTevColorArg* const in = JPABaseShape::st_ca[type < 6 ? type : 0];
    const GXTevAlphaArg* const alpha = j.base->getTevAlphaArg();
    const auto color = [](GXTevColorArg a) { return a == GX_CC_C0 ? GX_CC_RASC : a; };
    const auto clear = [](GXTevAlphaArg a) { return a == GX_CA_A0 ? GX_CA_RASA : a; };
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
    // without the part that C1 has, which the second stage adds: 3 mixes C1 and C0 by the texture, 4 adds C1
    if (j.second_c1) GXSetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_RASC, GX_CC_TEXC, GX_CC_ZERO);
    else GXSetTevColorIn(GX_TEVSTAGE0, color(in[0]), color(in[1]), color(in[2]), color(in[3]));
    GXSetTevAlphaIn(GX_TEVSTAGE0, clear(alpha[0]), clear(alpha[1]), clear(alpha[2]), clear(alpha[3]));
    uint8_t stage = 1, gens = 1, indirect = 0;
    const auto add = [&](GXTexCoordID uv, GXTexMapID map, GXChannelID channel, GXTevColorArg a, GXTevColorArg b, GXTevColorArg c, GXTevColorArg d) {
        const GXTevStageID id = static_cast<GXTevStageID>(stage++);
        GXSetTevOrder(id, uv, map, channel);
        GXSetTevColorIn(id, a, b, c, d);
        GXSetTevColorOp(id, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
        GXSetTevAlphaOp(id, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
        if (id == GX_TEVSTAGE2) GXSetTevDirect(id);  // setGX() does it for the first two
        return id;
    };
    if (j.second_c1) {
        const GXTevStageID id = add(GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR1A1, GX_CC_RASC, GX_CC_ZERO, type == 3 ? GX_CC_TEXC : GX_CC_ZERO, GX_CC_CPREV);
        GXSetTevAlphaIn(id, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_APREV);
        GXSetTevSwapMode(id, GX_TEV_SWAP0, GX_TEV_SWAP0);
    }
    const GXTexGenSrc raw = j.extra & kRawUv ? GX_TG_TEX1 : GX_TG_TEX0;
    if (more && more->isUseIndirect()) {
        GXSetTexCoordGen2(GX_TEXCOORD1, GX_TG_MTX2x4, raw, GX_IDENTITY, GX_FALSE, GX_PTIDENTITY);
        j.work->mpResMgr->load(j.res->getTexIdx(more->getIndTexIdx()), GX_TEXMAP2);
        GXSetIndTexOrder(GX_INDTEXSTAGE0, GX_TEXCOORD1, GX_TEXMAP2);
        GXSetIndTexCoordScale(GX_INDTEXSTAGE0, GX_ITS_1, GX_ITS_1);
        GXSetIndTexMtx(GX_ITM_0, reinterpret_cast<const f32(*)[3]>(more->getIndTexMtx()), more->getExpScale());
        const auto bend = [](GXTevStageID id) {
            GXSetTevIndirect(id, GX_INDTEXSTAGE0, GX_ITF_8, GX_ITB_STU, GX_ITM_0, GX_ITW_OFF, GX_ITW_OFF, 0, 0, GX_ITBA_OFF);
        };
        bend(GX_TEVSTAGE0);
        if (j.second_c1) bend(GX_TEVSTAGE1);  // the other half of the first
        indirect++, gens++;
    }
    if (!indirect) GXSetTevDirect(GX_TEVSTAGE0);  // for children: setGX() came before their parents
    if (!indirect || !j.second_c1) GXSetTevDirect(GX_TEVSTAGE1);
    if (more && more->isUseSecTex()) {
        const GXTexCoordID uv = static_cast<GXTexCoordID>(gens++);
        GXSetTexCoordGen2(uv, GX_TG_MTX2x4, raw, GX_IDENTITY, GX_FALSE, GX_PTIDENTITY);
        j.work->mpResMgr->load(j.res->getTexIdx(more->getSecTexIdx()), GX_TEXMAP3);
        const GXTevStageID id = add(uv, GX_TEXMAP3, GX_COLOR_NULL, GX_CC_ZERO, GX_CC_TEXC, GX_CC_CPREV, GX_CC_ZERO);
        GXSetTevAlphaIn(id, GX_CA_ZERO, GX_CA_TEXA, GX_CA_APREV, GX_CA_ZERO);
    }
    GXSetNumTevStages(stage);
    GXSetNumIndStages(indirect);
    GXSetNumTexGens(gens);
    GXSetNumChans(j.second_c1 ? 2 : 1);
}

// A picture thrown on the particles from the camera: loadPrj, loadPrjAnm. The places are the camera's already
void project(const Job& j) {
    if (j.work->mPrjType == 2) {
        const Move m = moved(j.base, static_cast<float>(j.emitter->mTick));
        Mtx all = {{m.ss, m.st, m.s, 0}, {m.ts, m.tt, m.t, 0}, {0, 0, 1, 0}};
        PSMTXConcat(all, j.work->mPrjMtx, all);
        GXLoadTexMtxImm(all, GX_TEXMTX0, GX_MTX3x4);
    } else {
        GXLoadTexMtxImm(j.work->mPrjMtx, GX_TEXMTX0, GX_MTX3x4);
    }
    GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX3x4, GX_TG_POS, GX_TEXMTX0, GX_FALSE, GX_PTIDENTITY);
}

// Whether a pixel only adds its color to what is there, whatever that is
bool adds(const JPABaseShape* b) {
    const GXBlendFactor from = b->getBlendSrc();
    return b->getBlendMode() == GX_BM_BLEND && b->getBlendDst() == GX_BL_ONE && !(b->getZEnable() && b->getZUpd()) &&
           (from == GX_BL_ZERO || from == GX_BL_ONE || from == GX_BL_SRCALPHA || from == GX_BL_INVSRCALPHA);
}

}  // namespace

void gxb_draw_particles(JPAEmitterWorkData* work, bool children) {
    JPABaseEmitter* const emitter = work->mpEmtr;
    JPAResource* const res = work->mpRes;
    JPABaseShape* const base = res->getBsp();
    const JPAChildShape* const child = children ? res->getCsp() : nullptr;
    const JPAExtraShape* const extra = res->getEsp();
    const JPAExTexShape* const second = children ? nullptr : res->getEts();
    JPAEmitterCallBack* const call = emitter->mpEmtrCallBack;
    const uint32_t many = work->mpAlivePtcl->mNum;

    Job j;
    j.work = work, j.emitter = emitter, j.res = res, j.base = base;
    const uint32_t type = child ? child->getType() : base->getType();
    j.shape = (child ? base->isNoDrawChild() : base->isNoDrawParent()) ? kNothing : shape_of(type);
    const bool rope = shape_of(type) == kRope || shape_of(type) == kCrossRope;
    j.backwards = base->isDrawFwdAhead();

    // --- colors: JPARegist* ---
    const bool alpha = extra && extra->isEnableAlphaAnm();
    const uint32_t light0 = word(emitter->mGlobalPrmClr), light1 = word(emitter->mGlobalEnvClr) | 0xFF000000;
    j.global0 = light0, j.global1 = light1;
    j.own_c0 = j.faded_c0 = j.own_c1 = false;
    bool set0, set1;  // the emitter's own colors go to C0 and C1
    if (child) {
        j.own_c0 = j.own_c1 = child->isAlphaOutOn() || child->isAlphaInherited() || child->isColorInherited();
        set0 = set1 = !j.own_c0;
    } else if (base->isGlblClrAnm()) {
        j.faded_c0 = alpha && !rope;
        set0 = !j.faded_c0, set1 = true;
    } else {
        j.own_c0 = base->isPrmAnm(), j.faded_c0 = !j.own_c0 && alpha, j.own_c1 = base->isEnvAnm();
        set0 = !j.own_c0 && !alpha, set1 = !j.own_c1;
    }
    GXColor first_color = emitter->mPrmClr;
    if (child) child->getPrmClr(&first_color);
    j.emitter0 = times(word(first_color), light0);
    if (set0) c0 = j.emitter0;
    if (set1) {
        GXColor c = emitter->mEnvClr;
        if (child) child->getEnvClr(&c);
        c1 = times(word(c), light1);
    }
    // the last particle's colors stay in the registers. Even if none is drawn, a rope after it may read them
    const auto leave = [&] {
        if (!many) return;
        const Particle& end = last(j)->mData;
        c0 = color0(j, end);
        if (j.own_c1) c1 = color1(j, end);
    };
    if (!many || j.shape == kNothing || (rope && many < 2) || !gxb::gx::draw_ready()) {
        if (call) call->draw(emitter);
        return leave();
    }
    const bool turning = extra && extra->isEnableRotateAnm();
    j.turned = j.shape == kRotation || turning || (child && child->isRotateOn());
    if (j.shape <= kLine || j.shape == kDirected) j.turned = false;
    j.crossed = work->mDLType != 0;
    j.flat = !j.crossed && work->mPlaneType == 1;
    const uint32_t tev = base->mpData->mFlags >> 15 & 7;
    const bool mixes = tev == 3 || tev == 4;
    j.second_c1 = mixes && j.own_c1 && !rope;

    // --- textures: setPTev, JPALoadTex*, JPAGenTexCrdMtx* ---
    const bool pictures = !child && base->isTexAnm();
    j.frames = pictures && !base->isGlblTexAnm();
    j.any_order = j.frames && adds(base);
    j.one_texture = !(second && (second->isUseIndirect() || second->isUseSecTex()));
    const bool projected = !child && j.shape > kLine && base->isPrjTex();
    j.moves = !child && j.shape > kLine && !projected && base->isTexCrdAnm();
    j.extra = (j.second_c1 ? kColor1 : 0) | (j.moves && !j.one_texture ? kRawUv : 0);
    j.stride = 24 + (j.extra & kRawUv ? 8 : 0) + (j.extra & kColor1 ? 4 : 0);
    if (!j.frames) load(j, child ? child->getTexIdx() : pictures ? emitter->mTexAnmIdx : base->getTexIdx());
    else if (rope) load(j, frame_of(j, last(j)->mData));  // the Wii took what the last particle of the picture before had left
    if (projected) project(j);
    else GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY, GX_FALSE, GX_PTIDENTITY);
    stages(j, second);
    if (mixes && !j.second_c1) {
        GXColor c;
        memcpy(&c, &c1, 4);
        GXSetTevColor(GX_TEVREG1, c);
    }
    GXSetClipMode((child ? child->isClipOn() : base->isClipOn()) ? GX_CLIP_ENABLE : GX_CLIP_DISABLE);

    // --- the quad: the tables jpa_pos and jpa_crd ---
    const bool drawn_flat = j.shape <= kLine;
    const uint32_t middle = child || drawn_flat || !extra ? 4 : (extra->getScaleCenterX() + 3 * extra->getScaleCenterY()) % 9;
    j.left = static_cast<float>(middle % 3) * -25.0f, j.top = static_cast<float>(middle / 3) * 25.0f;
    const float s = child || drawn_flat ? 1.0f : 1.0f + base->getTilingS(), t = child || drawn_flat ? 1.0f : 1.0f + base->getTilingT();
    const float uv[8] = {0, 0, s, 0, s, t, 0, t};
    memcpy(j.uv, uv, sizeof uv);

    const MtxPtr eye = work->mPosCamMtx;
    j.eye = {{eye[0][0], eye[1][0], eye[2][0], 0}, {eye[0][1], eye[1][1], eye[2][1], 0}, {eye[0][2], eye[1][2], eye[2][2], 0}};
    j.eye_at = V4{eye[0][3], eye[1][3], eye[2][3], 0};
    static const Mtx same = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    GXLoadPosMtxImm(same, GX_PNMTX0);

    if (call) call->draw(emitter);
    if (rope) {
        const float wide = 25.0f * work->mGlobalPtclScl.x, high = 25.0f * work->mGlobalPtclScl.y;
        draw_rope(j, (1.0f + work->mPivot.x) * wide, (1.0f - work->mPivot.x) * wide, false);
        if (j.shape == kCrossRope) draw_rope(j, (1.0f + work->mPivot.y) * high, (1.0f - work->mPivot.y) * high, true);
    } else {
        const Vector axis(0.0f, eye[1][1], eye[2][1]);
        if (j.shape != kUpright || !small(xyz(axis))) draw_quads(j);
    }
    GXSetNumChans(0);  // as JPAEmitterManager::draw leaves it
    leave();
}

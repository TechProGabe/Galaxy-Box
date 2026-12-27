// SPDX-License-Identifier: GPL-3.0-or-later
//
// Names and fields are nv2a_regs.h's (tests/nv2a/methods.inc); what they do is what tests/nv2a/picture.h, tests/vp and tests/tev say.
#include "painter.h"

#include "sdk/gx/told.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

#include "../nv2a/chip.h"

namespace painter {

namespace {

enum { D0, D1, FOG, T0 };
constexpr int kSub = 16;           // places on the screen are in sixteenths of a pixel
constexpr double kGuard = 4096;    // pixels around the screen that need no clipping
constexpr int kBand = 16;          // rows that one thread takes at a time

typedef int i4 __attribute__((vector_size(16)));
f4 all(float v) { return f4{v, v, v, v}; }
f4 pick(f4 v, float low, float high) {
    const f4 l = all(low), h = all(high);  // what isn't a number becomes `low`
    v = v > l ? v : l;
    return v < h ? v : h;
}
f4 unpack(u32 v) {
    const i4 x = {static_cast<int>(v >> 16 & 255), static_cast<int>(v >> 8 & 255), static_cast<int>(v & 255), static_cast<int>(v >> 24)};
    return __builtin_convertvector(x, f4) / 255.0f;
}
u32 load(const u8* p) {
    u32 v;
    memcpy(&v, p, 4);
    return v;
}

// Good to 0.00002, which a mipmap level doesn't need. Not the C library's: those differ between computers.
float log2_of(float x) {
    u32 bits;
    memcpy(&bits, &x, 4);
    const int e = static_cast<int>(bits >> 23 & 255) - 127;
    bits = (bits & 0x7FFFFF) | 0x3F800000;
    float m;
    memcpy(&m, &bits, 4);
    const float t = (m - 1) / (m + 1), s = t * t;
    return static_cast<float>(e) + t * (2.8853900f + s * (0.9618077f + s * (0.5765984f + s * 0.4342550f)));
}
float exp2_of(float x) {
    const float whole = std::floor(x), f = (x - whole) * 0.69314718f;
    if (!(whole > -127)) return 0;
    if (whole > 127) return INFINITY;
    const float y = 1 + f * (1 + f * (0.5f + f * (0.16666667f + f * (0.04166667f + f * (0.0083333f + f * 0.0013889f)))));
    const u32 bits = static_cast<u32>(static_cast<int>(whole) + 127) << 23;
    float scale;
    memcpy(&scale, &bits, 4);
    return y * scale;
}

}  // namespace

// --- threads ----------------------------------------------------------------------------------------------------------------

Workers::Workers(unsigned n) {
    for (unsigned i = 1; i < n; ++i) threads_.emplace_back([this] { work(); });
}
Workers::~Workers() {
    {
        std::lock_guard<std::mutex> hold(lock_);
        end_ = true;
    }
    start_.notify_all();
    for (std::thread& t : threads_) t.join();
}
void Workers::work() {
    std::unique_lock<std::mutex> hold(lock_);
    for (;;) {
        start_.wait(hold, [this] { return end_ || next_ < jobs_; });
        if (end_) return;
        while (next_ < jobs_) {
            const unsigned mine = next_++;
            const auto* f = f_;
            hold.unlock();
            (*f)(mine);
            hold.lock();
            if (!--left_) done_.notify_all();
        }
    }
}
void Workers::each(unsigned jobs, const std::function<void(unsigned)>& f) {
    if (threads_.empty() || jobs < 2) {
        for (unsigned i = 0; i < jobs; ++i) f(i);
        return;
    }
    std::unique_lock<std::mutex> hold(lock_);
    f_ = &f, jobs_ = left_ = jobs, next_ = 0;
    start_.notify_all();
    while (next_ < jobs_) {
        const unsigned mine = next_++;
        hold.unlock();
        f(mine);
        hold.lock();
        --left_;
    }
    done_.wait(hold, [this] { return !left_; });
    jobs_ = next_ = 0;
}

// --- registers --------------------------------------------------------------------------------------------------------------

struct Painter::Instruction {
    struct Source {
        u8 kind, index, swizzle[4];  // 1: temporary, 2: input, 3: constant
        bool minus, relative;
    } a, b, c;
    u8 mac, ilu, mac_mask, ilu_mask, out_mask, to, to_ilu, out;
    bool out_is_ilu;
};

struct Painter::Triangle {
    int x[3], y[3];        // sixteenths of a pixel
    int sign;
    int top, bottom, left, right;
    double z, zx, zy;      // at the first corner, and what a pixel right or down adds
    f4 base[7], right_by[7], down_by[7];  // everything over w
    float w, wx, wy;
};

Painter::Painter(u8* memory, u32 bytes, unsigned threads) : memory_(memory), bytes_(bytes), workers_(threads) {
    for (auto& slot : current_) slot[0] = slot[1] = slot[2] = 0, slot[3] = 1;
}
Painter::~Painter() = default;

u8* Painter::memory(u32 at, u32 bytes) {
    at &= 0x0FFFFFFF;
    if (at > bytes_ || bytes > bytes_ - at) {
        note("the chip uses memory that isn't there");
        return nullptr;
    }
    return memory_ + at;
}

float Painter::real(u32 at) const {
    float f;
    memcpy(&f, &reg_[at / 4], 4);
    return f;
}

// What Direct3D's library sends when it starts or gets its state back, and our driver never does: memory objects, matrices, lights,
// materials, texture coordinate generation, the parts of the fixed pipeline.
bool Painter::is_library(u32 at) {
    static const struct { u32 first, last; } ranges[] = {
        {0x0120, 0x0128}, {0x0180, 0x01B0}, {0x0290, 0x03FC}, {0x0420, 0x0AFC}, {0x1000, 0x17FC}, {0x147C, 0x14FC},
        {0x1940, 0x19FC}, {0x1B00, 0x1BFC}, {0x1D60, 0x1D98}, {0x1E20, 0x1EA4},
    };
    for (const auto& r : ranges) {
        if (at >= r.first && at <= r.last) return true;
    }
    return false;
}

void Painter::method(u32 at, u32 v, bool library) {
    if (judge && at == GXB_GX_TOLD_METHOD) return judge->reached(v);  // a developer build's, not in the list
    ++methods[at];
    const chip::Method* const known = chip::methods().by_offset[at / 4];
    char words[120];
    // Direct3D's own fences too: the chip answers with an error, and the console stops
    const bool vertices = (at >= 0x1500 && at < 0x1700) || (at >= 0x17FC && at < 0x1B00);
    if (primitive_ && !vertices) {
        snprintf(words, sizeof words, "method %04x between a primitive's begin and end", at);
        note(words);
    }
    if (!known && !(is_library(at) && library)) {
        snprintf(words, sizeof words, "method %04x isn't in the console's list", at);
        note(words);
    } else if (known && !library) {
        // Census (census.h) can give the console more memory than any has. Then an address may have the bits above 64 MB.
        const bool above = bytes_ > 64u << 20 && (v & 0x0FFFFFFF) < bytes_ && strstr(known->name, "_OFFSET");
        if (const char* wrong = chip::Methods::wrong(*known, above ? v & ~0x0C000000u : v)) {
            snprintf(words, sizeof words, "%s (%04x) = %08x: %s", known->name, at, v, wrong);
            note(words);
        }
    }
    if (at >= 0x0B00 && at < 0x0B80) {
        if (program_at_ < 136) program_[program_at_][program_word_] = v;
        if (++program_word_ == 4) program_word_ = 0, ++program_at_;
        code_old_ = true;
        return;
    }
    if (at >= 0x0B80 && at < 0x0C00) {
        if (constant_at_ < 192) memcpy(&constants_[constant_at_][constant_word_], &v, 4);
        if (++constant_word_ == 4) constant_word_ = 0, ++constant_at_;
        return;
    }
    if (at >= 0x1A00 && at < 0x1B00) {
        const u32 slot = (at - 0x1A00) / 16, word = at >> 2 & 3;
        memcpy(&current_[slot][word], &v, 4);
        if (slot == 0 && word == 3) {
            Vertex out;
            if (drawing || depths) shade(current_, out), immediate_.push_back(out);
        }
        return;
    }
    reg_[at / 4] = v;
    switch (at) {
        case 0x1E9C: program_at_ = v, program_word_ = 0; break;
        case 0x1EA4: constant_at_ = v, constant_word_ = 0; break;
        case 0x1EA0: code_old_ = true; break;
        case 0x17FC:
            if (v) {
                primitive_ = v;
                indices_.clear(), immediate_.clear();
            } else {
                ++draws;
                if (drawing || (depths && (counting || reg(0x035C) || reg(0x032C)))) draw(primitive_);
                primitive_ = 0;
            }
            break;
        case 0x1800: indices_.push_back(v & 0xFFFF), indices_.push_back(v >> 16); break;
        case 0x1808: indices_.push_back(v); break;
        case 0x1810:
            for (u32 i = 0; i <= v >> 24; ++i) indices_.push_back((v & 0xFFFFFF) + i);
            break;
        case 0x17C8: counted = 0; break;
        case 0x17CC: counting = v != 0; break;
        case 0x1D94: clear(); break;
    }
}

void Painter::clear() {
    const u32 what = reg(0x1D94), across = reg(0x1D98), down = reg(0x1D9C);
    const u32 color = (what & 0x80 ? 0xFF000000u : 0) | (what & 0x10 ? 0xFF0000u : 0) | (what & 0x20 ? 0xFF00u : 0) | (what & 0x40 ? 0xFFu : 0);
    const u32 depth = (what & 1 ? 0xFFFFFF00u : 0) | (what & 2 ? 0xFFu : 0);
    const u32 from = across & 0xFFFF, to = across >> 16;
    if (color && (reg(0x0208) & 15) != 8) return note("a clear of a surface with fewer than 32 bits isn't drawn");
    const auto fill = [&](u32 surface, u32 pitch, u32 mask, u32 v) {
        if (!mask || to < from) return;
        for (u32 y = down & 0xFFFF; y <= down >> 16; ++y) {
            u8* const row = memory(surface + y * pitch + from * 4, (to - from + 1) * 4);
            if (!row) return;
            for (u32 x = 0; x <= to - from; ++x) {
                const u32 now = (load(row + x * 4) & ~mask) | (v & mask);
                memcpy(row + x * 4, &now, 4);
            }
        }
    };
    fill(reg(0x0210), reg(0x020C) & 0xFFFF, color, reg(0x1D90));
    fill(reg(0x0214), reg(0x020C) >> 16, depth, reg(0x1D8C));
}

// --- vertices ---------------------------------------------------------------------------------------------------------------

void Painter::decode() {
    code_old_ = false;
    code_.clear();
    inputs_ = 0;
    for (u32 at = reg(0x1EA0); at < 136; ++at) {
        const u32* const w = program_[at];
        const auto bits = [w](int word, int low, int n) { return static_cast<u8>(w[word] >> low & ((1u << n) - 1)); };
        Instruction i = {};
        i.a = {bits(2, 26, 2), bits(2, 28, 4), {bits(1, 6, 2), bits(1, 4, 2), bits(1, 2, 2), bits(1, 0, 2)}, bits(1, 8, 1) != 0, false};
        i.b = {bits(2, 11, 2), bits(2, 13, 4), {bits(2, 23, 2), bits(2, 21, 2), bits(2, 19, 2), bits(2, 17, 2)}, bits(2, 25, 1) != 0, false};
        i.c = {bits(3, 28, 2), static_cast<u8>(bits(2, 0, 2) << 2 | bits(3, 30, 2)), {bits(2, 8, 2), bits(2, 6, 2), bits(2, 4, 2), bits(2, 2, 2)}, bits(2, 10, 1) != 0, false};
        i.mac = bits(1, 21, 4), i.ilu = bits(1, 25, 3);
        const bool used[3] = {i.mac != 0, i.mac == 2 || (i.mac >= 4 && i.mac <= 12), i.mac == 3 || i.mac == 4 || i.ilu != 0};
        Instruction::Source* const sources[3] = {&i.a, &i.b, &i.c};
        for (int s = 0; s < 3; ++s) {
            Instruction::Source& from = *sources[s];
            if (from.kind == 2) {
                from.index = bits(1, 9, 4);
                if (used[s]) inputs_ |= 1u << from.index;
            } else if (from.kind == 3) {
                from.index = bits(1, 13, 8), from.relative = bits(3, 1, 1) != 0;
            } else if (from.kind == 0 && used[s]) {
                note("a vertex program reads from nowhere");
            }
        }
        i.mac_mask = bits(3, 24, 4), i.ilu_mask = bits(3, 16, 4), i.out_mask = bits(3, 12, 4);
        i.to = bits(3, 20, 4), i.to_ilu = i.mac ? 1 : i.to;
        i.out = bits(3, 3, 8), i.out_is_ilu = bits(3, 2, 1) != 0;
        if (i.out_mask && !bits(3, 11, 1)) note("a vertex program writes a constant"), i.out_mask = 0;
        if (i.out > 15) i.out_mask = 0;
        if (i.mac == 8 || i.mac > 13) note("a vertex program's operation that the model doesn't know");
        if (i.ilu > 5) note("a vertex program's operation that the model doesn't know");
        code_.push_back(i);
        if (w[3] & 1) return;
    }
    note("a vertex program without an end");
}

void Painter::shade(const float in[16][4], Vertex& v) {
    if (code_old_) decode();
    float r[16][4] = {}, o[16][4];
    for (auto& x : o) x[0] = x[1] = x[2] = 0, x[3] = 1;
    int a0 = 0;
    static const float zero[4] = {};
    const auto get = [&](const Instruction::Source& s, float to[4]) {
        const float* from = zero;
        if (s.kind == 1) from = s.index == 12 ? o[0] : r[s.index];
        else if (s.kind == 2) from = in[s.index];
        else if (s.kind == 3) {
            const int row = s.index + (s.relative ? a0 : 0);
            if (row >= 0 && row < 192) from = constants_[row];
        }
        for (int k = 0; k < 4; ++k) to[k] = s.minus ? -from[s.swizzle[k]] : from[s.swizzle[k]];
    };
    const auto times = [](float a, float b) { return a == 0.0f || b == 0.0f ? 0.0f : a * b; };
    for (const Instruction& i : code_) {
        float a[4], b[4], c[4], x[4] = {}, y[4] = {};
        if (i.mac) get(i.a, a), get(i.b, b);
        if (i.ilu || i.mac == 3 || i.mac == 4) get(i.c, c);
        const auto dot = [&](float last) { x[0] = x[1] = x[2] = x[3] = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + last; };
        switch (i.mac) {
            case 1: memcpy(x, a, 16); break;
            case 2: for (int k = 0; k < 4; ++k) x[k] = times(a[k], b[k]); break;
            case 3: for (int k = 0; k < 4; ++k) x[k] = a[k] + c[k]; break;
            case 4: for (int k = 0; k < 4; ++k) x[k] = times(a[k], b[k]) + c[k]; break;
            case 5: x[0] = x[1] = x[2] = x[3] = a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; break;
            case 6: dot(b[3]); break;
            case 7: dot(a[3] * b[3]); break;
            case 9: for (int k = 0; k < 4; ++k) x[k] = a[k] < b[k] ? a[k] : b[k]; break;
            case 10: for (int k = 0; k < 4; ++k) x[k] = a[k] > b[k] ? a[k] : b[k]; break;
            case 11: for (int k = 0; k < 4; ++k) x[k] = a[k] < b[k]; break;
            case 12: for (int k = 0; k < 4; ++k) x[k] = a[k] >= b[k]; break;
            case 13: a0 = std::abs(a[0]) < 1000 ? static_cast<int>(std::floor(a[0])) : 0; break;
        }
        switch (i.ilu) {
            case 1: memcpy(y, c, 16); break;
            case 2: y[0] = y[1] = y[2] = y[3] = 1.0f / c[0]; break;
            case 3: {
                constexpr float kLeast = 5.42101086e-20f, kMost = 1.84467441e19f;  // 2 to the -64 and 64
                const float t = 1.0f / c[0], size = std::min(std::max(std::fabs(t), kLeast), kMost);
                y[0] = y[1] = y[2] = y[3] = std::signbit(t) ? -size : size;
                break;
            }
            case 4: y[0] = y[1] = y[2] = y[3] = 1.0f / std::sqrt(std::fabs(c[0])); break;
            case 5: {
                const float whole = std::floor(c[0]);
                y[0] = exp2_of(whole), y[1] = c[0] - whole, y[2] = exp2_of(c[0]), y[3] = 1;
                break;
            }
        }
        for (int k = 0; k < 4; ++k) {
            const int bit = 8 >> k;
            if (i.mac_mask & bit) r[i.to][k] = x[k];
            if (i.ilu_mask & bit) r[i.to_ilu][k] = y[k];
            if (i.out_mask & bit) o[i.out][k] = i.out_is_ilu ? y[k] : x[k];
        }
    }
    v.w = o[0][3];
    v.x = static_cast<double>(o[0][0]) * v.w, v.y = static_cast<double>(o[0][1]) * v.w, v.z = static_cast<double>(o[0][2]) * v.w;
    static const int from[7] = {3, 4, 5, 9, 10, 11, 12};
    for (int n = 0; n < 7; ++n) {
        for (int k = 0; k < 4; ++k) v.at[n][k] = std::isfinite(o[from[n]][k]) ? o[from[n]][k] : 0;
    }
}

bool Painter::fetch(u32 index, float in[16][4]) {
    for (u32 slot = 0; slot < 16; ++slot) {
        float* const to = in[slot];
        const u32 format = reg(0x1760 + slot * 4), type = format & 15, n = format >> 4 & 15;
        if (!n || !(inputs_ >> slot & 1)) {
            static const float usual[4] = {0, 0, 0, 1};
            if ((inputs_ >> slot & 1) && memcmp(current_[slot], usual, 16) != 0) note("a vertex program reads a slot without an array");
            memcpy(to, current_[slot], 16);
            continue;
        }
        to[0] = to[1] = to[2] = 0, to[3] = 1;
        const u32 size = type == 6 ? 4 : n * (type == 2 ? 4 : type == 1 || type == 5 ? 2 : 1);
        const u32 at = reg(0x1720 + slot * 4) + index * (format >> 8);
        const u8* const p = memory(at, size);
        if (!p) return false;
        if (reads) reads(at & 0x0FFFFFFF, size, "vertices");
        if (type == 6) {
            const u32 v = load(p);
            to[0] = static_cast<float>(static_cast<int32_t>(v << 21) >> 21) / 1023;
            to[1] = static_cast<float>(static_cast<int32_t>(v << 10) >> 21) / 1023;
            to[2] = static_cast<float>(static_cast<int32_t>(v) >> 22) / 511;
            continue;
        }
        for (u32 i = 0; i < n && i < 4; ++i) {
            int16_t s16;
            switch (type) {
                case 0: to[i < 3 ? 2 - i : 3] = p[i] / 255.0f; break;  // Direct3D's order of a color
                case 1: memcpy(&s16, p + i * 2, 2), to[i] = std::max(s16 / 32767.0f, -1.0f); break;
                case 2: memcpy(&to[i], p + i * 4, 4); break;
                case 4: to[i] = p[i] / 255.0f; break;
                case 5: memcpy(&s16, p + i * 2, 2), to[i] = s16; break;
                default: note("a vertex format that the model doesn't know"); return false;
            }
        }
    }
    return true;
}

// --- textures ---------------------------------------------------------------------------------------------------------------

namespace {

u32 swizzled(u32 x, u32 y, u32 w, u32 h) {
    u32 at = 0, to = 0;
    for (u32 b = 0; 1u << b < w || 1u << b < h; ++b) {
        if (1u << b < w) at |= (x >> b & 1) << to++;
        if (1u << b < h) at |= (y >> b & 1) << to++;
    }
    return at;
}
u32 wide(u32 v, u32 most) { return (v * 510 + most) / (most * 2); }
u32 argb(u32 a, u32 r, u32 g, u32 b) { return a << 24 | r << 16 | g << 8 | b; }
u32 from_565(u32 v) { return argb(255, wide(v >> 11 & 31, 31), wide(v >> 5 & 63, 63), wide(v & 31, 31)); }

struct Format { u8 kind, bytes, bits; bool linear, blocks; };
// bits: of a texel, whatever the layout
const Format kFormats[] = {
    {0x00, 1, 8, false, false},  {0x01, 1, 8, false, false},  {0x02, 2, 16, false, false}, {0x03, 2, 16, false, false}, {0x04, 2, 16, false, false},
    {0x05, 2, 16, false, false}, {0x0B, 1, 8, false, false},  {0x06, 4, 32, false, false}, {0x07, 4, 32, false, false}, {0x0C, 8, 4, false, true},   {0x0E, 16, 8, false, true},
    {0x0F, 16, 8, false, true},  {0x10, 2, 16, true, false},  {0x11, 2, 16, true, false},  {0x12, 4, 32, true, false},  {0x19, 1, 8, false, false},
    {0x1A, 2, 16, false, false}, {0x1B, 1, 8, true, false},   {0x1E, 4, 32, true, false},  {0x20, 2, 16, true, false},  {0x13, 1, 8, true, false},
    {0x17, 2, 16, true, false},  {0x1C, 2, 16, true, false},  {0x1D, 2, 16, true, false},  {0x1F, 1, 8, true, false},   {0x28, 2, 16, false, false},
};
const Format* format_of(u32 kind) {
    for (const Format& f : kFormats) {
        if (f.kind == kind) return &f;
    }
    return nullptr;
}

u32 texel(u32 kind, u32 v) {
    switch (kind) {
        case 0x00: case 0x13: return argb(255, v, v, v);
        case 0x01: case 0x1B: return argb(v, v, v, v);
        case 0x02: case 0x10: return argb(v >> 15 ? 255 : 0, wide(v >> 10 & 31, 31), wide(v >> 5 & 31, 31), wide(v & 31, 31));
        case 0x03: case 0x1C: return argb(255, wide(v >> 10 & 31, 31), wide(v >> 5 & 31, 31), wide(v & 31, 31));
        case 0x04: case 0x1D: return argb((v >> 12) * 17, (v >> 8 & 15) * 17, (v >> 4 & 15) * 17, (v & 15) * 17);
        case 0x05: case 0x11: return from_565(v);
        case 0x07: case 0x1E: return v | 0xFF000000;
        case 0x19: case 0x1F: return argb(v, 255, 255, 255);
        case 0x17: case 0x28: return argb(v >> 8, v & 255, v >> 8, v & 255);
        case 0x1A: case 0x20: return argb(v >> 8, v & 255, v & 255, v & 255);
    }
    return v;
}

void block(u32 kind, const u8* p, u32 out[16]) {
    u32 alpha[16];
    for (u32& a : alpha) a = 255;
    if (kind != 0x0C) {
        u64 bits;
        memcpy(&bits, p, 8);
        for (int i = 0; i < 16; ++i) {
            if (kind == 0x0E) {
                alpha[i] = static_cast<u32>(bits >> i * 4 & 15) * 17;
                continue;
            }
            const u32 a0 = p[0], a1 = p[1], code = static_cast<u32>(bits >> (16 + i * 3) & 7);
            alpha[i] = code == 0 ? a0 : code == 1 ? a1 : a0 > a1 ? (2 * ((8 - code) * a0 + (code - 1) * a1) + 7) / 14
                     : code < 6 ? (2 * ((6 - code) * a0 + (code - 1) * a1) + 5) / 10 : code == 7 ? 255 : 0;
        }
        p += 8;
    }
    const u32 ends = load(p), codes = load(p + 4), v0 = ends & 0xFFFF, v1 = ends >> 16;
    const bool four = kind != 0x0C || v0 > v1;
    u32 colors[4] = {from_565(v0), from_565(v1), 0, 0};
    const auto mix = [&](u32 a, u32 b) {
        u32 r = 0;
        for (int s = 0; s < 24; s += 8) r |= (2 * (a * (colors[0] >> s & 255) + b * (colors[1] >> s & 255)) + (a + b)) / (2 * (a + b)) << s;
        return r;
    };
    colors[2] = four ? mix(2, 1) : mix(1, 1);
    colors[3] = four ? mix(1, 2) : 0;
    for (int i = 0; i < 16; ++i) {
        const u32 code = codes >> i * 2 & 3;
        out[i] = !four && code == 3 ? 0 : (colors[code] & 0xFFFFFF) | alpha[i] << 24;
    }
}

u64 sum_of(const u8* p, size_t n, u64 h) {
    for (; n >= 8; n -= 8, p += 8) {
        u64 v;
        memcpy(&v, p, 8);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32;
    }
    for (; n; --n, ++p) h = (h ^ *p) * 0x100000001B3ull;
    return h;
}

}  // namespace

// Unpacked, and kept for as long as the bytes stay the same.
const Texture* Painter::texture(u32 unit) {
    const u32 o = 0x1B00 + unit * 64, format = reg(o + 4), kind = format >> 8 & 255;
    const Format* const f = format_of(kind);
    if (!f || (format & 4) || (format >> 4 & 15) != 2) {
        char words[80];
        snprintf(words, sizeof words, "a texture format that the model doesn't know: %08x", format);
        note(words);
        return nullptr;
    }
    const u32 rect = reg(o + 28), pitch = reg(o + 16) >> 16;
    const u32 w = f->linear ? rect >> 16 : 1u << (format >> 20 & 15), h = f->linear ? rect & 0xFFFF : 1u << (format >> 24 & 15);
    const u32 levels = f->linear ? 1 : std::max(format >> 16 & 15, 1u);
    if (!w || !h) return nullptr;
    const auto size = [&](u32 l) {
        const u32 lw = std::max(w >> l, 1u), lh = std::max(h >> l, 1u);
        return f->linear ? pitch * lh : f->blocks ? (lw + 3) / 4 * ((lh + 3) / 4) * f->bytes : lw * lh * f->bytes;
    };
    u32 total = 0;
    for (u32 l = 0; l < levels; ++l) total += size(l);
    const u8* p = memory(reg(o), total);
    if (!p) return nullptr;
    if (reads) reads(reg(o) & 0x0FFFFFFF, total, "a texture");
    u64 sum = sum_of(p, total, (static_cast<u64>(pitch) << 40) ^ (static_cast<u64>(w) << 20) ^ h);
    // Texels that are numbers into a palette. Two textures may have the same ones with other colors.
    const u32 colors = kind == 0x0B ? reg(o + 32) : 0;
    const u8* const palette = kind == 0x0B ? memory(colors & ~63u, 1024) : nullptr;
    if (kind == 0x0B && (!palette || colors & 63)) {
        note("a palette of another size or channel");
        return nullptr;
    }
    if (palette) {
        if (reads) reads(colors, 1024, "a palette");
        sum = sum_of(palette, 1024, sum);
    }
    Texture& t = textures_[static_cast<u64>(format) << 32 | reg(o) | (colors >> 6 & 127)];  // a texture lies on 128 bytes
    t.used = draw_number_;
    if (!t.levels.empty() && t.sum == sum) return &t;
    t.sum = sum;
    t.levels.assign(levels, {});
    for (u32 l = 0; l < levels; p += size(l), ++l) {
        Texture::Level& to = t.levels[l];
        to.w = static_cast<int>(std::max(w >> l, 1u)), to.h = static_cast<int>(std::max(h >> l, 1u));
        const u32 lw = static_cast<u32>(to.w), lh = static_cast<u32>(to.h);
        to.texels.resize(lw * lh);
        for (u32 y = 0; y < lh; y += f->blocks ? 4 : 1) {
            for (u32 x = 0; x < lw; x += f->blocks ? 4 : 1) {
                if (f->blocks) {
                    u32 out[16];
                    block(kind, p + (y / 4 * ((lw + 3) / 4) + x / 4) * f->bytes, out);
                    for (u32 i = 0; i < 16; ++i) {
                        if (x + i % 4 < lw && y + i / 4 < lh) to.texels[(y + i / 4) * lw + x + i % 4] = out[i];
                    }
                    continue;
                }
                const u8* const from = p + (f->linear ? y * pitch + x * f->bytes : swizzled(x, y, lw, lh) * f->bytes);
                const u32 v = f->bytes == 1 ? from[0] : f->bytes == 2 ? from[0] | static_cast<u32>(from[1]) << 8 : load(from);
                to.texels[y * lw + x] = palette ? load(palette + v * 4) : texel(kind, v);
            }
        }
    }
    return &t;
}

// --- the pipeline ------------------------------------------------------------------------------------------------------------

struct Unit {
    const Texture* texture;
    bool linear, needs_level, near_smooth, far_smooth;
    u8 mode, from;           // SHADER_STAGE's program, and the unit whose texels a bent one or a dot product takes
    u32 is_signed;           // a bit for each of red, green, blue, alpha: read as two's complement
    float bend[4];
    int mips;                // 0: only level 0, 1: the nearest level, 2: between two
    u32 wrap_x, wrap_y;
    float bias, least, most, w, h;
};
struct Input {
    u8 from, map;
    bool alpha;
};
struct Stage {
    Input color[4], alpha[4];
    u32 color_out, alpha_out;
    f4 c0, c1;
};
struct Pipe {
    Unit unit[4];
    bool stage_on[4];
    Stage stage[8];
    int stages;
    Input last[8];           // A B C D E F G, and unused
    f4 fc0, fc1, fog_color;
    bool fog;
    float fog_bias, fog_scale;
    bool alpha_test, depth_test, depth_write, stencil, blend, logic;
    u32 stencil_func, stencil_ref, stencil_look, stencil_mask, stencil_hidden, stencil_seen;
    u32 alpha_func, alpha_ref, depth_func, source, target, equation, logic_op, keep;
    f4 blend_color;
    u32 used;                // bits of Vertex::at that matter
    double depth_least, depth_most;
    bool depth_clamp;
    u8 *color, *depth;
    u32 color_pitch, depth_pitch, format;
    u32 across, down;        // of a swizzled surface, else 0
    const Judge* judge;
};

namespace {

// A surface's texels, by the last four bits of its format, from and to A8R8G8B8. An 8-bit surface takes blue, a 16-bit G8B8 one
// green and blue.
u32 bytes_of(u32 format) { return format == 8 ? 4 : format == 9 ? 1 : 2; }
u32 from_surface(u32 format, const u8* p) {
    if (format == 8) return load(p);
    if (format == 9) return 0xFF000000u | p[0];
    const u32 v = p[0] | static_cast<u32>(p[1]) << 8;
    return format == 10 ? 0xFF000000u | v : from_565(v);
}
void to_surface(u32 format, u8* p, u32 v) {
    if (format == 3) v = ((v >> 16 & 255) * 31 + 127) / 255 << 11 | ((v >> 8 & 255) * 63 + 127) / 255 << 5 | ((v & 255) * 31 + 127) / 255;
    memcpy(p, &v, bytes_of(format));
}

enum : u8 { kPlain = 1, kBent = 6, kDotEnd = 9, kDot = 0x11 };  // SET_SHADER_STAGE_PROGRAM
float to_signed(float v) {  // a byte as two's complement, over 128 as the bump unit takes it (tests/nv2a/picture.h)
    const int b = static_cast<int>(v * 255 + 0.5f);
    return static_cast<float>(b < 128 ? b : b - 256) / 128;
}

int wrapped(int i, int n, u32 mode) {
    if (static_cast<unsigned>(i) < static_cast<unsigned>(n)) return i;
    if (mode == 1) return ((i % n) + n) % n;
    if (mode == 2) {
        const int k = ((i % (2 * n)) + 2 * n) % (2 * n);
        return k < n ? k : 2 * n - 1 - k;
    }
    return i < 0 ? 0 : n - 1;
}

f4 look_up(const Unit& u, int level, float s, float t, bool smooth) {
    const Texture::Level& l = u.texture->levels[static_cast<size_t>(level)];
    const float x = s * static_cast<float>(l.w), y = t * static_cast<float>(l.h);
    const auto get = [&](int i, int k) {
        f4 v = unpack(l.texels[static_cast<size_t>(wrapped(k, l.h, u.wrap_y) * l.w + wrapped(i, l.w, u.wrap_x))]);
        for (int n = 0; u.is_signed >> n; ++n) {
            if (u.is_signed >> n & 1) v[n] = to_signed(v[n]);
        }
        return v;
    };
    if (!smooth) return get(static_cast<int>(std::floor(x + 1e-6f)), static_cast<int>(std::floor(y + 1e-6f)));
    const float fx = std::floor(x - 0.5f), fy = std::floor(y - 0.5f), a = x - 0.5f - fx, b = y - 0.5f - fy;
    const int i = static_cast<int>(fx), k = static_cast<int>(fy);
    return (get(i, k) * (1 - a) + get(i + 1, k) * a) * (1 - b) + (get(i, k + 1) * (1 - a) + get(i + 1, k + 1) * a) * b;
}

f4 sample(const Unit& u, float s, float t, float dsx, float dtx, float dsy, float dty) {
    constexpr float kFar = 1e6f;
    s = s > -kFar ? (s < kFar ? s : kFar) : -kFar, t = t > -kFar ? (t < kFar ? t : kFar) : -kFar;  // also where it isn't a number
    if (!u.needs_level) return look_up(u, 0, s, t, u.near_smooth);
    const float ax = dsx * u.w, ay = dtx * u.h, bx = dsy * u.w, by = dty * u.h;
    const float square = std::max(std::max(ax * ax + ay * ay, bx * bx + by * by), 1e-18f);
    float level = (square < 1e30f ? log2_of(square) * 0.5f : 12.0f) + u.bias;
    level = std::min(std::max(level, u.least), u.most);
    if (level <= 0) return look_up(u, 0, s, t, u.near_smooth);
    const int top = static_cast<int>(u.texture->levels.size()) - 1;
    if (!u.mips) return look_up(u, 0, s, t, u.far_smooth);
    if (u.mips == 1) return look_up(u, std::min(static_cast<int>(level + 0.5f), top), s, t, u.far_smooth);
    const int l = std::min(static_cast<int>(level), top), m = std::min(l + 1, top);
    const f4 a = look_up(u, l, s, t, u.far_smooth);
    if (l == m) return a;
    return a + (look_up(u, m, s, t, u.far_smooth) - a) * (level - static_cast<float>(static_cast<int>(level)));
}

f4 mapped(u8 map, f4 x) {
    const f4 zero = all(0), one = all(1), plus = x > zero ? x : zero;
    switch (map) {
        case 0: return plus;
        case 1: return one - (plus < one ? plus : one);
        case 2: return plus * 2 - 1;
        case 3: return 1 - plus * 2;
        case 4: return plus - 0.5f;
        case 5: return 0.5f - plus;
        case 6: return x;
    }
    return -x;
}
// The same for one lane
float mapped(u8 map, float x) {
    const float plus = x > 0 ? x : 0;
    switch (map) {
        case 0: return plus;
        case 1: return 1 - (plus < 1 ? plus : 1);
        case 2: return plus * 2 - 1;
        case 3: return 1 - plus * 2;
        case 4: return plus - 0.5f;
        case 5: return 0.5f - plus;
        case 6: return x;
    }
    return -x;
}
Input input(u32 byte) { return {static_cast<u8>(byte & 15), static_cast<u8>(byte >> 5 & 7), (byte & 16) != 0}; }
f4 color_of(const f4* r, Input i) { return mapped(i.map, i.alpha ? all(r[i.from][3]) : r[i.from]); }
float alpha_of(const f4* r, Input i) { return mapped(i.map, r[i.from][i.alpha ? 3 : 2]); }
f4 scaled(u32 op, f4 x) {
    switch (op) {
        case 1: x = x - 0.5f; break;
        case 2: x = x * 2; break;
        case 3: x = (x - 0.5f) * 2; break;
        case 4: x = x * 4; break;
        case 6: x = x * 0.5f; break;
    }
    return pick(x, -1, 1);
}

f4 in_steps(f4 v) {
    for (int i = 0; i < 4; ++i) v[i] = std::floor(v[i] * 255 + 0.5f) / 255;
    return v;
}

// steps: registers hold steps of 1/255, about what the chip's nine bits do (tests/tev/nv2a_model.h), and not whatever a float holds.
void run_stage(const Stage& s, f4* r, bool steps) {
    r[1] = s.c0, r[2] = s.c1;
    const bool take_cd = r[12][3] >= 0.5f;
    f4 ab = color_of(r, s.color[0]) * color_of(r, s.color[1]), cd = color_of(r, s.color[2]) * color_of(r, s.color[3]);
    float ab_a = alpha_of(r, s.alpha[0]) * alpha_of(r, s.alpha[1]), cd_a = alpha_of(r, s.alpha[2]) * alpha_of(r, s.alpha[3]);
    const u32 co = s.color_out, ao = s.alpha_out;
    if (co >> 13 & 1) ab = all(ab[0] + ab[1] + ab[2]);
    if (co >> 12 & 1) cd = all(cd[0] + cd[1] + cd[2]);
    f4 sum = co >> 14 & 1 ? (take_cd ? cd : ab) : ab + cd;
    float sum_a = ao >> 14 & 1 ? (take_cd ? cd_a : ab_a) : ab_a + cd_a;
    ab = scaled(co >> 15 & 7, ab), cd = scaled(co >> 15 & 7, cd), sum = scaled(co >> 15 & 7, sum);
    const f4 alphas = scaled(ao >> 15 & 7, f4{ab_a, cd_a, sum_a, 0});
    const auto put = [r](u32 to, f4 v) {
        if (to) v[3] = r[to][3], r[to] = v;
    };
    put(co >> 4 & 15, ab), put(co & 15, cd), put(co >> 8 & 15, sum);
    if (ao >> 4 & 15) r[ao >> 4 & 15][3] = alphas[0];
    if (ao & 15) r[ao & 15][3] = alphas[1];
    if (ao >> 8 & 15) r[ao >> 8 & 15][3] = alphas[2];
    if (co >> 19 & 1) r[co >> 4 & 15][3] = ab[2];
    if (co >> 18 & 1) r[co & 15][3] = cd[2];
    if (steps) {
        for (const u32 to : {co >> 4 & 15, co & 15, co >> 8 & 15, ao >> 4 & 15, ao & 15, ao >> 8 & 15}) r[to] = in_steps(r[to]);
    }
    r[0] = all(0);
}

template <typename T>
bool passes(u32 func, T a, T b) {
    switch (func & 7) {
        case 0: return false;
        case 1: return a < b;
        case 2: return a == b;
        case 3: return a <= b;
        case 4: return a > b;
        case 5: return a != b;
        case 6: return a >= b;
    }
    return true;
}

bool factor(u32 f, f4 s, f4 d, f4 constant, f4& out) {
    switch (f) {
        case 0: out = all(0); return true;
        case 1: out = all(1); return true;
        case 0x300: out = s; return true;
        case 0x301: out = 1 - s; return true;
        case 0x302: out = all(s[3]); return true;
        case 0x303: out = all(1 - s[3]); return true;
        case 0x304: out = all(d[3]); return true;
        case 0x305: out = all(1 - d[3]); return true;
        case 0x306: out = d; return true;
        case 0x307: out = 1 - d; return true;
        case 0x308: {
            const float least = std::min(s[3], 1 - d[3]);
            out = f4{least, least, least, 1};
            return true;
        }
        case 0x8001: out = constant; return true;
        case 0x8002: out = 1 - constant; return true;
        case 0x8003: out = all(constant[3]); return true;
        case 0x8004: out = all(1 - constant[3]); return true;
    }
    out = all(1);
    return false;
}

}  // namespace

bool Painter::ready(Pipe& p) {
    const u32 surface = reg(0x0208), across = reg(0x0200), down = reg(0x0204);
    p.format = surface & 15;
    const bool by_sides = (surface & 0xF00) == 0x200;  // tests/nv2a/picture.h
    p.across = by_sides ? 1u << (surface >> 16 & 15) : 0, p.down = by_sides ? 1u << (surface >> 24 & 15) : 0;
    const u32 deep = by_sides && bytes_of(p.format) == 2 ? 2 : 4;  // bytes of depth
    if ((surface & 0xFF0) != ((by_sides ? 0x200u : 0x100u) | (deep == 2 ? 0x10u : 0x20u)) || (p.format != 3 && (p.format < 8 || p.format > 10))) {
        char words[60];
        snprintf(words, sizeof words, "a surface format that the model doesn't know: %08x", surface);
        note(words);
        return false;
    }
    if (reg(0x02B4)) note("window clipping to the outside isn't drawn");
    left_ = static_cast<int>(std::max(across & 0xFFFF, reg(0x02C0) & 0xFFFF));
    right_ = static_cast<int>(std::min((across & 0xFFFF) + (across >> 16), (reg(0x02C0) >> 16) + 1));
    top_ = static_cast<int>(std::max(down & 0xFFFF, reg(0x02E0) & 0xFFFF));
    bottom_ = static_cast<int>(std::min((down & 0xFFFF) + (down >> 16), (reg(0x02E0) >> 16) + 1));
    if (left_ >= right_ || top_ >= bottom_) return false;
    p.color_pitch = reg(0x020C) & 0xFFFF, p.depth_pitch = reg(0x020C) >> 16;
    if (by_sides && ((across >> 16) > p.across || (down >> 16) > p.down || reg(0x030C) || reg(0x032C))) {
        note("a swizzled surface drawn past its sides, or with depth");
        return false;
    }
    p.color = by_sides ? memory(reg(0x0210), p.across * p.down * bytes_of(p.format)) : memory(reg(0x0210), static_cast<u32>(bottom_ - 1) * p.color_pitch + static_cast<u32>(right_) * bytes_of(p.format));
    if (!p.color) return false;
    if (p.color_pitch < (across >> 16) * bytes_of(p.format) || p.depth_pitch < (across >> 16) * deep || p.color_pitch % 64) {
        note("a surface pitch that stops the console");  // tests/nv2a/picture.h
    }
    p.depth_test = reg(0x030C) != 0, p.depth_write = p.depth_test && reg(0x035C), p.depth_func = reg(0x0354);
    p.stencil = reg(0x032C) != 0;
    p.stencil_func = reg(0x0364), p.stencil_ref = reg(0x0368) & 255, p.stencil_look = reg(0x036C) & 255, p.stencil_mask = reg(0x0360) & 255;
    p.stencil_hidden = reg(0x0374), p.stencil_seen = reg(0x0378);
    if (p.stencil) {
        // Both as tests/nv2a/picture.h has them: Direct3D lets the console cull what fails, before a change could be made
        if (reg(0x0370) != 0x1E00) note("a stencil that changes where its own test fails");
        if (!(reg(0x0290) & 1)) note("stencil without CONTROL0's switch for writing it");
        for (const u32 op : {p.stencil_hidden, p.stencil_seen}) {
            if (op != 0 && op != 0x150A && op != 0x8507 && op != 0x8508 && (op < 0x1E00 || op > 0x1E03)) note("a stencil operation that the model doesn't know");
        }
    }
    p.depth = nullptr;
    if (p.depth_test || p.stencil) {
        p.depth = memory(reg(0x0214), static_cast<u32>(bottom_ - 1) * p.depth_pitch + static_cast<u32>(right_) * 4);
        if (!p.depth) return false;
    }
    p.depth_least = real(0x0394), p.depth_most = real(0x0398);
    if (!(p.depth_most > p.depth_least)) p.depth_least = 0, p.depth_most = 16777215;
    p.depth_clamp = (reg(0x1D78) >> 4 & 15) == 1;

    p.used = 0;
    const u32 control = reg(0x1E60);
    const bool plain = !drawing && !reg(0x0300);  // no color comes of it, and none decides what does
    p.stages = plain ? 0 : static_cast<int>(std::min(control & 255, 8u));
    const auto reads = [&p](Input i) {
        if (i.from == 4 || i.from == 5) p.used |= 1u << (i.from - 4);
        if (i.from == 15 || i.from == 14) p.used |= 3;
    };
    for (int i = 0; i < p.stages; ++i) {
        const u32 at = static_cast<u32>(i) * 4;
        Stage& s = p.stage[i];
        for (int k = 0; k < 4; ++k) {
            s.color[k] = input(reg(0x0AC0 + at) >> (24 - 8 * k)), s.alpha[k] = input(reg(0x0260 + at) >> (24 - 8 * k));
            reads(s.color[k]), reads(s.alpha[k]);
        }
        s.color_out = reg(0x1E40 + at), s.alpha_out = reg(0x0AA0 + at);
        s.c0 = unpack(reg(0x0A60 + (control >> 12 & 1 ? at : 0))), s.c1 = unpack(reg(0x0A80 + (control >> 16 & 1 ? at : 0)));
    }
    for (int k = 0; k < 4; ++k) p.last[k] = input(reg(0x0288) >> (24 - 8 * k) & 0x3F);
    for (int k = 0; k < 3; ++k) p.last[4 + k] = input(reg(0x028C) >> (24 - 8 * k) & 0x3F);
    for (int k = 0; k < 7 && !plain; ++k) reads(p.last[k]);
    p.fc0 = unpack(reg(0x1E20)), p.fc1 = unpack(reg(0x1E24));
    const f4 fog = unpack(reg(0x02A8));  // in the order A B G R
    p.fog_color = f4{fog[2], fog[1], fog[0], 1};
    p.fog = reg(0x02A4) != 0 && !plain;
    if (p.fog) {
        p.used |= 1u << FOG;
        if (reg(0x029C) != 0x2601) note("a fog mode that the model doesn't know");
    }
    p.fog_bias = real(0x09C0), p.fog_scale = real(0x09C4);

    for (u32 u = 0; u < 4; ++u) {
        const u32 mode = reg(0x1E70) >> u * 5 & 31, o = 0x1B00 + u * 64;
        p.stage_on[u] = mode != 0 && (reg(o + 12) >> 30 & 1) && !plain;
        Unit& to = p.unit[u];
        to.mode = static_cast<u8>(mode), to.from = u < 2 ? 0 : static_cast<u8>(reg(0x1E78) >> (u == 2 ? 16 : 20) & 15);
        // A dot product reads no texture, and has the coordinates that the end of the two needs.
        const bool dots = u && mode == kDot && u < 3 && (reg(0x1E70) >> (u + 1) * 5 & 31) == kDotEnd && !plain;
        if (dots) p.used |= 1u << (T0 + u);
        const auto reads = [&](u32 from) { return from < u && p.stage_on[from] && p.unit[from].mode == kPlain; };
        const bool good = mode <= kPlain || dots || (mode == kBent && u && reads(to.from)) ||
                          (mode == kDotEnd && u >= 2 && p.unit[u - 1].mode == kDot && reads(to.from) && reads(p.unit[u - 1].from) &&
                           (reg(0x1E74) >> (u - 1) * 4 & 7) == 1 && (reg(0x1E74) >> (u - 2) * 4 & 7) == 1);
        if (!good && !plain) {
            char words[100];
            snprintf(words, sizeof words, "a texture stage that the model doesn't know: unit %u, mode %u, all modes %05x", u, mode, reg(0x1E70));
            note(words);
        }
        p.stage_on[u] = p.stage_on[u] && good && !dots;
        if (!p.stage_on[u]) continue;
        to.texture = texture(u);
        if (!to.texture) {
            p.stage_on[u] = false;
            continue;
        }
        const u32 control0 = reg(o + 12), filter = reg(o + 20), min = filter >> 16 & 255, address = reg(o + 8);
        to.linear = format_of(reg(o + 4) >> 8 & 255)->linear;
        to.is_signed = (filter >> 29 & 7) | (filter >> 28 & 1) << 3;
        for (u32 i = 0; i < 4; ++i) to.bend[i] = real(o + 40 + i * 4);
        to.w = static_cast<float>(to.texture->levels[0].w), to.h = static_cast<float>(to.texture->levels[0].h);
        to.near_smooth = (filter >> 24 & 15) == 2, to.far_smooth = !(min & 1);
        to.mips = min <= 2 ? 0 : min <= 4 ? 1 : 2;
        to.wrap_x = address & 15, to.wrap_y = address >> 8 & 15;
        if (to.wrap_x < 1 || to.wrap_x > 3 || to.wrap_y < 1 || to.wrap_y > 3) note("a texture wrap mode that the model doesn't know");
        to.bias = static_cast<float>(static_cast<int32_t>(filter << 19) >> 19) / 256;
        to.least = static_cast<float>(control0 >> 18 & 0xFFF) / 256, to.most = static_cast<float>(control0 >> 6 & 0xFFF) / 256;
        to.needs_level = to.mips ? to.texture->levels.size() > 1 || to.near_smooth != to.far_smooth : to.near_smooth != to.far_smooth;
        p.used |= 1u << (T0 + u);
    }

    p.alpha_test = reg(0x0300) != 0, p.alpha_func = reg(0x033C), p.alpha_ref = reg(0x0340);
    p.blend = reg(0x0304) != 0, p.source = reg(0x0344), p.target = reg(0x0348), p.equation = reg(0x0350);
    p.blend_color = unpack(reg(0x034C));
    f4 unused;
    if (p.blend) {
        if (!factor(p.source, all(0), all(0), all(0), unused) || !factor(p.target, all(0), all(0), all(0), unused)) note("a blend factor that the model doesn't know");
        const u32 e = p.equation;
        if (e != 0x8006 && e != 0x8007 && e != 0x8008 && e != 0x800A && e != 0x800B) note("a blend equation that the model doesn't know");
    }
    p.logic = reg(0x17BC) != 0, p.logic_op = reg(0x17C0) & 15;
    const u32 mask = reg(0x0358);
    p.keep = (mask >> 24 & 1 ? 0 : 0xFF000000u) | (mask >> 16 & 1 ? 0 : 0xFF0000u) | (mask >> 8 & 1 ? 0 : 0xFF00u) | (mask & 1 ? 0 : 0xFFu);
    if (!drawing) p.keep = ~0u;
    return p.keep != ~0u || p.depth_write || p.stencil || counting;
}

// --- triangles ---------------------------------------------------------------------------------------------------------------

// Cuts off what is behind the eye, and what is so far outside that places wouldn't fit into numbers.
void Painter::corner(const Vertex& a, const Vertex& b, const Vertex& c, bool cull) {
    constexpr double kLeast = 1e-6;
    const auto distance = [](const Vertex& v, int side) {
        switch (side) {
            case 0: return v.w - kLeast;
            case 1: return v.x + kGuard * v.w;
            case 2: return kGuard * v.w - v.x;
            case 3: return v.y + kGuard * v.w;
        }
        return kGuard * v.w - v.y;
    };
    int outside = 0;
    for (int side = 0; side < 5; ++side) {
        const int n = !(distance(a, side) >= 0) + !(distance(b, side) >= 0) + !(distance(c, side) >= 0);
        if (n == 3) return;
        if (n) outside |= 1 << side;
    }
    if (!outside) return flat(a, b, c, cull);
    Vertex now[16] = {a, b, c}, next[16];
    int n = 3;
    for (int side = 0; side < 5; ++side) {
        if (!(outside & 1 << side) && side == 0) continue;
        int m = 0;
        for (int i = 0; i < n; ++i) {
            const Vertex &p = now[i], &q = now[(i + 1) % n];
            const double dp = distance(p, side), dq = distance(q, side);
            if (dp >= 0) next[m++] = p;
            if ((dp >= 0) == (dq >= 0)) continue;
            const double t = dp / (dp - dq);
            Vertex& v = next[m++];
            v.x = p.x + (q.x - p.x) * t, v.y = p.y + (q.y - p.y) * t, v.z = p.z + (q.z - p.z) * t, v.w = p.w + (q.w - p.w) * t;
            for (int k = 0; k < 7; ++k) {
                for (int j = 0; j < 4; ++j) v.at[k][j] = p.at[k][j] + (q.at[k][j] - p.at[k][j]) * static_cast<float>(t);
            }
        }
        n = m;
        std::copy(next, next + n, now);
        if (n < 3) return;
    }
    for (int i = 1; i + 1 < n; ++i) flat(now[0], now[i], now[i + 1], cull);
}

void Painter::flat(const Vertex& a, const Vertex& b, const Vertex& c, bool cull) {
    const Vertex* const v[3] = {&a, &b, &c};
    Triangle t;
    double px[3], py[3], pz[3], iw[3];
    for (int i = 0; i < 3; ++i) {
        iw[i] = 1 / v[i]->w;
        px[i] = v[i]->x * iw[i], py[i] = v[i]->y * iw[i], pz[i] = v[i]->z * iw[i];
        if (!(std::fabs(px[i]) <= kGuard * 2) || !(std::fabs(py[i]) <= kGuard * 2) || !std::isfinite(pz[i])) return;
        t.x[i] = static_cast<int>(std::floor(px[i] * kSub + 0.5)), t.y[i] = static_cast<int>(std::floor(py[i] * kSub + 0.5));
        px[i] = static_cast<double>(t.x[i]) / kSub, py[i] = static_cast<double>(t.y[i]) / kSub;
    }
    const int64_t area = static_cast<int64_t>(t.x[1] - t.x[0]) * (t.y[2] - t.y[0]) - static_cast<int64_t>(t.y[1] - t.y[0]) * (t.x[2] - t.x[0]);
    if (!area) return;
    if (cull && reg(0x0308)) {
        // y points down, so a positive area turns clockwise on the screen
        const bool front = (area > 0) == (reg(0x03A0) == 0x900);
        const u32 which = reg(0x039C);
        if (which == 0x408 || which == (front ? 0x404u : 0x405u)) return;
    }
    t.sign = area > 0 ? 1 : -1;
    t.left = std::max(left_, std::min({t.x[0], t.x[1], t.x[2]}) >> 4), t.right = std::min(right_, (std::max({t.x[0], t.x[1], t.x[2]}) >> 4) + 1);
    t.top = std::max(top_, std::min({t.y[0], t.y[1], t.y[2]}) >> 4), t.bottom = std::min(bottom_, (std::max({t.y[0], t.y[1], t.y[2]}) >> 4) + 1);
    if (t.left >= t.right || t.top >= t.bottom) return;
    area_ += static_cast<u64>(t.right - t.left) * static_cast<u64>(t.bottom - t.top);

    const double x1 = px[1] - px[0], y1 = py[1] - py[0], x2 = px[2] - px[0], y2 = py[2] - py[0], over = 1 / (x1 * y2 - x2 * y1);
    const auto plane = [&](double v0, double v1, double v2, double& dx, double& dy) {
        const double e = v1 - v0, f = v2 - v0;
        dx = (e * y2 - f * y1) * over, dy = (f * x1 - e * x2) * over;
    };
    plane(pz[0], pz[1], pz[2], t.zx, t.zy);
    t.z = pz[0];
    double dx, dy;
    plane(iw[0], iw[1], iw[2], dx, dy);
    t.w = static_cast<float>(iw[0]), t.wx = static_cast<float>(dx), t.wy = static_cast<float>(dy);
    for (int n = 0; n < 7; ++n) {
        for (int k = 0; k < 4; ++k) {
            const double v0 = v[0]->at[n][k] * iw[0];
            plane(v0, v[1]->at[n][k] * iw[1], v[2]->at[n][k] * iw[2], dx, dy);
            t.base[n][k] = static_cast<float>(v0), t.right_by[n][k] = static_cast<float>(dx), t.down_by[n][k] = static_cast<float>(dy);
        }
    }
    triangles_.push_back(t);
}

// As OpenGL's: as many pixels thick as the register says, measured along the shorter direction.
void Painter::line(const Vertex& a, const Vertex& b) {
    if (!(a.w > 0) || !(b.w > 0)) return;
    const double half = std::max(reg(0x0380) / 8.0, 1.0) / 2;
    const bool flat_line = std::fabs(b.x / b.w - a.x / a.w) >= std::fabs(b.y / b.w - a.y / a.w);
    Vertex v[4] = {a, b, b, a};
    for (int i = 0; i < 4; ++i) (flat_line ? v[i].y : v[i].x) += (i < 2 ? -half : half) * v[i].w;
    corner(v[0], v[1], v[2], false), corner(v[0], v[2], v[3], false);
}

void Painter::point(const Vertex& a) {
    if (!(a.w > 0)) return;
    const double half = std::max(reg(0x043C) / 8.0, 1.0) / 2 * a.w;
    Vertex v[4] = {a, a, a, a};
    for (int i = 0; i < 4; ++i) v[i].x += i == 1 || i == 2 ? half : -half, v[i].y += i >= 2 ? half : -half;
    corner(v[0], v[1], v[2], false), corner(v[0], v[2], v[3], false);
}

namespace {

void change_stencil(const Pipe& p, u32 op, u8* depth_at) {
    const u32 have = load(depth_at), was = have & 255;
    u32 s = was;
    switch (op) {
        case 0: s = 0; break;
        case 0x1E01: s = p.stencil_ref; break;
        case 0x1E02: s += s < 255; break;
        case 0x1E03: s -= s > 0; break;
        case 0x150A: s ^= 255; break;
        case 0x8507: s = (s + 1) & 255; break;
        case 0x8508: s = (s - 1) & 255; break;
        default: return;
    }
    const u32 v = (have & ~255u) | (s & p.stencil_mask) | (was & ~p.stencil_mask);
    memcpy(depth_at, &v, 4);
}

// Where a unit reads if not where its own coordinates say (tests/nv2a/picture.h, place()): moved by another unit's texel, or two dot products with one.
// The steps are for a pixel beside this one.
void place(const Pipe& p, int u, const f4 at[7], const f4 by[7], float step, float over_w, float uv[2]) {
    const auto own = [&](int n) {
        const f4 v = at[T0 + n], there = v + by[T0 + n] * step;
        return there * (v[3] / (there[3] * over_w));  // over_w goes as the fourth coordinate does: that one is the same on the whole triangle
    };
    const auto texel_of = [&](int n) {
        const Unit& from = p.unit[n];
        const f4 v = at[T0 + n] + by[T0 + n] * step;
        return look_up(from, 0, v[0] / v[3] * (from.linear ? 1 / from.w : 1), v[1] / v[3] * (from.linear ? 1 / from.h : 1), from.near_smooth);
    };
    const Unit& unit = p.unit[u];
    if (unit.mode == kBent) {
        const f4 t = texel_of(unit.from), v = own(u);
        const u32 has = p.unit[unit.from].is_signed;
        const float du = has >> 2 & 1 ? t[2] : to_signed(t[2]), dv = has >> 1 & 1 ? t[1] : to_signed(t[1]);
        // The registers are 00, 01, 11, 10
        uv[0] = v[0] + unit.bend[0] * du + unit.bend[3] * dv, uv[1] = v[1] + unit.bend[1] * du + unit.bend[2] * dv;
        return;
    }
    for (int i = 0; i < 2; ++i) {
        const int n = u - 1 + i;
        const f4 t = texel_of(p.unit[n].from), v = own(n);
        uv[i] = 0;
        for (int k = 0; k < 3; ++k) uv[i] += v[k] * (t[k] * 255 - 128) / 127;
    }
}

// A color as it lands on the surface: blended, by the logic operation, and only the channels that are written.
u32 mixed(const Pipe& p, const int color[4], u32 have) {
    int bytes[4] = {color[0], color[1], color[2], color[3]};
    if (p.blend) {
        const f4 s = f4{static_cast<float>(bytes[0]), static_cast<float>(bytes[1]), static_cast<float>(bytes[2]), static_cast<float>(bytes[3])} / 255.0f;
        const f4 d = unpack(have);
        f4 fs, fd, v;
        factor(p.source, s, d, p.blend_color, fs), factor(p.target, s, d, p.blend_color, fd);
        switch (p.equation) {
            case 0x8007: for (int i = 0; i < 4; ++i) v[i] = std::min(s[i], d[i]); break;
            case 0x8008: for (int i = 0; i < 4; ++i) v[i] = std::max(s[i], d[i]); break;
            case 0x800A: v = s * fs - d * fd; break;
            case 0x800B: v = d * fd - s * fs; break;
            default: v = s * fs + d * fd;
        }
        for (int i = 0; i < 4; ++i) bytes[i] = static_cast<int>((v[i] > 0 ? (v[i] < 1 ? v[i] : 1) : 0) * 255 + 0.5f);
    }
    u32 v = argb(static_cast<u32>(bytes[3]), static_cast<u32>(bytes[0]), static_cast<u32>(bytes[1]), static_cast<u32>(bytes[2]));
    if (p.logic) {
        const u32 s = v, e = have;
        const u32 results[16] = {0, s & e, s & ~e, s, ~s & e, e, s ^ e, s | e, ~(s | e), ~(s ^ e), ~e, s | ~e, ~s, ~s | e, ~(s & e), ~0u};
        v = results[p.logic_op];
    }
    return (v & ~p.keep) | (have & p.keep);
}

// One pixel that is inside. False: nothing changed.
bool shade_pixel(const Pipe& p, const f4 at[7], const f4 by_x[7], const f4 by_y[7], float over_w, u32 depth, u8* color, u8* depth_at, Judge::Count* count) {
    const u32 have_depth = depth_at ? load(depth_at) : 0;
    if (p.stencil && !passes(p.stencil_func, p.stencil_ref & p.stencil_look, have_depth & p.stencil_look)) return false;
    const bool hidden = p.depth_test && !passes(p.depth_func, depth, have_depth >> 8);
    if (hidden && (!p.stencil || p.stencil_hidden == 0x1E00)) return false;
    f4 r[16] = {};
    const float w = 1 / over_w;
    r[3] = p.fog_color;
    if (p.fog) {
        const float f = p.fog_bias + p.fog_scale * (at[FOG][0] * w) - 1;
        r[3][3] = f > 0 ? (f < 1 ? f : 1) : 0;
    }
    if (p.used & 1) r[4] = pick(at[D0] * w, 0, 1);
    if (p.used & 2) r[5] = pick(at[D1] * w, 0, 1);
    for (int u = 0; u < 4; ++u) {
        if (!p.stage_on[u]) {
            r[8 + u][3] = 1;
            continue;
        }
        const Unit& unit = p.unit[u];
        if (unit.mode != kPlain) {
            const float sx = unit.linear ? 1 / unit.w : 1, sy = unit.linear ? 1 / unit.h : 1;
            float uv[2], x[2], y[2];
            place(p, u, at, by_x, 0, over_w, uv);
            x[0] = y[0] = uv[0], x[1] = y[1] = uv[1];
            if (unit.needs_level) place(p, u, at, by_x, 1, over_w, x), place(p, u, at, by_y, 1, over_w, y);
            r[8 + u] = sample(unit, uv[0] * sx, uv[1] * sy, (x[0] - uv[0]) * sx, (x[1] - uv[1]) * sy, (y[0] - uv[0]) * sx, (y[1] - uv[1]) * sy);
            continue;
        }
        const f4 v = at[T0 + u];
        const float q = 1 / v[3], sx = unit.linear ? 1 / unit.w : 1, sy = unit.linear ? 1 / unit.h : 1, s = v[0] * q, t = v[1] * q;
        const f4 dx = by_x[T0 + u], dy = by_y[T0 + u];
        r[8 + u] = sample(unit, s * sx, t * sy, (dx[0] - s * dx[3]) * q * sx, (dx[1] - t * dx[3]) * q * sy,
                          (dy[0] - s * dy[3]) * q * sx, (dy[1] - t * dy[3]) * q * sy);
    }
    Judge::Pixel gx = {};
    if (count) {
        // Else a compare for equality would hardly ever hold here, and GX's would
        for (const int i : {4, 5, 8, 9, 10, 11}) r[i] = in_steps(r[i]);
        gx = p.judge->pixel(r + 8, r + 4);
        if (p.fog) {
            for (int i = 0; i < 3; ++i) gx.color[i] = static_cast<int>(static_cast<float>(gx.color[i]) * r[3][3] + r[3][i] * 255 * (1 - r[3][3]) + 0.5f);
        }
    }
    for (int i = 0; i < p.stages; ++i) run_stage(p.stage[i], r, count);
    r[1] = p.fc0, r[2] = p.fc1;
    r[15] = color_of(r, p.last[4]) * color_of(r, p.last[5]);
    r[15][3] = 0;
    const f4 a = color_of(r, p.last[0]);
    f4 out = a * color_of(r, p.last[1]) + (1 - a) * color_of(r, p.last[2]) + color_of(r, p.last[3]);
    out[3] = alpha_of(r, p.last[6]);
    int bytes[4];
    for (int i = 0; i < 4; ++i) bytes[i] = static_cast<int>((out[i] > 0 ? (out[i] < 1 ? out[i] : 1) : 0) * 255 + 0.5f);
    bool shown = !p.alpha_test || passes(p.alpha_func, static_cast<u32>(bytes[3]), p.alpha_ref);
    if (count && !hidden && (shown || gx.pass)) {
        const u32 have = from_surface(p.format, color), ours = shown ? mixed(p, bytes, have) : have, theirs = gx.pass ? mixed(p, gx.color, have) : have;
        const u8 a[4] = {static_cast<u8>(ours >> 16), static_cast<u8>(ours >> 8), static_cast<u8>(ours)};
        const u8 b[4] = {static_cast<u8>(theirs >> 16), static_cast<u8>(theirs >> 8), static_cast<u8>(theirs)};
        p.judge->count(*count, a, b, gx, shown != gx.pass);
    }
    if (count && p.judge->draws) shown = gx.pass, std::copy(gx.color, gx.color + 4, bytes);
    if (!shown) return false;
    if (hidden) {
        change_stencil(p, p.stencil_hidden, depth_at);
        return false;
    }
    if (p.depth_write) {
        const u32 v = depth << 8 | (have_depth & 255);
        memcpy(depth_at, &v, 4);
    }
    if (p.stencil) change_stencil(p, p.stencil_seen, depth_at);
    if (p.keep == ~0u) return true;
    to_surface(p.format, color, mixed(p, bytes, p.blend || p.logic || p.keep ? from_surface(p.format, color) : 0));
    return true;
}

}  // namespace

void Painter::draw(u32 primitive) {
    ++draw_number_;
    if (textures_.size() > 400) {
        for (auto it = textures_.begin(); it != textures_.end();) it = draw_number_ - it->second.used > 2000 ? textures_.erase(it) : std::next(it);
    }
    if (code_old_) decode();
    vertices_.clear();
    if (!immediate_.empty()) {
        vertices_ = immediate_;
    } else {
        std::map<u32, u32> seen;
        for (const u32 index : indices_) {
            const auto [it, fresh] = seen.emplace(index, static_cast<u32>(vertices_.size()));
            if (!fresh) {
                const Vertex again = vertices_[it->second];
                vertices_.push_back(again);
                continue;
            }
            float in[16][4];
            if (!fetch(index, in)) return;
            shade(in, vertices_.emplace_back());
        }
    }
    Pipe p;
    triangles_.clear();
    area_ = 0;
    if (!ready(p)) return;
    const std::vector<Vertex>& v = vertices_;
    const size_t n = v.size();
    switch (primitive) {
        case 1: for (size_t i = 0; i < n; ++i) point(v[i]); break;
        case 2: for (size_t i = 0; i + 1 < n; i += 2) line(v[i], v[i + 1]); break;
        case 3:
        case 4:
            for (size_t i = 0; i + 1 < n; ++i) line(v[i], v[i + 1]);
            if (primitive == 3 && n > 2) line(v[n - 1], v[0]);
            break;
        case 5: for (size_t i = 0; i + 2 < n; i += 3) corner(v[i], v[i + 1], v[i + 2], true); break;
        case 6: for (size_t i = 0; i + 2 < n; ++i) corner(v[i + (i & 1)], v[i + !(i & 1)], v[i + 2], true); break;
        case 7:
        case 10: for (size_t i = 1; i + 1 < n; ++i) corner(v[0], v[i], v[i + 1], true); break;
        case 8: for (size_t i = 0; i + 3 < n; i += 4) corner(v[i], v[i + 1], v[i + 2], true), corner(v[i], v[i + 2], v[i + 3], true); break;
        case 9: for (size_t i = 0; i + 3 < n; i += 2) corner(v[i], v[i + 1], v[i + 3], true), corner(v[i], v[i + 3], v[i + 2], true); break;
        default: note("a primitive that the model doesn't know");
    }
    if (triangles_.empty()) return;

    int first = bottom_, last = top_;
    for (const Triangle& t : triangles_) first = std::min(first, t.top), last = std::max(last, t.bottom);
    const unsigned bands = static_cast<unsigned>((last - 1) / kBand - first / kBand + 1);
    p.judge = judge && judging && drawing && judge->begin(reg_) ? judge : nullptr;
    std::vector<Judge::Count> judged(p.judge ? bands : 0);
    std::vector<u64> done(bands);
    const auto band = [&](unsigned which) {
        const int from = (first / kBand + static_cast<int>(which)) * kBand, to = from + kBand;
        u64 count = 0;
        for (const Triangle& t : triangles_) {
            for (int y = std::max(from, t.top); y < std::min(to, t.bottom); ++y) {
                // The three edges at the first pixel's middle. A pixel on an edge belongs to the triangle that has it above or left.
                int64_t e[3], step[3];
                for (int i = 0; i < 3; ++i) {
                    const int a = (i + 1) % 3, b = (i + 2) % 3;
                    const int64_t ex = (t.x[b] - t.x[a]) * t.sign, ey = (t.y[b] - t.y[a]) * t.sign;
                    e[i] = ex * (y * kSub + kSub / 2 - t.y[a]) - ey * (t.left * kSub + kSub / 2 - t.x[a]);
                    step[i] = -ey * kSub;
                    if (!(ey < 0 || (ey == 0 && ex > 0))) --e[i];
                }
                // Where the row begins and ends inside
                int l = t.left, r = t.right;
                for (int i = 0; i < 3; ++i) {
                    if (step[i] == 0) {
                        if (e[i] < 0) r = l;
                    } else if (step[i] > 0) {
                        if (e[i] < 0) l = std::max(l, t.left + static_cast<int>(std::min<int64_t>((-e[i] + step[i] - 1) / step[i], 1 << 20)));
                    } else {
                        r = e[i] < 0 ? l : std::min(r, t.left + static_cast<int>(std::min<int64_t>(e[i] / -step[i], 1 << 20)) + 1);
                    }
                }
                if (l >= r) continue;
                const float dy = static_cast<float>(y * kSub + kSub / 2 - t.y[0]) / kSub;
                u8* const color = p.across ? p.color : p.color + static_cast<u32>(y) * p.color_pitch;
                u8* const depth = p.depth ? p.depth + static_cast<u32>(y) * p.depth_pitch : nullptr;
                for (int x = l; x < r; ++x) {
                    const float dx = static_cast<float>(x * kSub + kSub / 2 - t.x[0]) / kSub;
                    double z = t.z + t.zx * dx + t.zy * dy;
                    if (z < p.depth_least || z > p.depth_most) {
                        if (!p.depth_clamp) continue;
                        z = z < p.depth_least ? p.depth_least : p.depth_most;
                    }
                    const u32 deep = z > 0 ? z < 16777215 ? static_cast<u32>(z + 0.5) : 16777215 : 0;
                    f4 at[7];
                    for (int i = 0; i < 7; ++i) {
                        if (p.used >> i & 1) at[i] = t.base[i] + t.right_by[i] * dx + t.down_by[i] * dy;
                    }
                    count += shade_pixel(p, at, t.right_by, t.down_by, t.w + t.wx * dx + t.wy * dy, deep, color + (p.across ? swizzled(static_cast<u32>(x), static_cast<u32>(y), p.across, p.down) : static_cast<u32>(x)) * bytes_of(p.format), depth ? depth + x * 4 : nullptr,
                                         p.judge ? &judged[which] : nullptr);
                }
            }
        }
        done[which] = count;
    };
    if (area_ < 4096) {
        for (unsigned i = 0; i < bands; ++i) band(i);
    } else {
        workers_.each(bands, band);
    }
    if (judge && judging && drawing) judge->end(judged, std::accumulate(done.begin(), done.end(), u64{0}));
    for (const u64 n_pixels : done) pixels += n_pixels, counted += counting ? n_pixels : 0;
}

}  // namespace painter

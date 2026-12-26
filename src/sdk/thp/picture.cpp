// SPDX-License-Identifier: GPL-3.0-or-later
//
// A picture of a movie: baseline JPEG, 8 bits, three components, color at half size each way. THP differs from the standard in two
// things: the coded data has no 00 after an FF, and a restart interval ends at the next whole byte without a marker.
//
// The coefficients go straight into floats that already hold the quantizer and the first factors of the transform (Arai, Agui and
// Nakajima's, which is also what the Wii used), so a picture comes out as it did there, to a rounding step. Four columns at a time in
// SSE; other computers run the same operations one by one and get the same bits.
#include "sdk/thp/picture.h"

#if defined(__i386__) && defined(__SSE__)
#define GXB_THP_SSE 1
#include <xmmintrin.h>
#endif

namespace gxb::thp {
namespace {

using u8 = unsigned char;
using u16 = unsigned short;
using u32 = unsigned int;

// --- four numbers at once ------------------------------------------------------------------------------------------------------

#if GXB_THP_SSE
struct Four { __m128 v; };
inline Four load(const float* p) { return {_mm_load_ps(p)}; }
inline void store(float* p, Four a) { _mm_store_ps(p, a.v); }
inline Four operator+(Four a, Four b) { return {_mm_add_ps(a.v, b.v)}; }
inline Four operator-(Four a, Four b) { return {_mm_sub_ps(a.v, b.v)}; }
inline Four operator*(Four a, float b) { return {_mm_mul_ps(a.v, _mm_set1_ps(b))}; }
inline void turn(Four& a, Four& b, Four& c, Four& d) { _MM_TRANSPOSE4_PS(a.v, b.v, c.v, d.v); }

// To the nearest whole number, held at 0 and 255. Assembly, because this compiler's MMX intrinsics want SSE2.
inline void put(u8* to, Four a) {
    int whole;
    __asm__("cvtps2pi %1, %%mm0\n\tmovhlps %1, %1\n\tcvtps2pi %1, %%mm1\n\tpackssdw %%mm1, %%mm0\n\tpackuswb %%mm0, %%mm0\n\tmovd %%mm0, %0"
            : "=r"(whole), "+x"(a.v) : : "mm0", "mm1");
    __builtin_memcpy(to, &whole, 4);
}
inline void put_same(u8* to, int pitch, float value) {
    int whole = _mm_cvtss_si32(_mm_set_ss(value));
    whole = (whole < 0 ? 0 : whole > 255 ? 255 : whole) * 0x01010101;
    for (int y = 0; y < 8; ++y, to += pitch) {
        __builtin_memcpy(to, &whole, 4);
        __builtin_memcpy(to + 4, &whole, 4);
    }
}
inline void leave() { __asm__("emms"); }  // so that the thread may use the old floating point unit again
#else
struct Four { float v[4]; };
inline Four load(const float* p) { return {{p[0], p[1], p[2], p[3]}}; }
inline void store(float* p, Four a) { for (int i = 0; i < 4; ++i) p[i] = a.v[i]; }
inline Four operator+(Four a, Four b) { for (int i = 0; i < 4; ++i) a.v[i] += b.v[i]; return a; }
inline Four operator-(Four a, Four b) { for (int i = 0; i < 4; ++i) a.v[i] -= b.v[i]; return a; }
inline Four operator*(Four a, float b) { for (int i = 0; i < 4; ++i) a.v[i] *= b; return a; }
inline void turn(Four& a, Four& b, Four& c, Four& d) {
    Four* const rows[4] = {&a, &b, &c, &d};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < i; ++j) {
            const float t = rows[i]->v[j];
            rows[i]->v[j] = rows[j]->v[i], rows[j]->v[i] = t;
        }
    }
}
inline u8 whole(float f) {
    if (!(f > 0)) return 0;
    if (f >= 255) return 255;
    const int low = static_cast<int>(f);  // to the nearest, halves to the even one, as the chip does
    const float rest = f - static_cast<float>(low);
    return static_cast<u8>(low + (rest > 0.5f || (rest == 0.5f && (low & 1))));
}
inline void put(u8* to, Four a) { for (int i = 0; i < 4; ++i) to[i] = whole(a.v[i]); }
inline void put_same(u8* to, int pitch, float value) {
    for (int y = 0; y < 8; ++y, to += pitch) __builtin_memset(to, whole(value), 8);
}
inline void leave() {}
#endif

// --- the transform ------------------------------------------------------------------------------------------------------------

// Eight values of each of four columns. kHalf: the last four are zero.
template <bool kHalf>
inline void columns(Four* x) {
    Four t0, t1, t2, t3, t4, t5, t6, t7;
    if (kHalf) {
        const Four turned = x[2] * 1.414213562f - x[2];
        t0 = x[0] + x[2], t3 = x[0] - x[2];
        t1 = x[0] + turned, t2 = x[0] - turned;
        const Four z5 = (x[1] - x[3]) * 1.847759065f;
        t7 = x[1] + x[3];
        t5 = (x[1] - x[3]) * 1.414213562f;
        t4 = x[1] * 1.082392200f - z5;
        t6 = x[3] * 2.613125930f + z5;
    } else {
        const Four a = x[0] + x[4], b = x[0] - x[4], c = x[2] + x[6];
        const Four turned = (x[2] - x[6]) * 1.414213562f - c;
        t0 = a + c, t3 = a - c;
        t1 = b + turned, t2 = b - turned;
        const Four z13 = x[5] + x[3], z10 = x[5] - x[3], z11 = x[1] + x[7], z12 = x[1] - x[7];
        const Four z5 = (z10 + z12) * 1.847759065f;
        t7 = z11 + z13;
        t5 = (z11 - z13) * 1.414213562f;
        t4 = z12 * 1.082392200f - z5;
        t6 = z5 - z10 * 2.613125930f;
    }
    t6 = t6 - t7;
    t5 = t5 - t6;
    t4 = t4 + t5;
    x[0] = t0 + t7, x[7] = t0 - t7;
    x[1] = t1 + t6, x[6] = t1 - t6;
    x[2] = t2 + t5, x[5] = t2 - t5;
    x[4] = t3 + t4, x[3] = t3 - t4;
}

// `block` lies on its side, so that turning it once is enough. kSmall: nothing outside the first four rows and columns.
template <bool kSmall>
void transform(const float* block, u8* to, int pitch) {
    alignas(16) float half[64];
    for (int side = 0; side < (kSmall ? 1 : 2); ++side) {
        Four x[8];
        for (int i = 0; i < (kSmall ? 4 : 8); ++i) x[i] = load(block + i * 8 + side * 4);
        columns<kSmall>(x);
        turn(x[0], x[1], x[2], x[3]);
        turn(x[4], x[5], x[6], x[7]);
        for (int i = 0; i < 4; ++i) {
            store(half + (side * 4 + i) * 8, x[i]);
            store(half + (side * 4 + i) * 8 + 4, x[4 + i]);
        }
    }
    for (int side = 0; side < 2; ++side) {
        Four x[8];
        for (int i = 0; i < (kSmall ? 4 : 8); ++i) x[i] = load(half + i * 8 + side * 4);
        columns<kSmall>(x);
        for (int i = 0; i < 8; ++i) put(to + i * pitch + side * 4, x[i]);
    }
}

// --- the code -----------------------------------------------------------------------------------------------------------------

constexpr int kQuick = 9;  // bits that one look at a table settles

struct Table {
    // By the next bits: how many of them the code takes, and its value << 8. 0: a longer code. Where the number after the code fits
    // too, it is in the top half, and its bits are counted.
    int quick[1 << kQuick];
    u32 limit[17];           // of codes of 10 bits and more: the first that is longer, as 16 bits from the left
    int offset[17];          // from such a code to its value
    u8 values[256];
};
struct Work {
    alignas(16) float block[64];
    float quantizers[3][64];  // in the order of the file
    Table tables[4];          // number * 2, + 1 for all but the first coefficient
};
static_assert(sizeof(Work) <= kPictureWork);

// The first bits of the code are the top ones of `hold`. Past the end come zeros, which are counted.
struct Bits {
    const u8 *at, *end;
    u32 hold = 0;
    int have = 0, past = 0;

    void more() {
        u32 two = 0;
        if (end - at >= 2) two = static_cast<u32>(at[0] << 8 | at[1]), at += 2;
        else if (end != at) two = static_cast<u32>(*at++ << 8), past += 8;
        else past += 16;
        hold |= two << (16 - have);
        have += 16;
    }
    void drop(int n) { hold <<= n, have -= n; }
    bool cut() const { return past > have; }
};

__attribute__((noinline)) int long_symbol(u32 code, const Table& t, int* length) {
    for (int n = kQuick + 1; n <= 16; ++n) {
        if (code >= t.limit[n]) continue;
        *length = n;
        return t.values[(static_cast<int>(code >> (16 - n)) + t.offset[n]) & 255];
    }
    return -1;
}
// The next code's value, or -1
__attribute__((always_inline)) inline int symbol(Bits& bits, const Table& t) {
    if (bits.have < 16) bits.more();
    const int quick = t.quick[bits.hold >> (32 - kQuick)];
    if (quick) return bits.drop(quick & 255), quick >> 8;
    int length;
    const int value = long_symbol(bits.hold >> 16, t, &length);
    if (value >= 0) bits.drop(length);
    return value;
}
// The next n bits, 1 to 15: a number whose first bit says whether it is above zero
__attribute__((always_inline)) inline int number(Bits& bits, int n) {
    if (bits.have < n) bits.more();
    const int v = static_cast<int>(bits.hold >> (32 - n));
    const int sign = static_cast<int>(bits.hold) >> 31;
    bits.drop(n);
    return v + ((1 - (1 << n)) & ~sign);
}

// Where the coefficients go, lying on their side
constexpr u8 kPlace[64] = {0,  8,  1,  2,  9,  16, 24, 17, 10, 3,  4,  11, 18, 25, 32, 40, 33, 26, 19, 12, 5,  6,
                           13, 20, 27, 34, 41, 48, 56, 49, 42, 35, 28, 21, 14, 7,  15, 22, 29, 36, 43, 50, 57, 58,
                           51, 44, 37, 30, 23, 31, 38, 45, 52, 59, 60, 53, 46, 39, 47, 54, 61, 62, 55, 63};
constexpr int kSmallEnd = 10;  // the first ten lie in the first four rows and columns

// --- the headers --------------------------------------------------------------------------------------------------------------

bool read_tables(Work& w, const u8* at, const u8* end, u32& have) {
    while (at != end) {
        if (end - at < 17) return false;
        const int number = *at & 15, kind = *at >> 4;
        if (number > 1 || kind > 1) return false;
        Table& t = w.tables[number * 2 + kind];
        const u8* const counts = at;
        at += 17;
        __builtin_memset(t.quick, 0, sizeof t.quick);
        u32 code = 0;
        int all = 0;
        for (int length = 1; length <= 16; ++length) {
            const int n = counts[length];
            if (n > 256 - all || n > end - at || code + static_cast<u32>(n) > 1u << length) return false;
            t.offset[length] = all - static_cast<int>(code);
            for (int i = 0; i < n; ++i, ++code) {
                const u8 value = t.values[all++] = *at++;
                if (kind ? (value & 15) > 10 : value > 11) return false;
                if (length > kQuick) continue;
                const int rest = kQuick - length;
                for (u32 j = code << rest; j < (code + 1) << rest; ++j) t.quick[j] = value << 8 | length;
            }
            t.limit[length] = code << (16 - length);
            code <<= 1;
        }
        for (int i = 0; kind && i < 1 << kQuick; ++i) {
            const int length = t.quick[i] & 255, n = t.quick[i] >> 8 & 15;
            if (!n || length + n > kQuick) continue;
            const int v = i >> (kQuick - length - n) & ((1 << n) - 1);
            t.quick[i] += (v >> (n - 1) ? v : v + 1 - (1 << n)) * 65536 + n;
        }
        have |= 1u << (number * 2 + kind);
    }
    return true;
}

bool read_quantizers(Work& w, const u8* at, const u8* end, u32& have) {
    static constexpr float kScale[8] = {1.0f, 1.387039845f, 1.306562965f, 1.175875602f, 1.0f, 0.785694958f, 0.541196100f, 0.275899379f};
    while (at != end) {
        if (end - at < 65 || *at > 2) return false;
        const int number = *at++;
        for (int i = 0; i < 64; ++i) w.quantizers[number][i] = static_cast<float>(*at++) * kScale[kPlace[i] >> 3] * kScale[kPlace[i] & 7] * 0.125f;
        have |= 1u << number;
    }
    return true;
}

struct Component {
    u8 id, quantizer, dc, ac;
    int last;
};

// A block of 8 x 8, or false when its code makes no sense
bool block(Work& w, Bits& all, Component& c, u8* to, int pitch) {
    Bits bits = all;  // in registers
    float* const b = w.block;
    const float* const q = w.quantizers[c.quantizer];
    const int size = symbol(bits, w.tables[c.dc]);
    if (size < 0) return false;
    if (size) c.last = static_cast<short>(c.last + number(bits, size));
    // The Wii rounds down. This rounds to the nearest, of half a step less.
    const float first = static_cast<float>(c.last) * q[0] + 127.5f;
    int end = 0;
    const Table& t = w.tables[c.ac];
    for (int k = 1; k < 64; ++k) {
        if (bits.have < 16) bits.more();
        const int quick = t.quick[bits.hold >> (32 - kQuick)];
        int value = quick >> 16;
        if (value) {
            bits.drop(quick & 255);
            k += quick >> 12 & 15;
        } else {
            const int s = symbol(bits, t);
            if (s < 0) return false;
            k += s >> 4;
            if (!(s & 15)) {
                if (s != 0xF0) break;
                continue;
            }
            value = number(bits, s & 15);
        }
        if (k > 63) return false;
        b[kPlace[k]] = static_cast<float>(value) * q[k];
        end = k;
    }
    all = bits;
    if (!end) return put_same(to, pitch, first), true;
    b[0] = first;
    if (end < kSmallEnd) transform<true>(b, to, pitch);
    else transform<false>(b, to, pitch);
    __builtin_memset(b, 0, sizeof w.block);
    return true;
}

const char* scan(Work& w, Bits bits, Component* c, int width, int height, int interval, const Planes& to) {
    __builtin_memset(w.block, 0, sizeof w.block);
    int left = interval;
    for (int y = 0; y < height; y += 16) {
        u8* luma = to.y + y * to.y_pitch;
        u8* u = to.u + y / 2 * to.c_pitch;
        u8* v = to.v + y / 2 * to.c_pitch;
        for (int x = 0; x < width; x += 16, luma += 16, u += 8, v += 8) {
            if (interval && !left--) {
                bits.drop(bits.have & 7);
                c[0].last = c[1].last = c[2].last = 0;
                left = interval - 1;
            }
            if (!block(w, bits, c[0], luma, to.y_pitch) || !block(w, bits, c[0], luma + 8, to.y_pitch) ||
                !block(w, bits, c[0], luma + 8 * to.y_pitch, to.y_pitch) || !block(w, bits, c[0], luma + 8 * to.y_pitch + 8, to.y_pitch) ||
                !block(w, bits, c[1], u, to.c_pitch) || !block(w, bits, c[2], v, to.c_pitch))
                return "a code that isn't in its table";
            if (bits.cut()) return "it ends too early";
        }
    }
    return nullptr;
}

}  // namespace

const char* decode_picture(const u8* file, unsigned size, int width, int height, const Planes& to, void* work) {
    Work& w = *static_cast<Work*>(work);
    const u8 *at = file, *const end = file + size;
    if (size < 4 || at[0] != 0xFF || at[1] != 0xD8) return "it isn't a picture";
    at += 2;
    Component c[3] = {};
    u32 tables = 0, quantizers = 0;
    int interval = 0;
    bool frame = false;
    for (;;) {
        if (end - at < 4 || at[0] != 0xFF) return "a header is missing";
        const u8 marker = at[1];
        if (marker == 0xFF) {
            ++at;
            continue;
        }
        const int length = at[2] << 8 | at[3];
        if (length < 2 || length > end - at - 2) return "a header is longer than the picture";
        const u8 *const data = at + 4, *const after = at + 2 + length;
        at = after;
        switch (marker) {
            case 0xC4:
                if (!read_tables(w, data, after, tables)) return "a table of codes is wrong";
                break;
            case 0xDB:
                if (!read_quantizers(w, data, after, quantizers)) return "a quantizer is wrong";
                break;
            case 0xDD:
                if (after - data < 2) return "a header is too short";
                interval = data[0] << 8 | data[1];
                break;
            case 0xC0: {
                if (after - data < 15 || data[0] != 8 || data[5] != 3) return "it isn't a picture of the kind that movies have";
                if ((data[1] << 8 | data[2]) != height || (data[3] << 8 | data[4]) != width) return "it has another size than the movie";
                for (int i = 0; i < 3; ++i) {
                    c[i].id = data[6 + i * 3], c[i].quantizer = data[8 + i * 3];
                    if (data[7 + i * 3] != (i ? 0x11 : 0x22) || c[i].quantizer > 2) return "it isn't a picture of the kind that movies have";
                }
                frame = true;
                break;
            }
            case 0xDA: {
                if (!frame || after - data < 10 || data[0] != 3) return "its parts are out of order";
                for (int i = 0; i < 3; ++i) {
                    const int dc = data[2 + i * 2] >> 4, ac = data[2 + i * 2] & 15;
                    if (data[1 + i * 2] != c[i].id || dc > 1 || ac > 1) return "its parts are out of order";
                    c[i].dc = static_cast<u8>(dc * 2), c[i].ac = static_cast<u8>(ac * 2 + 1);
                    if (!(tables >> c[i].dc & tables >> c[i].ac & quantizers >> c[i].quantizer & 1)) return "a table is missing";
                }
                const char* const wrong = scan(w, {after, end}, c, width, height, interval, to);
                leave();
                return wrong;
            }
            case 0xD8:
            case 0xD9: return "its parts are out of order";
            default:
                if (marker > 0xC0 && marker < 0xD0) return "it isn't a picture of the kind that movies have";
                break;  // notes, and what programs leave in pictures
        }
    }
}

}  // namespace gxb::thp

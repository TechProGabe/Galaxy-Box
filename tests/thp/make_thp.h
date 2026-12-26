/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Writes made-up THP movies, after docs/prep-tool.md and the headers of the SDK in Petari: a small JPEG encoder and a small encoder
 * for the sound. Slow, and the same on every computer. */
#ifndef GXB_TESTS_MAKE_THP_H
#define GXB_TESTS_MAKE_THP_H

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace make_thp {

using Bytes = std::vector<unsigned char>;

inline void be16(Bytes& b, unsigned v) { b.push_back((unsigned char)(v >> 8)), b.push_back((unsigned char)v); }
inline void be32(Bytes& b, unsigned v) { be16(b, v >> 16), be16(b, v & 0xFFFF); }
inline void put32(Bytes& b, size_t at, unsigned v) { for (int i = 0; i < 4; i++) b[at + i] = (unsigned char)(v >> (24 - i * 8)); }
inline unsigned get32(const Bytes& b, size_t at) { return (unsigned)b[at] << 24 | (unsigned)b[at + 1] << 16 | (unsigned)b[at + 2] << 8 | b[at + 3]; }

/* ---- pictures ---- */

struct Image {                 /* brightness, then the two colors at half size each way */
    int w = 0, h = 0;
    std::vector<unsigned char> y, u, v;
    Image() = default;
    Image(int width, int height) : w(width), h(height), y(w * h), u(w * h / 4), v(w * h / 4) {}
};

/* The standard's own example tables (ITU T.81, K.3), which nearly every encoder uses */
struct Codes {
    std::vector<unsigned char> counts, values;
    unsigned short code[256] = {};
    unsigned char length[256] = {};
    void number() {
        unsigned c = 0;
        size_t k = 0;
        for (int l = 1; l <= 16; l++, c <<= 1)
            for (int i = 0; i < counts[l - 1]; i++, c++, k++) code[values[k]] = (unsigned short)c, length[values[k]] = (unsigned char)l;
    }
};
inline Codes codes(int which) {        /* number * 2 + kind, as in the player */
    static const char* const text[4][2] = {
        {"00010501010101010100000000000000", "000102030405060708090a0b"},
        {"0002010303020403050504040000017d",
         "01020300041105122131410613516107227114328191a1082342b1c11552d1f02433627282090a161718191a25262728292a3435363738393a434445464748494a"
         "535455565758595a636465666768696a737475767778797a838485868788898a92939495969798999aa2a3a4a5a6a7a8a9aab2b3b4b5b6b7b8b9bac2c3c4c5c6c7"
         "c8c9cad2d3d4d5d6d7d8d9dae1e2e3e4e5e6e7e8e9eaf1f2f3f4f5f6f7f8f9fa"},
        {"00030101010101010101010000000000", "000102030405060708090a0b"},
        {"00020102040403040705040400010277",
         "0001020311040521310612415107617113223281081442 91a1b1c109233352f0156272d10a162434e125f11718191a262728292a35363738393a434445464748494a"
         "535455565758595a636465666768696a737475767778797a82838485868788898a92939495969798999aa2a3a4a5a6a7a8a9aab2b3b4b5b6b7b8b9bac2c3c4c5c6"
         "c7c8c9cad2d3d4d5d6d7d8d9dae2e3e4e5e6e7e8e9eaf2f3f4f5f6f7f8f9fa"}};
    const auto hex = [](const char* s) {
        std::vector<unsigned char> out;
        const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
        for (; *s; s += 2) {
            if (*s == ' ') s++;
            out.push_back((unsigned char)(digit(s[0]) << 4 | digit(s[1])));
        }
        return out;
    };
    Codes c;
    c.counts = hex(text[which][0]), c.values = hex(text[which][1]);
    c.number();
    return c;
}

struct Style {
    int quality = 75;          /* 1 to 100, as other encoders count */
    int interval = 0;          /* MCUs between restarts */
    bool stuffing = false;     /* as ordinary JPEG files, which movies don't have */
};

inline const unsigned char* zigzag() {
    static const unsigned char order[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                                            41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                                            30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
    return order;
}

inline std::vector<int> quantizer(bool color, int quality) {
    static const unsigned char bright[64] = {16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57,
                                             69, 56, 14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64,
                                             81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
    static const unsigned char hue[16] = {17, 18, 24, 47, 18, 21, 26, 66, 24, 26, 56, 99, 47, 66, 99, 99};
    const int scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
    std::vector<int> q(64);
    for (int i = 0; i < 64; i++) {
        const int from = !color ? bright[i] : (i >> 3) < 4 && (i & 7) < 4 ? hue[(i >> 3) * 4 + (i & 7)] : 99;
        const int v = (from * scale + 50) / 100;
        q[i] = v < 1 ? 1 : v > 255 ? 255 : v;
    }
    return q;
}

/* cos((2 x + 1) u pi / 16) / 2, and a root of 2 less for u = 0; written out, because cos() differs between computers */
inline const double (*wave())[8] {
    static double t[8][8];
    static const double c[8] = {1, 0.98078528040323044913, 0.92387953251128675613, 0.83146961230254523708,
                                0.70710678118654752440, 0.55557023301960222474, 0.38268343236508977173, 0.19509032201612826785};
    if (t[0][0] == 0)
        for (int u = 0; u < 8; u++)
            for (int x = 0; x < 8; x++) {
                const int k = (2 * x + 1) * u % 32, m = k > 16 ? 32 - k : k;
                t[u][x] = u ? (m < 8 ? c[m] : m == 8 ? 0 : -c[16 - m]) / 2 : c[4] / 2;
            }
    return t;
}

struct BitWriter {
    Bytes& to;
    bool stuffing;
    unsigned hold = 0;
    int have = 0;
    void put(unsigned v, int n) {
        for (int i = n - 1; i >= 0; i--) {
            hold = hold << 1 | (v >> i & 1);
            if (++have < 8) continue;
            to.push_back((unsigned char)hold);
            if (stuffing && (hold & 255) == 255) to.push_back(0);
            have = 0, hold = 0;
        }
    }
    void whole() { while (have) put(1, 1); }
};

/* `exact`, if there is one, gets what a decoder without any rounding would make of it */
inline void block(BitWriter& bits, const unsigned char* from, int pitch, const std::vector<int>& q, const Codes& dc, const Codes& ac, int& last, double* exact) {
    const double(*const t)[8] = wave();
    double half[8][8];
    int level[64];
    for (int y = 0; y < 8; y++)
        for (int u = 0; u < 8; u++) {
            half[y][u] = 0;
            for (int x = 0; x < 8; x++) half[y][u] += (from[y * pitch + x] - 128) * t[u][x];
        }
    for (int i = 0; i < 64; i++) {
        const int at = zigzag()[i];
        double s = 0;
        for (int y = 0; y < 8; y++) s += half[y][at & 7] * t[at >> 3][y];
        s /= q[at];
        level[i] = (int)(s < 0 ? s - 0.5 : s + 0.5);
    }
    if (exact)
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++) {
                double s = 128;
                for (int i = 0; i < 64; i++)
                    if (level[i]) s += level[i] * q[zigzag()[i]] * t[zigzag()[i] >> 3][y] * t[zigzag()[i] & 7][x];
                exact[y * pitch + x] = s;
            }
    const auto code = [&](const Codes& c, int before, int v) {
        int n = 0;
        while ((v < 0 ? -v : v) >> n) n++;
        bits.put(c.code[before << 4 | n], c.length[before << 4 | n]);
        if (n) bits.put((unsigned)(v < 0 ? v + (1 << n) - 1 : v), n);
    };
    code(dc, 0, level[0] - last);
    last = level[0];
    int zeros = 0;
    for (int i = 1; i < 64; i++) {
        if (!level[i]) {
            zeros++;
            continue;
        }
        for (; zeros > 15; zeros -= 16) bits.put(ac.code[0xF0], ac.length[0xF0]);
        code(ac, zeros, level[i]);
        zeros = 0;
    }
    if (zeros) bits.put(ac.code[0], ac.length[0]);
}

struct Exact { std::vector<double> y, u, v; };

inline Bytes picture(const Image& m, const Style& style = {}, Exact* exact = nullptr) {
    if (exact) exact->y.resize(m.y.size()), exact->u.resize(m.u.size()), exact->v.resize(m.v.size());
    const auto into = [&](std::vector<double> Exact::*plane, int at) { return exact ? (exact->*plane).data() + at : nullptr; };
    Bytes b = {0xFF, 0xD8};
    std::vector<int> q[2];
    Codes c[4];
    for (int i = 0; i < 2; i++) {
        q[i] = quantizer(i, style.quality);
        be16(b, 0xFFDB), be16(b, 67), b.push_back((unsigned char)i);
        for (int k = 0; k < 64; k++) b.push_back((unsigned char)q[i][zigzag()[k]]);
    }
    be16(b, 0xFFC0), be16(b, 17), b.push_back(8), be16(b, m.h), be16(b, m.w), b.push_back(3);
    for (int i = 0; i < 3; i++) b.push_back((unsigned char)(i + 1)), b.push_back(i ? 0x11 : 0x22), b.push_back(i ? 1 : 0);
    for (int i = 0; i < 4; i++) {
        c[i] = codes(i);
        be16(b, 0xFFC4), be16(b, 3 + 16 + (unsigned)c[i].values.size()), b.push_back((unsigned char)((i & 1) << 4 | i >> 1));
        b.insert(b.end(), c[i].counts.begin(), c[i].counts.end());
        b.insert(b.end(), c[i].values.begin(), c[i].values.end());
    }
    if (style.interval) be16(b, 0xFFDD), be16(b, 4), be16(b, style.interval);
    be16(b, 0xFFDA), be16(b, 12), b.push_back(3);
    for (int i = 0; i < 3; i++) b.push_back((unsigned char)(i + 1)), b.push_back(i ? 0x11 : 0);
    b.push_back(0), b.push_back(63), b.push_back(0);
    BitWriter bits{b, style.stuffing};
    int last[3] = {}, n = 0;
    for (int y = 0; y < m.h; y += 16)
        for (int x = 0; x < m.w; x += 16, n++) {
            if (style.interval && n && n % style.interval == 0) bits.whole(), last[0] = last[1] = last[2] = 0;
            for (int i = 0; i < 4; i++) {
                const int at = (y + (i >> 1) * 8) * m.w + x + (i & 1) * 8;
                block(bits, &m.y[at], m.w, q[0], c[0], c[1], last[0], into(&Exact::y, at));
            }
            const int at = y / 2 * (m.w / 2) + x / 2;
            block(bits, &m.u[at], m.w / 2, q[1], c[2], c[3], last[1], into(&Exact::u, at));
            block(bits, &m.v[at], m.w / 2, q[1], c[2], c[3], last[2], into(&Exact::v, at));
        }
    bits.whole();
    be16(b, 0xFFD9);
    return b;
}

/* A test picture: soft shapes, hard edges, some grain, and a number that can be read back: 16 squares at the top left, light for 1 */
inline Image scene(int w, int h, int n, int grain = 6) {
    Image m(w, h);
    unsigned seed = 0x9E3779B9u * (unsigned)(n + 1);
    const auto random = [&] { return seed = seed * 1664525u + 1013904223u, (int)(seed >> 24); };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int v = 40 + (x * 120) / w + (y * 60) / h;
            const int cx = x - (n * 5) % w, cy = y - h / 2;
            if (cx * cx + cy * cy < h * h / 16) v = 230 - (cx * cx + cy * cy) * 160 / (h * h / 16);
            if ((x / 24 + y / 24 + n / 8) % 7 == 0) v = v / 2 + 20;
            v += random() * grain / 128 - grain;
            m.y[y * w + x] = (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    for (int i = 0; i < 16; i++)
        for (int y = 0; y < 16; y++) memset(&m.y[y * w + i * 16], n >> i & 1 ? 235 : 20, 16);
    for (int y = 0; y < h / 2; y++)
        for (int x = 0; x < w / 2; x++) {
            m.u[y * (w / 2) + x] = (unsigned char)(90 + x * 150 / w + (n & 15));
            m.v[y * (w / 2) + x] = (unsigned char)(170 - y * 150 / h - (n & 7));
        }
    return m;
}
inline int number_of(const unsigned char* y, int pitch) {
    int n = 0;
    for (int i = 0; i < 16; i++) n |= (y[8 * pitch + i * 16 + 8] > 128) << i;
    return n;
}

/* ---- sound: 14 samples in 8 bytes ---- */

inline const short (*factors())[2] {
    static const short c[8][2] = {{0, 0}, {2048, 0}, {1920, 0}, {3900, -1880}, {3600, -1700}, {3200, -1400}, {2400, -700}, {1024, 512}};
    return c;
}
inline int one_sample(int nibble, int scale, const short* c, int y1, int y2) {
    const long long v = ((long long)c[0] * y1 + (long long)c[1] * y2 + ((long long)nibble * (1 << scale) * 2048) + 1024) >> 11;
    return v < -32768 ? -32768 : v > 32767 ? 32767 : (int)v;
}
struct SoundWriter {               /* one side, over the whole movie */
    int y1 = 0, y2 = 0;
    void block(const short* x, int n, Bytes& to) {
        double best = 1e30;
        unsigned char out[8] = {};
        int b1 = 0, b2 = 0;
        for (int p = 0; p < 8; p++) {
            const short* const c = factors()[p];
            int most = 0, a = y1, b = y2;
            for (int i = 0; i < n; i++) {
                const int rest = x[i] - (int)(((long long)c[0] * a + (long long)c[1] * b) >> 11);
                most = rest < 0 ? (-rest > most ? -rest : most) : rest > most ? rest : most;
                b = a, a = x[i];
            }
            int scale = 0;
            while (scale < 12 && most > 7 << scale) scale++;
            unsigned char bytes[8] = {(unsigned char)(p << 4 | scale)};
            double error = 0;
            a = y1, b = y2;
            for (int i = 0; i < n; i++) {
                const int rest = x[i] - (int)(((long long)c[0] * a + (long long)c[1] * b) >> 11);
                int nibble = (rest + (scale ? 1 << (scale - 1) : 0)) >> scale;
                nibble = nibble < -8 ? -8 : nibble > 7 ? 7 : nibble;
                bytes[1 + i / 2] |= (unsigned char)((nibble & 15) << (i & 1 ? 0 : 4));
                const int v = one_sample(nibble, scale, c, a, b);
                error += (double)(v - x[i]) * (v - x[i]);
                b = a, a = v;
            }
            if (error < best) best = error, memcpy(out, bytes, 8), b1 = a, b2 = b;
        }
        y1 = b1, y2 = b2;
        to.insert(to.end(), out, out + 8);
    }
};

/* ---- the whole file ---- */

struct Plan {
    int w = 640, h = 368, frames = 30;
    float rate = 29.97f;
    int channels = 2, hertz = 32000, tracks = 1;      /* 0 channels: no sound */
    Style style;
    std::function<Image(int)> picture;                /* of a frame; without one: scene() */
    std::function<int(int, int)> sound;               /* sample, side; without one: silence */
};
/* Where the sound of a frame begins. Whole samples, and never off by more than one, as a converter would do it */
inline int sample_of(const Plan& p, int frame) { return (int)((double)frame * p.hertz / (double)p.rate); }

struct Layout { std::vector<unsigned> at, bytes; };   /* of the frames */

inline Bytes movie(const Plan& p, Layout* layout = nullptr) {
    std::vector<Bytes> frames;
    SoundWriter side[2];
    unsigned most = 0, most_samples = 0;
    for (int f = 0; f < p.frames; f++) {
        const Bytes image = make_thp::picture(p.picture ? p.picture(f) : scene(p.w, p.h, f), p.style);
        Bytes sound;
        if (p.channels) {
            const int from = sample_of(p, f), n = sample_of(p, f + 1) - from, bytes = (n + 13) / 14 * 8;
            be32(sound, p.channels == 2 ? bytes : 0), be32(sound, n);
            for (int c = 0; c < 2; c++) for (int i = 0; i < 16; i++) be16(sound, (unsigned)factors()[i / 2][i & 1] & 0xFFFF);
            for (int c = 0; c < 2; c++) be16(sound, side[c].y1 & 0xFFFF), be16(sound, side[c].y2 & 0xFFFF);
            for (int c = 0; c < p.channels; c++)
                for (int i = 0; i < n; i += 14) {
                    short x[14] = {};
                    const int here = n - i < 14 ? n - i : 14;
                    for (int k = 0; k < here; k++) x[k] = (short)(p.sound ? p.sound(from + i + k, c) : 0);
                    side[c].block(x, here, sound);
                }
            while (sound.size() % 4) sound.push_back(0);
            if ((unsigned)n > most_samples) most_samples = (unsigned)n;
        }
        Bytes b;
        be32(b, 0), be32(b, 0), be32(b, (unsigned)image.size());
        if (p.channels) be32(b, (unsigned)sound.size());
        b.insert(b.end(), image.begin(), image.end());
        for (int t = 0; t < (p.channels ? p.tracks : 0); t++) b.insert(b.end(), sound.begin(), sound.end());
        while (b.size() % 32) b.push_back(0);
        if (b.size() > most) most = (unsigned)b.size();
        frames.push_back(b);
    }
    unsigned all = 0;
    for (const Bytes& b : frames) all += (unsigned)b.size();
    const unsigned first = 96;
    Bytes out = {'T', 'H', 'P', 0};
    unsigned rate;
    memcpy(&rate, &p.rate, 4);
    for (unsigned v : {0x11000u, most, most_samples, rate, (unsigned)p.frames, (unsigned)frames[0].size(), all, 48u, 0u, first, first + all - (unsigned)frames.back().size()}) be32(out, v);
    be32(out, p.channels ? 2 : 1);
    for (int i = 0; i < 16; i++) out.push_back((unsigned char)(i == 0 ? 0 : i == 1 && p.channels ? 1 : 0xFF));
    be32(out, (unsigned)p.w), be32(out, (unsigned)p.h), be32(out, 0);
    if (p.channels) be32(out, (unsigned)p.channels), be32(out, (unsigned)p.hertz), be32(out, (unsigned)sample_of(p, p.frames)), be32(out, (unsigned)p.tracks);
    while (out.size() < first) out.push_back(0);
    for (size_t f = 0; f < frames.size(); f++) {
        put32(frames[f], 0, (unsigned)frames[(f + 1) % frames.size()].size());
        put32(frames[f], 4, (unsigned)frames[(f + frames.size() - 1) % frames.size()].size());
        if (layout) layout->at.push_back((unsigned)out.size()), layout->bytes.push_back((unsigned)frames[f].size());
        out.insert(out.end(), frames[f].begin(), frames[f].end());
    }
    return out;
}

}  // namespace make_thp
#endif

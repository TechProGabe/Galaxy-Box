// SPDX-License-Identifier: GPL-3.0-only
//
// See scene.h. All of it is drawn by hand for Galaxy-Box.
#include "port/splash/scene.h"

#include <math.h>
#include <string.h>

#include "port/splash/rows.h"

// The first loading screen keeps its font to itself, so its file is compiled here once more under another name.
#define gxb gxb_splash_text
#include "port/splash_simple.cpp"  // NOLINT: on purpose, as in options/draw.cpp
#undef gxb

namespace gxb::splash {
namespace {

constexpr float kPi = 3.14159265f, kTurn = 2 * kPi;
constexpr uint32_t kStars = 25000, kBent = 11000, kLarge = 1100, kGlows = 220, kSky = 520;  // the first kBent are seen bent, too
constexpr uint32_t kAround = 64;                                    // pieces of the hole's edge
constexpr uint32_t kSide = 64;                                      // of a texture
constexpr uint32_t kTitleMost = 760, kLinesMost = 1040, kSaidMost = 1800;
constexpr float kInside = 1.02f, kWidth = 1.85f;                    // where the disc begins, and how much of it there will be
constexpr float kFar = 6, kLens = 750, kHole = 0.70f;               // from the camera to the hole; its size
constexpr float kLeft = 64, kRight = 576;                           // of the bar and all words: a tenth of the picture is free on each side

float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
float smooth(float v) { return v = clamp01(v), v * v * (3 - 2 * v); }
float mix(float a, float b, float t) { return a + (b - a) * t; }

// The same disc on every console
struct Chance {
    uint32_t state = 0x9E3779B9u;
    float next() {
        state ^= state << 13, state ^= state >> 17, state ^= state << 5;
        return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
    }
    float around() { return next() + next() + next() - 1.5f; }  // near 0 mostly
    float rare() {  // small mostly, and now and then large
        const float half = sqrtf(sqrtf(1 - next()));
        return 1 / (half * sqrtf(half)) - 1;
    }
};

// Nearly a sine, of whole turns that aren't negative. The disc is made in the program's start, so it has to be cheap
float wave(float turns) {
    const float u = 2 * (turns - static_cast<float>(static_cast<int32_t>(turns))) - 1;
    return 4 * u * ((u < 0 ? -u : u) - 1);
}

// Right to a thousandth, for what turns in every picture. Angles from 0 up, or a little below
float sine(float angle) {
    const float v = wave(angle * (1 / kTurn) + 1);
    return v + 0.225f * (v * (v < 0 ? -v : v) - v);
}
float cosine(float angle) { return sine(angle + kPi / 2); }

uint32_t rgb(float r, float g, float b) {
    const auto n = [](float v) { return static_cast<uint32_t>(clamp01(v) * 255.0f + 0.5f); };
    return 0xFF000000u | n(r) << 16 | n(g) << 8 | n(b);
}
uint32_t green(float light) { return rgb(0.62f * light, 1.0f * light, 0.70f * light); }

int16_t small(float v) { return static_cast<int16_t>((v < -1 ? -1 : v > 1 ? 1 : v) * 32767.0f); }

// Pale inside, green outside
struct Heat {
    float hot, r, g, b;
    explicit Heat(float distance) {
        hot = clamp01((2.6f - distance) / 1.6f);
        const float h = hot * hot * (0.8f + 0.2f * hot);
        r = mix(0.21f, 1.10f, h), g = mix(0.95f, 1.045f, h), b = mix(0.35f, 0.79f, h);
    }
};
const int16_t kCorners[4][2] = {{-32767, -32767}, {32767, -32767}, {32767, 32767}, {-32767, 32767}};  // of a soft light
constexpr float kStarScale = 2.4f, kGlowScale = 0.8f;  // a color in the memory is a light over this

uint32_t swizzled(uint32_t x, uint32_t y) {
    uint32_t at = 0;
    for (uint32_t b = 0; 1u << b < kSide; ++b) at |= (x >> b & 1) << 2 * b | (y >> b & 1) << (2 * b + 1);
    return at;
}

// tests/splash makes these from the programs as they are written down there, and says when they differ.
const uint32_t kPrograms[][4] = {
#include "port/splash/program.inc"
};

}  // namespace

struct Scene::Memory {
    uint8_t soft[kSide * kSide], neon[kSide * kSide];  // light by the distance from the middle: a cloud, and a line with its glow
    Star stars[kStars];
    Glow glows[kGlows * 4];
    Glow hole[kAround / 2 * 4], ring[kAround * 4];
    Star sky[kSky];
    Flat title[kTitleMost];
    struct Changing {  // from picture to picture
        Glow fire[kMostBad * 4];
        Flat lines[kLinesMost];
    } changing[2];
    Flat said[2][kSaidMost];  // the small words, or an error's message in dots. Written when they change, one after the other
};

// --- what never changes -------------------------------------------------------------------------------------------------------

// `turns` from 0 to 1
Scene::Star Scene::star(float distance, float turns, float height, uint32_t color) {
    return {{small(distance / kFarthest), small(turns), small(height), 0}, color};
}

void Scene::start(void* memory, uint32_t gpu) {
    static_assert(sizeof(Memory) <= kMemory, "kMemory");
    memory_ = static_cast<uint8_t*>(memory), gpu_ = gpu;
    Memory& m = *static_cast<Memory*>(memory);

    // A texture is written in one row of bytes, so its texels are put in their places before
    static uint8_t texels[kSide * kSide];
    for (int which = 0; which < 2; ++which) {
        for (uint32_t y = 0; y < kSide / 2; ++y) {
            for (uint32_t x = 0; x <= y; ++x) {  // the other seven eighths are the same
                const float a = (static_cast<float>(x) - 31.5f) / 31.5f, b = (static_cast<float>(y) - 31.5f) / 31.5f, far = sqrtf(a * a + b * b);
                const float edge = clamp01((1 - far) * 4), wide = expf(-(which ? 9.0f : 4.5f) * far * far) * edge;
                const float light = which ? 0.40f * wide + 0.95f * smooth((0.24f - far) / 0.13f) : wide;
                const uint8_t texel = static_cast<uint8_t>(clamp01(light) * 255 + 0.5f);
                const uint32_t last = kSide - 1, xs[2] = {x, last - x}, ys[2] = {y, last - y};
                for (int k = 0; k < 4; ++k) texels[swizzled(xs[k & 1], ys[k >> 1])] = texels[swizzled(ys[k >> 1], xs[k & 1])] = texel;
            }
        }
        memcpy(which ? m.neon : m.soft, texels, sizeof texels);
    }

    Chance chance;
    for (uint32_t i = 0; i < kStars; ++i) {
        // More of them inside. Fine waves in their light, wound up by the turning, make rings and gaps
        const float some = chance.next(), distance = kInside + kWidth * 0.95f * (1 - sqrtf(1 - some * (0.86f + 0.14f * some))), turns = chance.next();
        const float rings = 0.55f + 0.45f * wave(1 + distance * 3.342f + 0.318f * wave(2 * turns + 0.477f * distance));
        const Heat heat(distance);
        float light = 0.16f + 0.30f * chance.rare();
        if (i >= kStars - kLarge) light = 0.30f + 0.30f * chance.next();  // of two pixels
        light *= rings * (0.35f + 1.3f * heat.hot) * 5.2f / kStarScale;
        m.stars[i] = star(distance, turns, 0.022f * chance.around(), rgb(heat.r * light, heat.g * light, heat.b * light));
    }
    for (uint32_t i = 0; i < kGlows; ++i) {
        const float distance = kInside + 1.5f * (1 - sqrtf(1 - chance.next())), turns = chance.next();
        const Heat heat(distance);
        const float light = (0.25f + heat.hot) * 0.085f / kGlowScale;
        for (uint32_t c = 0; c < 4; ++c) {
            m.glows[4 * i + c] = {star(distance, turns, 0, rgb(heat.r * light, heat.g * light, heat.b * light)), {kCorners[c][0], kCorners[c][1]}};
        }
    }
    // The hole in quads of the middle and three points of its edge; the ring from distance 1 to 2, over a line's texture
    const auto at = [](uint32_t i) { return static_cast<float>(i % kAround) / static_cast<float>(kAround); };
    for (uint32_t i = 0; i < kAround; i += 2) {
        Glow* const to = m.hole + 2 * i;
        to[0] = {star(0.001f, 0, 0, 0xFF000000), {0, 0}};
        for (uint32_t k = 0; k < 3; ++k) to[k + 1] = {star(1, at(i + k), 0, 0xFF000000), {0, 0}};
    }
    for (uint32_t i = 0; i < kAround; ++i) {
        Glow* const to = m.ring + 4 * i;
        for (uint32_t k = 0; k < 4; ++k) {
            const bool out = k == 1 || k == 2;
            to[k] = {star(out ? 2.0f : 1.0f, at(i + k / 2), 0, rgb(0.85f, 1, 0.72f)), {0, static_cast<int16_t>(out ? 32767 : -32767)}};
        }
    }
    for (uint32_t i = 0; i < kSky; ++i) {
        const float some = 0.10f + 0.22f * chance.rare(), light = some < 0.5f ? some : 0.5f;
        m.sky[i] = star(1.3f * sqrtf(chance.next()), chance.next(), 0, rgb(0.9f * light, light, light));
    }
    title_ = nullptr, said_key_ = 0;
}

// --- words ----------------------------------------------------------------------------------------------------------------------

uint32_t piece(const uint32_t* words, uint32_t n, uint32_t most) {
    uint32_t ends = 0;
    bool inside = false;
    for (uint32_t at = 0; at < n;) {
        const uint32_t next = at + 1 + (words[at] >> 18 & 0x7FF);
        if (next > most) break;
        if ((words[at] & 0x1FFC) == 0x17FC) inside = words[at + 1] != 0;
        at = next;
        if (!inside) ends = at;
    }
    return ends;
}

class Scene::Words {
  public:
    explicit Words(uint32_t* at) : first_(at), at_(at) {}
    void set(uint32_t method, uint32_t v) { *at_++ = 1u << 18 | method, *at_++ = v; }
    // For what one draw after the other sets again. `which`: 0 to 7, a place to remember it
    void change(uint32_t which, uint32_t method, uint32_t v) {
        if (had_[which] == v) return;
        had_[which] = v;
        set(method, v);
    }
    void many(uint32_t method, const void* from, uint32_t n) {
        *at_++ = n << 18 | method;
        memcpy(at_, from, n * 4), at_ += n;
    }
    // Only the rows that the chip doesn't have yet
    void rows(const float (*now)[4]) {
        for (uint32_t i = 0, next = C_ROWS; i < C_ROWS; ++i) {
            if (known_ && !memcmp(sent_[i], now[i], 16)) continue;
            if (next != i) set(0x1EA4, i);
            many(0x0B80, now[i], 4);
            memcpy(sent_[i], now[i], 16);
            next = i + 1;
        }
        known_ = true;
    }
    void draw(uint32_t kind, uint32_t first, uint32_t count) {
        if (!count) return;
        set(0x17FC, kind);
        const uint32_t n = (count + 255) / 256;
        *at_++ = 0x40000000u | n << 18 | 0x1810;
        for (; count; first += 256) {
            const uint32_t k = count < 256 ? count : 256;
            *at_++ = (k - 1) << 24 | first;
            count -= k;
        }
        set(0x17FC, 0);
    }
    uint32_t count() const { return static_cast<uint32_t>(at_ - first_); }

  private:
    uint32_t* first_;
    uint32_t* at_;
    float sent_[C_ROWS][4];
    uint32_t had_[8] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u};
    bool known_ = false;
};
constexpr uint32_t kPoints = 1, kQuads = 8;

// --- lines of light ---------------------------------------------------------------------------------------------------------------

// Over the neon texture, `half` pixels to each side. With `ends` they are round and glow too: 12 vertices, without 4
Scene::Flat* Scene::stroke(Flat* to, float ax, float ay, float bx, float by, float half, uint32_t color, bool ends) {
    const float dx = bx - ax, dy = by - ay, length = sqrtf(dx * dx + dy * dy), over = length > 0.01f ? half / length : 0;
    const float ux = over ? dx * over : half, uy = dy * over;
    const auto across = [&](float x, float y, int16_t along, bool back) {
        const int16_t up = 32767, down = -32767;
        to[0] = {x - uy, y + ux, {along, down}, color}, to[1] = {x + uy, y - ux, {along, up}, color};
        if (back) {  // the second pair of a quad goes the other way around
            const Flat first = to[0];
            to[0] = to[1], to[1] = first;
        }
        to += 2;
    };
    if (!ends) {
        const float more = 0.12f;  // so that corners close
        across(ax - ux * more, ay - uy * more, 0, false), across(bx + ux * more, by + uy * more, 0, true);
        return to;
    }
    across(ax - ux, ay - uy, -32767, false), across(ax, ay, 0, true);
    across(ax, ay, 0, false), across(bx, by, 0, true);
    across(bx, by, 0, false), across(bx + ux, by + uy, 32767, true);
    return to;
}

namespace {

// Letters of lines: two digits for a point, x from 0 to 8 and y from 0 to C, and a space between two lines
const char* letter(char c) {
    static const char* const kLetters[26] = {
        "0C033050838C 0787", "0C00507274560606 56888A6C0C", "826020020A2C6C8A", "0C00508388" "5C0C", "80000C8C 0666", "80000C 0666", "826020020A2C6C8A8646",
        "000C 808C 0686", "404C", "808A6C2C0A", "000C 8007 358C", "000C8C", "0C0045808C", "0C008C80", "2060828A6C2C0A0220", "0C006082846606",
        "2060828A6C2C0A0220 588C", "0C006082846606 468C", "8260200204268688" "8A6C2C0A", "0080 404C", "000A2C6C8A80", "004C80", "002C466C80", "008C 800C", "004680 464C", "00800C8C"};
    static const char* const kDigits[10] = {"2060828A6C2C0A0220", "22404C 2C6C", "0220608284" "0C8C", "0220608284663" "6 66888A6C2C0A", "6C600888",
                                            "80000555858A6C0C", "7020020A2C6C8A876505", "00803C", "2060828466260402" "20 2608" "0A2C6C8A8866", "8626040220" "60828A6C1C"};
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    if (c >= 'A' && c <= 'Z') return kLetters[c - 'A'];
    if (c >= '0' && c <= '9') return kDigits[c - '0'];
    switch (c) {
        case '-': return "1676";
        case '+': return "1676 4349";
        case ':': return "4344 494A";
        case '.': return "3B3C";
        case ',': return "3A2D";
        case '%': return "800C 0121 6B8B";
        case '/': return "800C";
        case '\'': return "4042";
    }
    return "";
}
int digit(char c) { return c <= '9' ? c - '0' : c - 'A' + 10; }
constexpr float kLetter = 12.2f;  // from one to the next, in the letters' units

uint32_t line_length(const char* s) {
    uint32_t n = 0;
    while (s[n] && s[n] != '\n') ++n;
    return n;
}
float width_of(uint32_t length, float high) { return length ? (static_cast<float>(length) * kLetter - (kLetter - 8)) * high / 12 : 0; }

}  // namespace

// Whether these aren't the words that are in the memory. Then the other place is theirs: the picture before may still be drawn
bool Scene::news(const char* a, const char* b, const char* c) {
    uint32_t key = 2166136261u;
    const char* const all[3] = {a, b, c};
    for (const char* text : all) {
        key = (key ^ (text ? 1 : 2)) * 16777619u;
        for (; text && *text; ++text) key = (key ^ static_cast<uint8_t>(*text)) * 16777619u;
    }
    if (key == said_key_) return false;
    said_key_ = key, said_ ^= 1;
    return true;
}

// Returns where the next letter would begin
float Scene::write(Flat*& to, const Flat* end, const char* words, uint32_t length, float x, float y, float high, float half, uint32_t color, bool ends) {
    const float unit = high / 12;
    for (uint32_t i = 0; i < length; ++i, x += kLetter * unit) {
        for (const char* p = letter(words[i]); *p; p += 2) {
            if (*p == ' ') ++p;
            if (!p[2] || p[2] == ' ') continue;
            if (end - to < 12) return x;
            to = stroke(to, x + static_cast<float>(digit(p[0])) * unit, y + static_cast<float>(digit(p[1])) * unit, x + static_cast<float>(digit(p[2])) * unit,
                        y + static_cast<float>(digit(p[3])) * unit, half, color, ends);
        }
    }
    return x;
}

// --- the cube and its pieces --------------------------------------------------------------------------------------------------------

struct Scene::Camera {
    float across, down, middle_x, middle_y, pitch, roll;
};

struct Scene::Piece {
    float middle[3], half, turned[3], light;
};

namespace {

struct Turn {  // around the upright axis, then across, then along the view
    float m[3][3];  // what becomes of x, y and z
    Turn(float yaw, float pitch, float roll) {
        const float cy = cosine(yaw), sy = sine(yaw), cp = cosine(pitch), sp = sine(pitch), cr = cosine(roll), sr = sine(roll);
        const float a[3][3] = {{cy, sy * sp, -sy * cp}, {0, cp, sp}, {sy, -cy * sp, cy * cp}};
        for (int i = 0; i < 3; ++i) m[i][0] = a[i][0] * cr - a[i][1] * sr, m[i][1] = a[i][0] * sr + a[i][1] * cr, m[i][2] = a[i][2];
    }
    void operator()(const float from[3], float to[3]) const {
        for (int k = 0; k < 3; ++k) to[k] = from[0] * m[0][k] + from[1] * m[1][k] + from[2] * m[2][k];
    }
};

}  // namespace

// The farthest first. One falls into the hole with each eighth of the progress
int Scene::pieces(Piece* to, const Look& look, float opened, float progress, const Camera& eye) {
    int n = 0;
    // Falling in, it gets small and spins faster and faster, and trembles before it bursts
    const float in = clamp01(look.open / kFallen), fall = in * in * in, small = 1 - 0.80f * fall, spin = look.seconds * 0.6f + 9 * fall;
    const float shake = opened > 0 ? 0 : 0.035f * in * in * sinf(look.seconds * 71);
    const Turn home(0.72f + spin, 0.50f + 2 * fall, 0.08f + shake);
    for (int i = 0; i < 8; ++i) {
        const float number = static_cast<float>(i), falls = 0.125f * (number + 1);
        const float gone = look.progress > 0 ? clamp01((progress - (falls - 0.115f)) / 0.115f) : 0;
        if (gone >= 0.995f) continue;
        const float left = gone > 0 ? powf(1 - gone, 0.55f) : 1, reach = (1.95f + 0.17f * static_cast<float>(i * 3 % 5)) * left + 0.55f * (1 - left);
        const float angle = 0.35f + number * 0.785f + look.seconds * 0.38f + gone * gone * 4.2f;
        const float around[3] = {reach * cosine(angle), -0.12f * static_cast<float>(i % 3 - 1) * (1 - gone), reach * sine(angle)};
        const float apart = 0.236f * small, corner[3] = {i & 1 ? apart : -apart, i & 2 ? apart : -apart, i & 4 ? apart : -apart};
        float a[3], b[3];
        // Flatter than the disc while they are far out, or the nearest ones would be in front of the title
        const Turn orbit(0, eye.pitch * (0.45f + 0.55f * gone), eye.roll);
        home(corner, a), orbit(around, b);
        const float out = smooth(opened * 1.12f - 0.04f * static_cast<float>(i % 4));
        Piece p;
        for (int k = 0; k < 3; ++k) p.middle[k] = mix(a[k], b[k], out);
        p.half = mix(0.222f * small, (0.088f + 0.012f * static_cast<float>(i % 3)) * (1 - 0.75f * gone), out);
        p.turned[0] = 0.72f + spin + out * number, p.turned[1] = 0.50f + 2 * fall + out * look.seconds * 0.35f, p.turned[2] = 0.08f + shake + out * number * 0.7f;
        const float burst = opened > 0 && opened < 0.4f ? 1 - fabsf(opened - 0.12f) / 0.28f : 0;
        p.light = 1.0f + 0.35f * gone + 0.8f * (burst > 0 ? burst : 0) + (opened > 0 ? 0 : 0.9f * fall);
        int at = n++;
        for (; at && to[at - 1].middle[2] < p.middle[2]; --at) to[at] = to[at - 1];
        to[at] = p;
    }
    return n;
}

// First the faces that look at the camera, 12 vertices, then `lines` vertices of their edges
Scene::Flat* Scene::cube(Flat* to, uint32_t& lines, const Piece& piece, const Camera& eye) {
    const Turn turn(piece.turned[0], piece.turned[1], piece.turned[2]);
    float x[8], y[8];
    for (int c = 0; c < 8; ++c) {
        const float corner[3] = {c & 1 ? piece.half : -piece.half, c & 2 ? piece.half : -piece.half, c & 4 ? piece.half : -piece.half};
        float p[3];
        turn(corner, p);
        const float over = 1 / (p[2] + piece.middle[2] + kFar);
        x[c] = eye.middle_x + eye.across * (p[0] + piece.middle[0]) * over, y[c] = eye.middle_y + eye.down * (p[1] + piece.middle[1]) * over;
    }
    bool seen[3][2];
    Flat *const first = to, *const edges = to + 12;
    for (int axis = 0; axis < 3; ++axis) {
        for (int out = 0; out < 2; ++out) {
            const int a = 1 << (axis + 1) % 3, b = 1 << (axis + 2) % 3, base = out << axis, corner[4] = {base, base | a, base | a | b, base | b};
            float area = 0;
            for (int k = 0; k < 4; ++k) area += x[corner[k]] * y[corner[(k + 1) & 3]] - x[corner[(k + 1) & 3]] * y[corner[k]];
            seen[axis][out] = (area < 0) == (out == 1);
            if (!seen[axis][out] || to == edges) continue;
            const float facing = 0.5f - 0.5f * turn.m[axis][1] * (out ? 1.0f : -1.0f);
            for (int k = 0; k < 4; ++k) {
                const float light = (0.05f + 0.10f * facing + (k == 2 ? 0.07f : 0)) * piece.light;
                *to++ = {x[corner[k]], y[corner[k]], {0, 0}, rgb(0.10f * light, light, 0.36f * light)};
            }
        }
    }
    while (to < edges) *to = {first->x, first->y, {0, 0}, 0}, ++to;
    const uint32_t color = rgb(0.20f * piece.light, 0.92f * piece.light, 0.40f * piece.light);
    for (int axis = 0; axis < 3; ++axis) {
        const int a = (axis + 1) % 3, b = (axis + 2) % 3;
        for (int k = 0; k < 4; ++k) {
            if (!seen[a][k & 1] && !seen[b][k >> 1]) continue;
            const int from = (k & 1) << a | (k >> 1) << b, on = from | 1 << axis;
            to = stroke(to, x[from], y[from], x[on], y[on], 8, color, false);
        }
    }
    lines = static_cast<uint32_t>(to - edges);
    return to;
}

// --- an error's message -------------------------------------------------------------------------------------------------------------

// A point for every pixel of the font. Centered, in columns 64 to 576
uint32_t Scene::dots(Dot* to, uint32_t room, const char* words, int y, int scale, uint32_t color, int most_lines) {
    using namespace gxb_splash_text;
    uint32_t n = 0;
    const char *at = words, *line = nullptr, *const end = words + text_length(words);
    int32_t length = 0;
    for (int i = 0; i < most_lines && next_line(at, end, 512 / (8 * scale), line, length); ++i, y += 10 * scale) {
        int x = 320 - length * 4 * scale;
        for (int32_t c = 0; c < length; ++c, x += 8 * scale) {
            const uint32_t sign = static_cast<uint8_t>(line[c]);
            const uint8_t* const rows = kFont[sign < 0x20 || sign > 0x7E ? '?' - 0x20 : sign - 0x20];
            for (int row = 0; row < 8; ++row) {
                for (int column = 0; column < 5; ++column) {
                    if (!(rows[row] >> (4 - column) & 1) || n == room) continue;
                    to[n++] = {static_cast<int16_t>(x + (column + 1) * scale + scale / 2), static_cast<int16_t>(y + row * scale + scale / 2), color};
                }
            }
        }
    }
    return n;
}

// --- a picture ----------------------------------------------------------------------------------------------------------------------

uint32_t Scene::picture(const Look& look, const Surface& on, uint32_t* words) {
    Memory& memory = *reinterpret_cast<Memory*>(memory_);
    Memory::Changing& mine = memory.changing[turn_];
    turn_ ^= 1;
    Words w(words);

    // Everything the picture depends on, each time: nobody has to keep the chip's state for it. As in nv2a/targets.cpp.
    w.set(0x0110, 0);
    static const uint16_t off[] = {0x02A4, 0x02B4, 0x0300, 0x0304, 0x0308, 0x030C, 0x0310, 0x0314, 0x0318, 0x0328, 0x032C, 0x035C, 0x17BC,
                                   0x1B4C, 0x1B8C, 0x1BCC, 0x1E78};
    for (const uint16_t m : off) w.set(m, 0);
    w.set(0x020C, on.pitch | on.depth_pitch << 16), w.set(0x0210, on.color), w.set(0x0214, on.depth);
    w.set(0x0200, 640u << 16), w.set(0x0204, 480u << 16), w.set(0x0208, 0x0128);
    for (uint32_t i = 0; i < 8; ++i) w.set(0x02C0 + i * 4, 639u << 16), w.set(0x02E0 + i * 4, 479u << 16);
    w.set(0x0290, 0x00100001), w.set(0x0358, 0x01010101), w.set(0x037C, 0x1D01);
    w.set(0x1B04, 0x06610029), w.set(0x1B08, 0x00030303), w.set(0x1B0C, 0x4003FFC0), w.set(0x1B14, 0x02022000), w.set(0x1E70, 1);
    w.set(0x0260, 0), w.set(0x0AA0, 0), w.set(0x0AC0, 0x08040000), w.set(0x1E40, 0x000000C0), w.set(0x1E60, 1);
    w.set(0x0288, 0x0000000C), w.set(0x028C, 0x3000);  // the texture times the vertex color, alpha 1
    w.set(0x1D9C, 479u << 16), w.set(0x1D98, 639u << 16), w.set(0x1D90, 0xFF000000), w.set(0x1D94, 0xF0);

    w.set(0x1E94, 6), w.set(0x1E98, 0), w.set(0x1E9C, 0);
    for (const auto& one : kPrograms) w.many(0x0B00, one, 4);
    for (uint32_t i = 0; i < 16; ++i) w.set(0x1760 + i * 4, 2);

    const auto where = [&](const void* at) { return gpu_ + static_cast<uint32_t>(static_cast<const uint8_t*>(at) - memory_); };
    bool flat = false;
    const void* streamed = nullptr;
    const auto stream = [&](const void* from, uint32_t place, uint32_t color, uint32_t corner, uint32_t size) {
        if (from == streamed) return;
        streamed = from;
        const uint32_t at = where(from);
        w.set(0x1760, place | size << 8), w.set(0x1720, at);
        w.set(0x1760 + kColorSlot * 4, 0x40 | size << 8), w.set(0x1720 + kColorSlot * 4, at + color);
        w.set(0x1760 + kCornerSlot * 4, corner ? 0x21 | size << 8 : 2);
        static const float middle[4] = {0, 0, 0, 1};  // all of it light. Without it the chip takes the last corner drawn
        if (corner) w.set(0x1720 + kCornerSlot * 4, at + corner);
        else w.many(0x1A00 + kCornerSlot * 16, middle, 4);
        w.set(0x1710, 0);  // INVALIDATE_VERTEX_CACHE_FILE
    };
    const auto stars = [&](const Star* from) { stream(from, 0x41, 8, 0, sizeof(Star)); };
    const auto glows = [&](const Glow* from) { stream(from, 0x41, 8, 12, sizeof(Glow)); };
    const auto flats = [&](const Flat* from) { stream(from, 0x22, 12, 8, sizeof(Flat)); };
    const auto texture = [&](const uint8_t* from) { w.change(0, 0x1B00, where(from)); };
    enum { kOver, kAdds, kMost };
    const auto blend = [&](int how) {
        w.change(1, 0x0304, how != kOver);
        if (how != kOver) w.change(2, 0x0344, 1), w.change(3, 0x0348, 1), w.change(4, 0x0350, how == kAdds ? 0x8006 : 0x8008);
    };
    const auto point = [&](uint32_t size) { w.change(5, 0x043C, size * 8); };

    // --- where everything is
    const float fallen = clamp01(look.open / kFallen), fall = fallen * fallen * fallen, opened = clamp01((look.open - kFallen) / (1 - kFallen)), dive = clamp01(look.dive), full = clamp01(look.progress), wide = look.wide ? 0.75f : 1.0f;
    const float progress = 0.06f * smooth((opened - 0.7f) / 0.3f) + 0.94f * full, zoom = expf(2.7f * dive * dive);
    const float struck = opened > 0 ? 1 - smooth(opened / 0.55f) : 0;  // what the burst does to everything else, 1 to 0
    const float dark = (look.error ? 0.30f : 1.0f) * (1 - smooth((dive - 0.72f) / 0.28f)), pull = (1 - 0.75f * dive) * dark;
    const float there = smooth((opened - 0.22f) / 0.78f), radius = kHole * kLens / kFar * zoom * there;
    const Camera eye = {kLens * zoom * wide, kLens * zoom, 320, mix(176, 240, smooth(dive * 1.6f)), 0.20f + 0.045f * sinf(look.seconds * 0.35f),
                        -0.13f + 0.03f * sinf(look.seconds * 0.23f)};

    float rows[C_ROWS][4] = {{}, {}, {}, {0, 0.25f, 0, 4}, {0, 1, 2, 0.225f}, {1, 0, 1, kFarthest}, {0, 0, 1, 0.5f}, {0, 0, 1, 1}, {1, 1, 1, 0}, {0, 0, 0, 0}};
    const float turned = fmodf(look.seconds * 1.6f / kTurn, 4096);
    const auto view = [&](float x, float y, const Turn& t, float reach) {  // reach 0: from the front, as on a sheet of paper
        for (int i = 0; i < 3; ++i) {
            rows[0][i] = x * t.m[i][0] + (reach > 0 ? eye.middle_x * t.m[i][2] : 0);
            rows[1][i] = y * t.m[i][1] + (reach > 0 ? eye.middle_y * t.m[i][2] : 0);
            rows[2][i] = reach > 0 ? t.m[i][2] : 0;
        }
        const float z = reach > 0 ? reach : 1;
        rows[0][3] = eye.middle_x * z, rows[1][3] = eye.middle_y * z, rows[2][3] = z;
    };
    const auto paper = [&] {  // the distances are pixels, and half a turn begins upward
        const Turn none(0, 0, 0);
        view(wide, 0, none, 0);
        rows[1][2] = -1;
    };
    const auto reach = [&](float times, float more) { rows[C_REACH][0] = times, rows[C_REACH][1] = more; };
    const auto half = [&](float side, float light, float both) { rows[C_HALF][0] = side, rows[C_HALF][1] = light, rows[C_HALF][2] = both; };
    const auto light = [&](float v) { rows[C_LIGHT][0] = rows[C_LIGHT][1] = rows[C_LIGHT][2] = v; };
    const auto corner = [&](float x, float y) { rows[C_CORNER][0] = x * wide, rows[C_CORNER][1] = y; };
    const auto draw = [&](uint32_t kind, uint32_t first, uint32_t count) {
        if (flat) w.set(0x1EA0, 0), flat = false;
        w.rows(rows);
        w.draw(kind, first, count);
    };
    const auto draw_flat = [&](uint32_t first, uint32_t count) {
        if (!flat) w.set(0x1EA0, kFlatProgram), flat = true;
        w.rows(rows);
        w.draw(kQuads, first, count);
    };
    w.set(0x1EA0, 0);

    texture(memory.soft);
    blend(kAdds);

    // The sky
    // The sky is drawn in with the cube and let go by the burst
    paper(), reach(330 * (1 + 0.5f * dive * dive) * (1 - 0.22f * (opened > 0 ? struck : fall)), 0);
    light((1 - 0.8f * dive) * dark * (1 + 1.5f * (opened > 0 ? struck : fall)));
    stars(memory.sky), point(1), draw(kPoints, 0, kSky - kSky / 10), point(2), draw(kPoints, kSky - kSky / 10, kSky / 10);

    Piece all[8];
    const int count = dive < 0.5f ? pieces(all, look, opened, progress, eye) : 0;
    Flat* lines = mine.lines;
    const auto cubes = [&](bool behind) {
        for (int i = 0; i < count; ++i) {
            if ((there > 0 && all[i].middle[2] > 0) != behind) continue;
            Piece p = all[i];
            p.light *= dark * (1 - smooth(dive * 3));
            uint32_t edges, first = static_cast<uint32_t>(lines - mine.lines);
            lines = cube(lines, edges, p, eye);
            light(1);
            flats(mine.lines), blend(kOver), draw_flat(first, 12);
            texture(memory.neon), blend(kMost), draw_flat(first + 12, edges);
            texture(memory.soft), blend(kAdds);
        }
    };

    const Turn disc(0, eye.pitch, eye.roll);
    const float outer = kInside + kWidth * progress, clouds = (zoom < 2.2f ? zoom : 2.2f) * there;
    const auto edge = [&] { rows[C_TURN][0] = turned, rows[C_LOOK][1] = -1 / 0.12f, rows[C_LOOK][2] = outer / 0.12f; };
    uint32_t burning = 0;
    for (; burning < look.bad_count && burning < kMostBad; ++burning) {
        const float bad = 0.06f + 0.94f * clamp01(look.bad[burning]);
        const Star spark = star(kInside + kWidth * bad - 0.05f, fmodf(0.382f * static_cast<float>(burning), 1), 0, 0xFFFFFFFF);
        for (int k = 0; k < 4; ++k) mine.fire[4 * burning + static_cast<uint32_t>(k)] = {spark, {kCorners[k][0], kCorners[k][1]}};
    }
    // Also in the white part of the disc it is red: first green and blue are taken away there, then it glows
    const auto fire = [&](float bright) {
        rows[C_LOOK][0] = rows[C_LOOK][1] = 0, rows[C_LOOK][2] = 1, corner(17, 17);
        glows(mine.fire);
        light(bright), rows[C_LIGHT][0] = 0;
        w.change(1, 0x0304, 1), w.change(2, 0x0344, 0), w.change(3, 0x0348, 0x0301), w.change(4, 0x0350, 0x8006), draw(kQuads, 0, burning * 4);
        rows[C_LIGHT][0] = 1.6f * bright, rows[C_LIGHT][1] = 0.25f * bright, rows[C_LIGHT][2] = 0.12f * bright;
        blend(kAdds), draw(kQuads, 0, burning * 4);
        corner(0, 0);
    };
    const auto side = [&](float which) {  // 1: behind the hole, -1: in front of it
        const float gain = (which > 0 ? 1.0f : 1.25f) * there * pull;
        view(eye.across, eye.down, disc, kFar), reach(1, 0), edge(), half(which, 1, 0);
        rows[C_LOOK][0] = -0.55f, light(gain * kStarScale * 0.75f);
        stars(memory.stars), point(1), draw(kPoints, 0, kStars - kLarge), point(2), draw(kPoints, kStars - kLarge, kLarge);
        rows[C_LOOK][0] = -0.50f, light(gain * kGlowScale), corner(58 * clouds, 27 * clouds);
        glows(memory.glows), draw(kQuads, 0, kGlows * 4);
        corner(0, 0);
        if (burning) fire(there * (1 - dive));
    };

    if (there > 0) {
        // The far side of the disc, bent over the hole, and faintly under it
        paper(), reach(radius * 0.42f, radius * (1.13f - 0.42f * kInside)), edge(), half(1, 0.46f, 0.16f);
        rows[C_LOOK][0] = -0.55f, light(there * pull * kStarScale * 0.75f);
        stars(memory.stars), point(1), draw(kPoints, 0, kBent);
        reach(radius * 0.42f, radius * (1.15f - 0.42f * kInside)), half(1, 1, 0), light(there * pull * kGlowScale * 0.6f), corner(36 * clouds, 36 * clouds);
        glows(memory.glows), draw(kQuads, 0, kGlows * 2);
        corner(0, 0);
        side(1);
    }
    cubes(true);
    if (there > 0) {
        rows[C_TURN][0] = 0, rows[C_LOOK][0] = rows[C_LOOK][1] = 0, rows[C_LOOK][2] = 1;
        paper(), reach(radius, 0), half(0, 1, 0), light(1);
        glows(memory.hole), blend(kOver), draw(kQuads, 0, kAround * 2);
        const float thick = 6.5f * (zoom < 2.5f ? zoom : 2.5f);  // to each side; the line in it is a fifth of that
        reach(2 * thick, radius * 1.04f - 3 * thick), light(0.80f * pull * there);
        glows(memory.ring), texture(memory.neon), blend(kAdds), draw(kQuads, 0, kAround * 4);
        texture(memory.soft);
        side(-1);
    }
    cubes(false);

    // --- over all of it, in pixels
    const auto soft = [&](float x, float y, float size, uint32_t color) {
        for (const auto& k : kCorners) *lines++ = {x + (k[0] < 0 ? -size : size), y + (k[1] < 0 ? -size : size), {k[0], k[1]}, color};
    };
    light(1);
    // Light gathers in the cube while it falls in
    if (fall > 0 && opened <= 0 && !look.error) {
        const uint32_t first = static_cast<uint32_t>(lines - mine.lines);
        const float v = fall * dark;
        soft(eye.middle_x, eye.middle_y, 150 - 105 * fall, rgb(0.45f * v, 0.9f * v, 0.55f * v)), soft(eye.middle_x, eye.middle_y, 34, rgb(v, v, v));
        flats(mine.lines), draw_flat(first, 8);
    }
    // And runs outward from the burst as a ring
    const float ring = opened / 0.45f;
    if (ring > 0 && ring < 1 && !look.error) {
        const float out = 1 - (1 - ring) * (1 - ring), thick = 10 + 26 * ring;
        rows[C_TURN][0] = 0, rows[C_LOOK][0] = rows[C_LOOK][1] = 0, rows[C_LOOK][2] = 1;
        paper(), reach(2 * thick, 30 + 430 * out - 3 * thick), half(0, 1, 0), light(1.1f * (1 - ring) * dark);
        glows(memory.ring), texture(memory.neon), blend(kAdds), draw(kQuads, 0, kAround * 4);
        texture(memory.soft), light(1);
    }
    // At once at its brightest
    const float flash = opened > 0 ? (opened < 0.05f ? opened / 0.05f : 1 - (opened - 0.05f) / 0.50f) : 0;
    if (flash > 0) {
        const uint32_t first = static_cast<uint32_t>(lines - mine.lines);
        const float size = 200 + (opened > 0.05f ? 420 * (1 - flash) : 0), v = flash * dark;
        soft(eye.middle_x, eye.middle_y, size, rgb(0.75f * v, v, 0.70f * v)), soft(eye.middle_x, eye.middle_y, size * 0.45f, rgb(v, v, v));
        flats(mine.lines), draw_flat(first, 8);
    }

    if (look.error) {
        // Many stars on top of each other are white even with little light. So all of it gets darker once more: times the color of one quad.
        // But not what burns
        const uint32_t first = static_cast<uint32_t>(lines - mine.lines);
        for (int i = 0; i < 4; ++i) *lines++ = {i == 1 || i == 2 ? 640.0f : 0, i > 1 ? 480.0f : 0, {0, 0}, 0xFF606060};
        flats(mine.lines), blend(kAdds), w.change(2, 0x0344, 0), w.change(3, 0x0348, 0x0300), draw_flat(first, 4);
        blend(kOver);
        if (burning) {
            view(eye.across, eye.down, disc, kFar), reach(1, 0), half(0, 1, 0), rows[C_TURN][0] = turned;
            texture(memory.soft), fire(1), blend(kOver);
        }
        light(1);
        const char* const says[3] = {"ERROR", look.error, look.step};
        if (news(says[0], says[1], says[2])) {
            const int32_t length = gxb_splash_text::text_length(look.error);
            const int scale = gxb_splash_text::count_lines(look.error, length, 21) <= 8 ? 3 : 2, tall = gxb_splash_text::count_lines(look.error, length, 64 / scale);
            Dot* const all = reinterpret_cast<Dot*>(memory.said[said_]);
            constexpr uint32_t kRoom = kSaidMost * sizeof(Flat) / sizeof(Dot);
            said_counts_[0] = dots(all, kRoom, says[0], 60, 4, 0xFFFF5040, 1);
            uint32_t at = said_counts_[0];
            at += said_counts_[1] = dots(all + at, kRoom - at, says[1], 236 - tall * 5 * scale, scale, 0xFFF0F0F0, 280 / (10 * scale));
            said_counts_[2] = says[2] ? dots(all + at, kRoom - at, says[2], 412, 2, 0xFF8A93A0, 1) : 0;
            said_scale_ = static_cast<uint32_t>(scale);
        }
        stream(memory.said[said_], 0x25, 4, 0, sizeof(Dot));
        if (!flat) w.set(0x1EA0, kFlatProgram), flat = true;
        w.rows(rows);
        for (uint32_t i = 0, at = 0; i < 3; at += said_counts_[i++]) point(i == 0 ? 4 : i == 1 ? said_scale_ : 2), w.draw(kPoints, at, said_counts_[i]);
        return w.count();
    }

    const float letters = 1 - smooth(dive * 5);
    if (letters <= 0) return w.count();
    texture(memory.neon), blend(kMost);
    Flat* to = memory.said[said_ ^ 1];  // where the next words would go
    const Flat* const end = to + kSaidMost;
    const auto say = [&] { flats(memory.said[said_]), draw_flat(0, said_counts_[0]); };
    if (look.first && look.first_light > 0) {
        light(clamp01(look.first_light) * letters);
        if (news(look.first, nullptr, nullptr)) {
            const Flat* const begin = to;
            const uint32_t n = line_length(look.first);
            write(to, end, look.first, n, 320 - width_of(n, 15) / 2, 368, 15, 5.5f, rgb(0.70f, 0.95f, 0.76f), false);
            if (look.first[n]) {
                const uint32_t more = line_length(look.first + n + 1);
                write(to, end, look.first + n + 1, more, 320 - width_of(more, 11) / 2, 424, 11, 4.2f, rgb(0.34f, 0.43f, 0.38f), false);
            }
            said_counts_[0] = static_cast<uint32_t>(to - begin);
        }
        say();
        return w.count();
    }
    light(look.first ? letters * clamp01(-look.first_light) : letters);
    if (look.title && look.title != title_) {  // once: it stays the same
        title_ = look.title;
        const uint32_t n = line_length(title_);
        Flat* letters_to = memory.title;
        write(letters_to, memory.title + kTitleMost, title_, n, 320 - width_of(n, 35) / 2, 333, 35, 11, green(1), true);
        title_count_ = static_cast<uint32_t>(letters_to - memory.title);
    }
    if (look.title) flats(memory.title), draw_flat(0, title_count_);
    if (look.step) {
        const char* const step = look.step;
        if (news(nullptr, step, nullptr)) {
            const Flat* const begin = to;
            const uint32_t color = rgb(0.66f, 0.80f, 0.72f), whole = line_length(step);
            const char* const comma = strstr(step, ", ");
            const uint32_t split = comma && comma < step + whole ? static_cast<uint32_t>(comma - step) : whole;
            const uint32_t behind = split < whole ? whole - split - 2 : 0;
            write(to, end, step, split, kLeft, 402, 12, 4.5f, color, false);
            if (behind) write(to, end, step + split + 2, behind, kRight - width_of(behind, 12), 402, 12, 4.5f, color, false);
            if (step[whole]) {
                const uint32_t n = line_length(step + whole + 1);
                write(to, end, step + whole + 1, n, 320 - width_of(n, 11) / 2, 424, 11, 4.2f, rgb(0.48f, 0.60f, 0.53f), false);
            }
            said_counts_[0] = static_cast<uint32_t>(to - begin);
        }
        say();
        constexpr float kBarY = 390;
        const float reached = kLeft + (kRight - kLeft) * (full > 0.004f ? full : 0.004f);
        const uint32_t bar = static_cast<uint32_t>(lines - mine.lines);
        lines = stroke(lines, kLeft, kBarY, kRight, kBarY, 6, green(0.28f), true);
        lines = stroke(lines, kLeft, kBarY, reached, kBarY, 9, green(1), true);
        soft(reached, kBarY, 16, green(0.9f));
        flats(mine.lines), draw_flat(bar, 24);
        texture(memory.soft), blend(kAdds), draw_flat(bar + 24, 4);
    }
    return w.count();
}

}  // namespace gxb::splash

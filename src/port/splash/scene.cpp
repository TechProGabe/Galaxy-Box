// SPDX-License-Identifier: GPL-3.0-only
//
// See scene.h. All of it is drawn by hand for Galaxy-Box.
#include "port/splash/scene.h"

#include <math.h>
#include <string.h>

#include "gx/vp/vp_ops.h"

// The first loading screen keeps its font to itself, so its file is compiled here once more under another name.
#define gxb gxb_splash_text
#include "port/splash_simple.cpp"  // NOLINT: on purpose, as in options/draw.cpp
#undef gxb

namespace gxb::splash {
namespace {

using namespace gxb::vp;

constexpr uint32_t kStars = 5200, kSky = 420;
constexpr uint32_t kTextMost = 3600, kCubeMost = 8 * 3 * (4 + 8);
constexpr float kPi = 3.14159265f, kSkyDeep = 6.0f;

// Constant rows
enum { C_VIEW = 0, C_BIRTH = 4, C_WAY = 5, C_STREAK = 6, C_FLASH = 7, C_LIGHT = 8, C_NUMBERS = 9, C_SIDE = 10, C_FADE = 11, C_ROWS = 12 };
constexpr int kColorSlot = 3, kEndSlot = 9;

float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
float smooth(float v) { return v = clamp01(v), v * v * (3 - 2 * v); }

// The same galaxy on every console
struct Chance {
    uint32_t state = 0x9E3779B9u;
    float next() {
        state ^= state << 13, state ^= state >> 17, state ^= state << 5;
        return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
    }
    float around() { return next() + next() + next() - 1.5f; }  // near 0 mostly
};

uint32_t rgb(float r, float g, float b) {
    const auto n = [](float v) { return static_cast<uint32_t>(clamp01(v) * 255.0f + 0.5f); };
    return 0xFF000000u | n(r) << 16 | n(g) << 8 | n(b);
}

// How far along its way from the cube to its place a star is follows from its birth and the progress. On the way it swings around
// the middle. A star near the camera or too far off fades, so that none jumps.
// `room` is for making it, and free again afterwards.
struct Room { Work work; VpProgram made; };
uint32_t make_program(uint32_t* out, uint32_t most_words, Room& room) {
    Work& work = room.work;
    VpProgram& made = room.made;
    work.n = work.overflow = 0;
    const Src none = {};
    const auto op = [&](uint8_t mac, uint8_t ilu, Dst d, Src a, Src b, Src c) { work.op[work.n++] = Op{mac, ilu, d, {a, b, c}}; };
    const auto mul = [&](Dst d, Src a, Src b) { op(MAC_MUL, ILU_NOP, d, a, b, none); };
    const auto mad = [&](Dst d, Src a, Src b, Src c) { op(MAC_MAD, ILU_NOP, d, a, b, c); };
    const auto least = [&](Dst d, Src a, Src b) { op(MAC_MIN, ILU_NOP, d, a, b, none); };
    const auto most = [&](Dst d, Src a, Src b) { op(MAC_MAX, ILU_NOP, d, a, b, none); };
    enum { AGE, WAY, AT, BENT, CLIP, OVER, LIGHT, SEEN };
    const Src zero = C(C_NUMBERS).s(XXXX), one = C(C_NUMBERS).s(YYYY), two = C(C_NUMBERS).s(ZZZZ), three = C(C_NUMBERS).s(WWWW);
    mad(T(AGE, MX), V(0).s(WWWW), C(C_BIRTH).s(XXXX), C(C_BIRTH).s(YYYY));
    most(T(AGE, MX), R(AGE).s(XXXX), zero);
    least(T(AGE, MX), R(AGE).s(XXXX), one);
    mul(T(AGE, MY), R(AGE).s(XXXX), R(AGE).s(XXXX));
    mad(T(AGE, MZ), R(AGE).s(XXXX), -two, three);
    mul(T(WAY, MX), R(AGE).s(YYYY), R(AGE).s(ZZZZ));
    mad(T(WAY, MY), R(WAY).s(XXXX), -R(WAY).s(XXXX), R(WAY).s(XXXX));
    mad(T(WAY, MZ), R(WAY).s(XXXX), C(C_WAY).s(YYYY), C(C_WAY).s(XXXX));
    mul(T(WAY, MW), R(WAY).s(YYYY), C(C_WAY).s(ZZZZ));
    mul(T(AT, MXYZ), V(0), R(WAY).s(ZZZZ));
    mul(T(BENT, MXYZ), V(0).s(swz(2, 1, 0, 3)), C(C_SIDE));
    mad(T(AT, MXYZ), R(BENT), R(WAY).s(WWWW), R(AT));
    mad(T(AT, MXYZ), V(kEndSlot).s(XXXX), C(C_STREAK), R(AT));
    for (int i = 0; i < 4; ++i) op(MAC_DPH, ILU_NOP, T(CLIP, 1 << i), R(AT), C(C_VIEW + i), none);
    mad(T(SEEN, MX), R(CLIP).s(WWWW), C(C_FADE).s(XXXX), C(C_FADE).s(YYYY));
    mad(T(SEEN, MY), R(CLIP).s(WWWW), C(C_FADE).s(ZZZZ), C(C_FADE).s(WWWW));
    least(T(SEEN, MX), R(SEEN).s(XXXX), R(SEEN).s(YYYY));
    least(T(SEEN, MX), R(SEEN).s(XXXX), one);
    most(T(SEEN, MX), R(SEEN).s(XXXX), zero);
    most(T(OVER, MW), R(CLIP).s(WWWW), C(C_STREAK).s(WWWW));
    op(MAC_NOP, ILU_RCC, T(OVER, MX), none, none, R(OVER).s(WWWW));
    mul(O(O_POS, MXYZ), R(CLIP), R(OVER).s(XXXX));
    op(MAC_MOV, ILU_NOP, O(O_POS, MW), R(OVER), none, none);
    mad(T(AGE, MY), R(AGE).s(XXXX), -R(AGE).s(XXXX), R(AGE).s(XXXX));
    mul(T(LIGHT, MXYZ), V(kColorSlot), C(C_LIGHT));
    mul(T(LIGHT, MXYZ), R(LIGHT), R(AGE).s(XXXX));
    mad(T(LIGHT, MXYZ), C(C_FLASH), R(AGE).s(YYYY), R(LIGHT));
    mul(O(O_D0, MXYZ), R(LIGHT), R(SEEN).s(XXXX));
    op(MAC_MOV, ILU_NOP, O(O_D0, MW), one, none, none);
    if (work.overflow || !optimize(&work, &made) || made.n * 4u > most_words) return 0;
    memcpy(out, made.words, made.n * 16u);
    return made.n;
}

}  // namespace

// --- what never changes -------------------------------------------------------------------------------------------------------

bool Scene::start(void* memory, void* streamed, uint32_t gpu) {
    static_assert((2 * kStars + kSky + 2 * (kTextMost + kCubeMost)) * sizeof(Vertex) <= kMemory && sizeof(Room) <= kMemory, "kMemory");
    streamed_ = static_cast<uint8_t*>(streamed), gpu_ = gpu;
    program_length_ = make_program(program_, sizeof program_ / 4, *static_cast<Room*>(memory));
    if (!program_length_) return false;
    Chance chance;
    Vertex* to = static_cast<Vertex*>(memory);
    // Two arms with a thin veil of stars between them, and a round core. The larger points come last (picture())
    for (uint32_t i = 0; i < kStars; ++i) {
        const float kind = chance.next();
        float radius, angle, height, bright;
        if (kind < 0.20f) {
            radius = 0.20f * chance.next() * chance.next() + 0.004f, angle = 2 * kPi * chance.next();
            height = 0.30f * radius * chance.around() + 0.012f * chance.around(), bright = 0.55f;
        } else {
            const float along = chance.next();
            radius = 0.07f + 0.93f * (0.35f * along + 0.65f * along * along);
            const bool arm = kind < 0.84f;
            const float spread = arm ? 0.62f * chance.around() * (0.45f + 0.55f * chance.next()) : kPi * chance.around();
            angle = (chance.next() < 0.5f ? 0 : kPi) + 2.05f * logf(radius / 0.07f) + spread;
            height = 0.020f * chance.around(), bright = arm ? 0.80f : 0.38f;
            bright *= 1.1f - 0.45f * radius;
        }
        bright *= 0.55f + 0.75f * chance.next();
        // White gold in the middle, green outside
        const float gold = clamp01(1.18f - 1.55f * radius + 0.25f * chance.around());
        const float r = 0.16f + 0.84f * gold, g = 0.86f - 0.02f * gold, b = 0.42f + 0.10f * gold;
        Vertex v = {radius * cosf(angle), height, radius * sinf(angle), 0, rgb(r * bright, g * bright, b * bright), 0};
        v.birth = clamp01(radius + 0.03f * chance.around());
        to[2 * i] = v;
        v.end = 1;
        to[2 * i + 1] = v;
    }
    to += 2 * kStars;
    for (uint32_t i = 0; i < kSky; ++i) {
        const float cold = chance.next(), bright = 0.18f + 0.5f * chance.next() * chance.next();
        to[i] = {5.0f * (chance.next() - 0.5f), 4.0f * (chance.next() - 0.5f), kSkyDeep * chance.next(), -1,
                 rgb(bright * (0.75f + 0.25f * cold), bright * 0.95f, bright * (1.0f - 0.2f * cold)), 0};
    }
    return true;
}

// --- words ----------------------------------------------------------------------------------------------------------------------

class Scene::Words {
  public:
    explicit Words(uint32_t* at) : first_(at), at_(at) {}
    void set(uint32_t method, uint32_t v) { *at_++ = 1u << 18 | method, *at_++ = v; }
    void many(uint32_t method, const void* from, uint32_t n) {
        *at_++ = n << 18 | method;
        memcpy(at_, from, n * 4), at_ += n;
    }
    void rows(uint32_t row, const float (*from)[4], uint32_t n) {
        set(0x1EA4, row);
        for (; n; ++from, --n) many(0x0B80, from, 4);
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
};

// --- the cube -------------------------------------------------------------------------------------------------------------------

namespace {

void turn(float m[3][3], int a, int b, float angle) {  // m = turn in the plane of axes a and b, after m
    const float c = cosf(angle), s = sinf(angle);
    for (int i = 0; i < 3; ++i) {
        const float x = m[a][i], y = m[b][i];
        m[a][i] = c * x - s * y, m[b][i] = s * x + c * y;
    }
}

}  // namespace

// Eight pieces, the farthest first; of each the faces that look at the camera, then their edges. In pixels.
// Returns how many pieces there are to draw; each has 12 vertices of quads and 24 of lines, black where a face isn't seen.
uint32_t Scene::cube(Vertex* to, const Look& look, const Camera& eye) const {
    const float shrink = 1 - smooth(look.dive * 3.5f);
    if (shrink <= 0) return 0;
    float m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    turn(m, 0, 2, 0.55f * look.seconds + 1.6f * smooth(look.open) + 0.6f), turn(m, 0, 1, 0.42f), turn(m, 1, 2, 0.62f);
    const float open = smooth(look.open), half = 0.25f * (1 - 0.68f * open) * shrink, away = 1.0f * open;
    const float pulse = 0.72f + 0.28f * sinf(look.seconds * 2.6f), leak = (0.95f + 0.05f * open) * pulse;
    struct Piece { int number; float far; } order[8];
    for (int i = 0; i < 8; ++i) {
        const float s[3] = {i & 1 ? 1.0f : -1.0f, i & 2 ? 1.0f : -1.0f, i & 4 ? 1.0f : -1.0f};
        Piece p = {i, m[2][0] * s[0] + m[2][1] * s[1] + m[2][2] * s[2]};
        int at = i;
        for (; at && order[at - 1].far < p.far; --at) order[at] = order[at - 1];
        order[at] = p;
    }
    for (const Piece& piece : order) {
        float x[8], y[8];
        const float s[3] = {piece.number & 1 ? 1.0f : -1.0f, piece.number & 2 ? 1.0f : -1.0f, piece.number & 4 ? 1.0f : -1.0f};
        for (int c = 0; c < 8; ++c) {
            float p[3], v[3];
            for (int k = 0; k < 3; ++k) p[k] = s[k] * half * ((c >> k & 1 ? 1.0f : 0.035f) + away);
            for (int k = 0; k < 3; ++k) v[k] = m[k][0] * p[0] + m[k][1] * p[1] + m[k][2] * p[2];
            const float over = 1 / (eye.far + v[2]);
            x[c] = eye.middle_x + eye.across * v[0] * over, y[c] = eye.middle_y - eye.down * v[1] * over;
        }
        Vertex *quad = to, *line = to + 12;
        to += 36;
        for (int axis = 0; axis < 3; ++axis) {
            const int a = (axis + 1) % 3, b = (axis + 2) % 3;
            for (int out = 0; out < 2; ++out) {
                const int base = out << axis, corner[4] = {base, base | 1 << a, base | 1 << a | 1 << b, base | 1 << b};
                float area = 0;
                for (int k = 0; k < 4; ++k) area += x[corner[k]] * y[corner[(k + 1) & 3]] - x[corner[(k + 1) & 3]] * y[corner[k]];
                const bool turned = (s[0] * s[1] * s[2] > 0) == (out == 1);
                if ((area < 0) == turned) continue;  // looks away
                float facing = m[1][axis] * s[axis] * (out ? 1.0f : -1.0f);
                facing = 0.5f + 0.5f * facing;
                uint32_t color[4], edge[4];
                for (int k = 0; k < 4; ++k) {
                    const int inner = !(corner[k] >> a & 1) + !(corner[k] >> b & 1);  // how close to the cube's cracks
                    const float glow = out ? 0.10f * static_cast<float>(inner * inner) * leak : (0.30f + 0.35f * static_cast<float>(inner)) * leak;
                    color[k] = rgb(0.016f + 0.05f * facing + 0.35f * glow, 0.022f + 0.06f * facing + glow, 0.024f + 0.06f * facing + 0.42f * glow);
                    const float bright = (out ? 0.16f + 0.40f * static_cast<float>(inner) : 0.95f) * leak;
                    edge[k] = rgb(0.42f * bright, 1.05f * bright, 0.52f * bright);
                }
                for (int k = 0; k < 4; ++k) {
                    const int n = (k + 1) & 3;
                    *quad++ = {x[corner[k]], y[corner[k]], 0, -1, color[k], 0};
                    *line++ = {x[corner[k]], y[corner[k]], 0, -1, edge[k], 0};
                    *line++ = {x[corner[n]], y[corner[n]], 0, -1, edge[n], 0};
                }
            }
        }
        while (quad < to - 24) *quad++ = {0, 0, 0, -1, 0, 0};  // at most three faces are seen
        while (line < to) *line++ = {0, 0, 0, -1, 0, 0};
    }
    return 8;
}

// --- words on the screen ----------------------------------------------------------------------------------------------------------

// A point for every pixel of the font. Centered between the safe borders, 52 to 588
uint32_t Scene::text(Vertex* to, uint32_t room, const char* words, int y, int scale, uint32_t color, int most_lines) const {
    using namespace gxb_splash_text;
    uint32_t n = 0;
    const char *at = words, *line = nullptr, *const end = words + text_length(words);
    int32_t length = 0;
    for (int i = 0; i < most_lines && next_line(at, end, 536 / (8 * scale), line, length); ++i, y += 10 * scale) {
        int x = 320 - length * 4 * scale;
        for (int32_t c = 0; c < length; ++c, x += 8 * scale) {
            const uint32_t letter = static_cast<uint8_t>(line[c]);
            const uint8_t* const rows = kFont[letter < 0x20 || letter > 0x7E ? '?' - 0x20 : letter - 0x20];
            for (int row = 0; row < 8; ++row) {
                for (int column = 0; column < 5; ++column) {
                    if (!(rows[row] >> (4 - column) & 1) || n == room) continue;
                    const float half = static_cast<float>(scale) * 0.5f;
                    to[n++] = {static_cast<float>(x + (column + 1) * scale) + half, static_cast<float>(y + row * scale) + half, 0, -1, color, 0};
                }
            }
        }
    }
    return n;
}

// --- a picture ----------------------------------------------------------------------------------------------------------------------

uint32_t Scene::picture(const Look& look, const Surface& on, uint32_t* words) {
    const uint32_t fixed = 2 * kStars + kSky, mine = fixed + turn_ * (kTextMost + kCubeMost);
    turn_ ^= 1;
    Vertex* const changing = reinterpret_cast<Vertex*>(streamed_) + mine;
    Words w(words);

    // Everything the picture depends on, each time: nobody has to keep the chip's state for it. As in nv2a/targets.cpp.
    w.set(0x0110, 0);
    static const uint16_t off[] = {0x02A4, 0x02B4, 0x0300, 0x0304, 0x0308, 0x030C, 0x0310, 0x0314, 0x0318, 0x0328, 0x032C, 0x035C, 0x17BC,
                                   0x1B0C, 0x1B4C, 0x1B8C, 0x1BCC, 0x1E70, 0x1E78};
    for (const uint16_t m : off) w.set(m, 0);
    w.set(0x020C, on.pitch | on.depth_pitch << 16), w.set(0x0210, on.color), w.set(0x0214, on.depth);
    w.set(0x0200, 640u << 16), w.set(0x0204, 480u << 16), w.set(0x0208, 0x0128);
    for (uint32_t i = 0; i < 8; ++i) w.set(0x02C0 + i * 4, 639u << 16), w.set(0x02E0 + i * 4, 479u << 16);
    w.set(0x0290, 0x00100001), w.set(0x0358, 0x01010101), w.set(0x037C, 0x1D01);
    w.set(0x0260, 0), w.set(0x0AA0, 0), w.set(0x0AC0, 0), w.set(0x1E40, 0), w.set(0x1E60, 1);
    w.set(0x0288, 0x00000004), w.set(0x028C, 0x3000);  // the vertex color, alpha 1
    w.set(0x1D9C, 479u << 16), w.set(0x1D98, 639u << 16), w.set(0x1D90, 0xFF000000), w.set(0x1D94, 0xF0);

    w.set(0x1E94, 6), w.set(0x1E98, 0), w.set(0x1E9C, 0);
    for (uint32_t i = 0; i < program_length_; ++i) w.many(0x0B00, program_ + i * 4, 4);
    w.set(0x1EA0, 0);
    for (uint32_t i = 0; i < 16; ++i) {
        const uint32_t kind = i == 0 ? 0x42 : i == kColorSlot ? 0x40 : i == kEndSlot ? 0x12 : 0;
        w.set(0x1760 + i * 4, kind ? kind | sizeof(Vertex) << 8 : 2);
    }
    // Every second vertex of the stars is a line's far end. Points leave those out
    const auto stream = [&](uint32_t first, uint32_t stride) {
        const uint32_t at = gpu_ + first * static_cast<uint32_t>(sizeof(Vertex));
        const uint32_t size = stride * static_cast<uint32_t>(sizeof(Vertex)) << 8;
        w.set(0x1760, 0x42 | size), w.set(0x1760 + kColorSlot * 4, 0x40 | size), w.set(0x1760 + kEndSlot * 4, 0x12 | size);
        w.set(0x1720, at), w.set(0x1720 + kColorSlot * 4, at + 16), w.set(0x1720 + kEndSlot * 4, at + 20);
        w.set(0x1710, 0);  // INVALIDATE_VERTEX_CACHE_FILE
    };

    const float wide = look.wide ? 0.75f : 1.0f, dive = clamp01(look.dive), rush = dive * dive;
    const float light = (look.error ? 0.22f : 1.0f) * (1 - smooth((dive - 0.72f) / 0.28f)), open = smooth(look.open);
    float rows[C_ROWS][4] = {};
    rows[C_NUMBERS][1] = 1, rows[C_NUMBERS][2] = 2, rows[C_NUMBERS][3] = 3;
    rows[C_SIDE][0] = 1, rows[C_SIDE][2] = -1;

    // The camera looks along z. `far`: from it to the galaxy's middle
    const float far = 2.80f - 3.00f * rush, middle_y = 184.0f + 56.0f * smooth(dive * 2);
    const float across = 640.0f * wide, down = 640.0f;
    const auto camera = [&](const float m[3][3], float z) {
        for (int i = 0; i < 3; ++i) {
            rows[0][i] = across * m[0][i] + 320.0f * m[2][i];
            rows[1][i] = -down * m[1][i] + middle_y * m[2][i];
            rows[2][i] = 0, rows[3][i] = m[2][i];
        }
        rows[0][3] = 320.0f * z, rows[1][3] = middle_y * z, rows[2][3] = 0, rows[3][3] = z;
    };
    const auto fade = [&](float near_from, float near_to, float far_from, float far_to) {
        rows[C_FADE][0] = 1 / (near_to - near_from), rows[C_FADE][1] = -near_from * rows[C_FADE][0];
        rows[C_FADE][2] = -1 / (far_to - far_from), rows[C_FADE][3] = -far_to * rows[C_FADE][2];
        rows[C_STREAK][3] = near_from;
    };
    const auto lit = [&](float r, float g, float b) { rows[C_LIGHT][0] = r, rows[C_LIGHT][1] = g, rows[C_LIGHT][2] = b; };
    const auto flash = [&](float v) { rows[C_FLASH][0] = 0.25f * v, rows[C_FLASH][1] = 1.0f * v, rows[C_FLASH][2] = 0.45f * v; };

    w.set(0x0304, 1), w.set(0x0344, 1), w.set(0x0348, 1), w.set(0x0350, 0x8006);  // light adds up

    // The sky drifts toward the camera, twice behind itself
    float still[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    rows[C_BIRTH][1] = 1, rows[C_WAY][0] = 1;
    fade(0.25f, 0.8f, 4.6f, 5.9f), lit(light, light, light);
    rows[C_STREAK][2] = 1.6f * rush;
    const float moved = fmodf(0.16f * look.seconds + 5.0f * rush, kSkyDeep);
    stream(2 * kStars, 1);
    w.set(0x043C, 2 * 8);
    for (int i = 0; i < 2; ++i) {
        camera(still, static_cast<float>(i) * kSkyDeep - moved);
        w.rows(0, rows, C_ROWS);
        w.draw(1, 0, kSky);
    }

    // The galaxy: faint all of it, then what the progress has lit
    float m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    turn(m, 0, 2, 0.22f * look.seconds), turn(m, 1, 2, -0.56f), turn(m, 0, 1, 0.14f);
    camera(m, far);
    fade(0.10f, 0.45f, 50, 60);
    rows[C_WAY][0] = 0.03f, rows[C_WAY][1] = 0.97f, rows[C_WAY][2] = 2.4f;
    const float streak = 0.85f * smooth(dive * 1.6f);
    for (int i = 0; i < 3; ++i) rows[C_STREAK][i] = m[2][i] * streak;
    const auto stars = [&] {
        if (streak > 0.004f) {
            stream(0, 1);
            w.set(0x0380, 2 * 8);
            w.draw(2, 0, 2 * kStars);
            return;
        }
        stream(0, 2);
        const uint32_t large = kStars / 9;
        w.set(0x043C, 2 * 8), w.draw(1, large, kStars - large);
        w.set(0x043C, 3 * 8), w.draw(1, 0, large);
    };
    if (open > 0) {
        const float faint = 0.10f * open * light;
        lit(0.5f * faint, faint, 0.8f * faint);
        w.rows(0, rows, C_ROWS);
        stars();
        constexpr float kQuick = 7;
        rows[C_BIRTH][0] = -kQuick, rows[C_BIRTH][1] = clamp01(look.progress) * (kQuick + 1);
        const float each = (0.85f - 0.6f * smooth(streak * 2)) * light;  // a line covers far more than a point
        lit(each, each, each), flash(2.2f * light);
        w.rows(0, rows, C_ROWS);
        stars();
        flash(0), rows[C_BIRTH][0] = 0, rows[C_BIRTH][1] = 1;
    }

    // From here on in pixels
    const uint32_t pieces = cube(changing, look, {across, down, 320.0f, middle_y, far});
    camera(still, 1);
    for (int i = 0; i < 2; ++i) rows[i][0] = i == 0, rows[i][1] = i == 1, rows[i][2] = rows[i][3] = 0;
    rows[C_WAY][0] = 1, rows[C_WAY][1] = rows[C_WAY][2] = 0, rows[C_STREAK][0] = rows[C_STREAK][1] = rows[C_STREAK][2] = 0;
    fade(0.1f, 0.2f, 50, 60), lit(light, light, light);
    w.rows(0, rows, C_ROWS);
    stream(mine, 1);
    w.set(0x0304, 0), w.set(0x0380, 2 * 8);
    for (uint32_t i = 0; i < pieces; ++i) w.draw(8, i * 36, 12), w.draw(2, i * 36 + 12, 24);

    const float words_light = 1 - smooth(dive * 5);
    if (words_light <= 0) return w.count();
    lit(words_light, words_light, words_light);
    w.rows(C_LIGHT, rows + C_LIGHT, 1);
    uint32_t at = kCubeMost;
    const auto say = [&](const char* what, int y, int scale, uint32_t color, int lines) {
        if (!what || !*what) return;
        const uint32_t n = text(changing + at, kCubeMost + kTextMost - at, what, y, scale, color, lines);
        w.set(0x043C, static_cast<uint32_t>(scale) * 8);
        w.draw(1, at, n);
        at += n;
    };
    if (look.error) {
        say("ERROR", 60, 4, 0xFFFF5040, 1);
        const int32_t length = gxb_splash_text::text_length(look.error);
        const int scale = gxb_splash_text::count_lines(look.error, length, 22) <= 8 ? 3 : 2, lines = gxb_splash_text::count_lines(look.error, length, 67 / scale);
        say(look.error, 236 - lines * 5 * scale, scale, 0xFFF0F0F0, 280 / (10 * scale));
        say(look.step, 412, 2, 0xFF8A93A0, 1);
        return w.count();
    }
    say(look.title, 366, 3, 0xFFF0F0F0, 1);
    say(look.step, 400, 2, 0xFF8A93A0, 2);
    return w.count();
}

}  // namespace gxb::splash

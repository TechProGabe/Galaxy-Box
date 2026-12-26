/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Draws the same description as files.h writes, without the game's classes, the GX layer or the chip: from what a layout means.
 * A pixel's color is worked out at its center in the layout's own units, from texels between 0 and 1. */
#ifndef GXB_TESTS_LAYOUT2D_REFERENCE_H
#define GXB_TESTS_LAYOUT2D_REFERENCE_H
#include <algorithm>
#include <functional>
#include <utility>

#include "files.h"

namespace reference {
using files::Color;

struct Place { double a, b, c, d, x, y; };          /* x' = a x + b y + x; y points up */
inline Place then(const Place& p, const Place& q) {
    return {p.a * q.a + p.b * q.c, p.a * q.b + p.b * q.d, p.c * q.a + p.d * q.c, p.c * q.b + p.d * q.d, p.a * q.x + p.b * q.y + p.x, p.c * q.x + p.d * q.y + p.y};
}

inline Color sample(const files::Texture& t, const files::Layer& l, double u, double v) {
    const double s = l.rotate * 3.14159265358979 / 180, cr = cos(s), sr = sin(s), x = (u - 0.5) * l.sx, y = (v - 0.5) * l.sy;
    u = (cr * x - sr * y + 0.5 + l.tx) * t.w, v = (sr * x + cr * y + 0.5 + l.ty) * t.h;
    const auto wrap = [](int i, int n, int mode) {
        if (mode == 1) return (i % n + n) % n;
        if (mode == 2) { const int k = (i % (2 * n) + 2 * n) % (2 * n); return k < n ? k : 2 * n - 1 - k; }
        return i < 0 ? 0 : i >= n ? n - 1 : i;
    };
    const auto at = [&](int i, int k) { return t.at(wrap(i, t.w, l.wrap_s), wrap(k, t.h, l.wrap_t)); };
    if (l.near) return at((int)floor(u + 1e-6), (int)floor(v + 1e-6));
    const double fx = floor(u - 0.5), fy = floor(v - 0.5), a = u - 0.5 - fx, b = v - 0.5 - fy;
    const Color p = at((int)fx, (int)fy), q = at((int)fx + 1, (int)fy), r = at((int)fx, (int)fy + 1), w = at((int)fx + 1, (int)fy + 1);
    const auto mix = [&](float Color::*c) { return (float)((p.*c * (1 - a) + q.*c * a) * (1 - b) + (r.*c * (1 - a) + w.*c * a) * b); };
    return {mix(&Color::r), mix(&Color::g), mix(&Color::b), mix(&Color::a)};
}

inline Color each(const Color& a, const Color& b, const std::function<float(float, float)>& f) {
    const auto c = [&](float x, float y) { const float v = f(x, y); return v < 0 ? 0 : v > 1 ? 1 : v; };
    return {c(a.r, b.r), c(a.g, b.g), c(a.b, b.b), c(a.a, b.a)};
}
inline Color times(const Color& a, const Color& b) { return each(a, b, [](float x, float y) { return x * y; }); }
inline Color of(const std::array<int, 4>& c) { return {c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f}; }
/* The two colors of a material: black in the picture becomes one, white the other */
inline Color mapped(const files::Material& m, const Color& t) {
    const Color k = of(m.black), w = of(m.white);
    const auto c = [](float a, float b, float t) { const float v = a + (b - a) * t; return v < 0 ? 0 : v > 1 ? 1 : v; };
    return {c(k.r, w.r, t.r), c(k.g, w.g, t.g), c(k.b, w.b, t.b), c(k.a, w.a, t.a)};
}

struct Screen {
    int w = 640, h = 480, top = 12;                 /* 456 lines in the middle of 480 */
    double sx = 640 / 608.0, sy = 1;
    int lines = 456;
    std::vector<Color> pixels = std::vector<Color>(640 * 480);
    std::vector<uint8_t> edge = std::vector<uint8_t>(640 * 480);      /* 1: so close to an edge that rounding decides */
    void clear(Color c) { std::fill(pixels.begin(), pixels.end(), c), std::fill(edge.begin(), edge.end(), 0); }

    /* A rectangle in the pane's units, y down. uv and colors for left top, right top, left bottom, right bottom */
    void quad(const Place& p, double x, double y, double w_, double h_, const std::vector<std::array<float, 8>>& uv, const std::array<Color, 4>& colors,
              const std::function<Color(const std::vector<std::array<double, 2>>&)>& shade) {
        double at[4][2];
        for (int i = 0; i < 4; i++) {
            const double lx = x + (i & 1 ? w_ : 0), ly = -(y + (i & 2 ? h_ : 0));
            at[i][0] = (p.a * lx + p.b * ly + p.x) * sx + w / 2.0, at[i][1] = top + lines / 2.0 - (p.c * lx + p.d * ly + p.y) * sy;
        }
        static const int halves[2][3] = {{0, 1, 3}, {0, 3, 2}};
        double lo[2] = {1e9, 1e9}, hi[2] = {-1e9, -1e9};
        for (auto& v : at) for (int k = 0; k < 2; k++) lo[k] = std::min(lo[k], v[k]), hi[k] = std::max(hi[k], v[k]);
        for (int py = std::max(top, (int)floor(lo[1])); py < std::min(top + lines, (int)ceil(hi[1]) + 1); py++)
            for (int px = std::max(0, (int)floor(lo[0])); px < std::min(w, (int)ceil(hi[0]) + 1); px++) {
                for (int t = 0; t < 2; t++) {
                    const double *a = at[halves[t][0]], *b = at[halves[t][1]], *c = at[halves[t][2]], cx = px + 0.5, cy = py + 0.5;
                    const double area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
                    if (fabs(area) < 1e-9) continue;
                    double e[3] = {((c[0] - b[0]) * (cy - b[1]) - (c[1] - b[1]) * (cx - b[0])) / area, ((a[0] - c[0]) * (cy - c[1]) - (a[1] - c[1]) * (cx - c[0])) / area, 0};
                    e[2] = 1 - e[0] - e[1];
                    /* the distance to each side in pixels; the diagonal belongs to one half and is no edge */
                    const double *v[3] = {a, b, c};
                    bool in = true, near = false;
                    for (int i = 0; i < 3; i++) {
                        const double *p1 = v[(i + 1) % 3], *p2 = v[(i + 2) % 3], away = e[i] * fabs(area) / hypot(p2[0] - p1[0], p2[1] - p1[1]);
                        const bool diagonal = i == (t ? 2 : 1);
                        if (!diagonal) near |= fabs(away) < 0.02;
                        in &= diagonal && t ? away > 0 : away >= 0;
                    }
                    double all = true;
                    for (double k : e) all = all && k > -0.05;
                    if (near && all) edge[(size_t)(py * w + px)] = 1;
                    if (!in) continue;
                    std::vector<std::array<double, 2>> here(uv.size());
                    Color ras = {0, 0, 0, 0};
                    for (int i = 0; i < 3; i++) {
                        const int n = halves[t][i];
                        for (size_t u = 0; u < uv.size(); u++) here[u][0] += e[i] * uv[u][(size_t)n * 2], here[u][1] += e[i] * uv[u][(size_t)n * 2 + 1];
                        const Color& q = colors[(size_t)n];
                        ras.r += (float)e[i] * q.r, ras.g += (float)e[i] * q.g, ras.b += (float)e[i] * q.b, ras.a += (float)e[i] * q.a;
                    }
                    const Color s = times(shade(here), ras);
                    Color& to = pixels[(size_t)(py * w + px)];
                    const float k = s.a;
                    to = {s.r * k + to.r * (1 - k), s.g * k + to.g * (1 - k), s.b * k + to.b * (1 - k), 1};
                    break;
                }
            }
    }
};

struct Drawer {
    Screen& to;
    const files::Layout& layout;
    bool wide;

    Color shade(const files::Material& m, const std::vector<std::array<double, 2>>& uv) const {
        const auto texture = [&](size_t i) {
            /* TEXn reads the pane's nth coordinates */
            const auto at = i < uv.size() ? uv[i] : std::array<double, 2>{0, 0};
            return sample(*layout.textures[(size_t)m.layers[i].texture], m.layers[i], at[0], at[1]);
        };
        const size_t n = m.layers.size();
        if (!n) return of(m.white);
        Color c = texture(0);
        if (n == 2) {
            const float k = m.konst[3][3] / 255.0f;
            c = each(texture(1), c, [&](float second, float first) { return second * (1 - k) + first * k; });
        } else if (n > 2) {
            static const int from[8][2] = {{3, 3}, {3, 2}, {3, 1}, {3, 0}, {2, 3}, {2, 2}, {2, 1}, {2, 0}};
            Color sum = {0, 0, 0, 0};
            for (size_t i = 0; i < n; i++) {
                const float k = m.konst[(size_t)from[i][0]][(size_t)from[i][1]] / 255.0f;
                sum = each(texture(i), sum, [&](float t, float s) { return s + t * k; });
            }
            c = sum;
        }
        return mapped(m, c);
    }
    static std::array<Color, 4> faded(const std::array<std::array<int, 4>, 4>& c, int alpha) {
        std::array<Color, 4> out;
        for (size_t i = 0; i < 4; i++) out[i] = of({c[i][0], c[i][1], c[i][2], c[i][3] * alpha / 255});
        return out;
    }

    void text(const files::Pane& p, const Place& at, int alpha, double x, double y) const {
        const files::Font& f = *layout.fonts[(size_t)p.font];
        const files::Material& m = layout.materials[(size_t)p.material];
        const double sx = p.font_w / f.width, sy = p.font_h / f.height, step = f.line_feed * sy + p.lines;
        struct Line { std::u16string text; double width = 0; };
        std::vector<Line> lines(1);
        for (const char16_t c : p.text) {
            if (c == '\n') { lines.emplace_back(); continue; }
            Line* l = &lines.back();
            const double wide_ = f.glyphs[(size_t)f.find(c)].advance * sx, gap = l->text.empty() ? 0 : p.space;
            if (!l->text.empty() && l->width + gap + wide_ > p.w + 1e-4) lines.emplace_back(), l = &lines.back(), l->width = wide_;
            else l->width += gap + wide_;
            l->text += c;
        }
        double w = 0;
        for (const Line& l : lines) w = std::max(w, l.width);
        const double h = lines.size() == 1 ? step : (double)(lines.size() - 1) * step + p.font_h;
        x += (p.w - w) * (p.place % 3) / 2, y += (p.h - h) * (p.place / 3) / 2;
        const double side = p.align ? (p.align - 1) / 2.0 : (p.place % 3) / 2.0;
        std::array<std::array<int, 4>, 4> colors = {p.colors[0], p.colors[0], p.colors[1], p.colors[1]};
        for (const Line& l : lines) {
            double pen = x + (w - l.width) * side;
            for (const char16_t c : l.text) {
                const int g = f.find(c), cell = g % (f.row * f.line);
                const files::Glyph& a = f.glyphs[(size_t)g];
                const files::Texture& sheet = f.sheets[(size_t)(g / (f.row * f.line))];
                const float cx = (float)(cell % f.row * (f.cell_w + 1) + 1), cy = (float)(cell / f.row * (f.cell_h + 1) + 1);
                const float u0 = cx / (float)f.sheet_w, v0 = cy / (float)f.sheet_h, u1 = (cx + (float)a.width) / (float)f.sheet_w, v1 = (cy + (float)f.cell_h) / (float)f.sheet_h;
                to.quad(at, pen + a.left * sx, y, a.width * sx, f.cell_h * sy, {{u0, v0, u1, v0, u0, v1, u1, v1}}, faded(colors, alpha),
                        [&](const std::vector<std::array<double, 2>>& uv) {
                            const Color t = sample(sheet, files::Layer{0}, uv[0][0], uv[0][1]);
                            const bool plain = m.black == std::array<int, 4>{0, 0, 0, 0} && m.white == std::array<int, 4>{255, 255, 255, 255};
                            return !plain ? mapped(m, t) : f.format ? t : Color{1, 1, 1, t.a};
                        });
                pen += a.advance * sx + p.space;
            }
            y += step;
        }
    }

    /* A frame's corner of the texture stays in the window's corner; the rest repeats. `flip` as in lyt: 0 none, 1 left-right,
     * 2 up-down, 3 a quarter turn, 4 half a turn, 5 three quarters */
    void piece(const files::Pane& p, const Place& at, int alpha, const files::Frame& f, double x, double y, double w, double h, int corner) const {
        const files::Material& m = layout.materials[(size_t)f.material];
        if (m.layers.empty() || w <= 0 || h <= 0) return;
        const files::Texture& t = *layout.textures[(size_t)m.layers[0].texture];
        const bool turned = f.flip == 3 || f.flip == 5;
        const float u = (float)(w / (turned ? t.h : t.w)), v = (float)(h / (turned ? t.w : t.h));
        std::array<float, 8> uv;
        for (int i = 0; i < 4; i++) {
            /* how far this corner of the piece is from the window's corner, then where that is in the texture */
            const bool right = corner == 1 || corner == 3, low = corner >= 2;
            float a = right ? 1 - (i & 1 ? 0 : u) : (i & 1 ? u : 0), b = low ? 1 - (i & 2 ? 0 : v) : (i & 2 ? v : 0);
            switch (f.flip) {
            case 1: a = 1 - a; break;
            case 2: b = 1 - b; break;
            case 3: std::swap(a, b), b = 1 - b; break;
            case 4: a = 1 - a, b = 1 - b; break;
            case 5: std::swap(a, b), a = 1 - a; break;
            }
            uv[(size_t)i * 2] = a, uv[(size_t)i * 2 + 1] = b;
        }
        to.quad(at, x, y, w, h, {uv}, faded(files::Pane{}.colors, alpha), [&](const std::vector<std::array<double, 2>>& c) { return shade(m, c); });
        (void)p;
    }

    void window(const files::Pane& p, const Place& at, int alpha, double x, double y) const {
        double l = 0, r = 0, t = 0, b = 0;
        const auto size = [&](size_t i, double* w, double* h) {
            const files::Material& m = layout.materials[(size_t)p.frames[i].material];
            if (!m.layers.empty()) *w = layout.textures[(size_t)m.layers[0].texture]->w, *h = layout.textures[(size_t)m.layers[0].texture]->h;
        };
        if (!p.frames.empty()) size(0, &l, &t), size(p.frames.size() == 1 ? 0 : 3, &r, &b);
        const files::Material& m = layout.materials[(size_t)p.material];
        to.quad(at, x + l - p.inflation[0], y + t - p.inflation[2], p.w - l + p.inflation[0] - r + p.inflation[1], p.h - t + p.inflation[2] - b + p.inflation[3],
                p.uv, faded(p.colors, alpha), [&](const std::vector<std::array<double, 2>>& uv) { return shade(m, uv); });
        const double w = p.w, h = p.h;
        if (p.frames.size() == 1 || p.frames.size() == 4) {
            /* each corner's piece runs along one side */
            const int m1 = p.frames[0].material;
            const auto f = [&](size_t i, int flip) { return p.frames.size() == 1 ? files::Frame{m1, flip} : p.frames[i]; };
            piece(p, at, alpha, f(0, 0), x, y, w - r, t, 0);
            piece(p, at, alpha, f(1, 1), x + w - r, y, r, h - b, 1);
            piece(p, at, alpha, f(3, 4), x + l, y + h - b, w - l, b, 3);
            piece(p, at, alpha, f(2, 2), x, y + t, l, h - t, 2);
        } else if (p.frames.size() == 8) {
            piece(p, at, alpha, p.frames[0], x, y, l, t, 0);
            piece(p, at, alpha, p.frames[6], x + l, y, w - l - r, t, 0);
            piece(p, at, alpha, p.frames[1], x + w - r, y, r, t, 1);
            piece(p, at, alpha, p.frames[5], x + w - r, y + t, r, h - t - b, 1);
            piece(p, at, alpha, p.frames[3], x + w - r, y + h - b, r, b, 3);
            piece(p, at, alpha, p.frames[7], x + l, y + h - b, w - l - r, b, 3);
            piece(p, at, alpha, p.frames[2], x, y + h - b, l, b, 2);
            piece(p, at, alpha, p.frames[4], x, y + t, l, h - t - b, 2);
        }
    }

    void pane(const files::Pane& p, const Place& outer, float above, bool fades) const {
        if (!p.visible) return;
        const double s = p.rotate * 3.14159265358979 / 180, kx = wide && p.adjusts ? 0.75 : 1;
        const Place at = then(outer, {cos(s) * p.sx * kx, -sin(s) * p.sy, sin(s) * p.sx * kx, cos(s) * p.sy, p.x, p.y});
        const int alpha = fades ? (int)((float)p.alpha * above) : p.alpha;
        const double x = -p.w * (p.base % 3) / 2, y = -p.h * (p.base / 3) / 2;
        if (p.kind == files::PICTURE) {
            const files::Material& m = layout.materials[(size_t)p.material];
            to.quad(at, x, y, p.w, p.h, p.uv, faded(p.colors, alpha), [&](const std::vector<std::array<double, 2>>& uv) { return shade(m, uv); });
        }
        if (p.kind == files::TEXT) text(p, at, alpha, x, y);
        if (p.kind == files::WINDOW) window(p, at, alpha, x, y);
        const bool more = p.passes_alpha && p.alpha != 255;
        for (const files::Pane& q : p.inside) pane(q, at, more ? above * (float)p.alpha / 255 : above, fades || more);
    }
    void draw() const { pane(layout.root, {1, 0, 0, 1, 0, 0}, 1, false); }
};

} /* namespace reference */
#endif

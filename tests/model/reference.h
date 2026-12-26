/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Draws the same description as models.h writes, without the game's classes, the GX layer or the chip: matrices in doubles, a plain
 * triangle at a time, each pixel's color worked out at its center. */
#ifndef GXB_TESTS_MODEL_REFERENCE_H
#define GXB_TESTS_MODEL_REFERENCE_H
#include <algorithm>

#include "../layout2d/reference.h"
#include "models.h"

namespace reference3d {
using models::Matrix;
using reference::Color;
using Point = std::array<double, 3>;

struct Lamp { Point at = {{0, 0, 0}}; Color color = {1, 1, 1, 1}; };       /* place as the camera sees it */
struct Corner { double x, y, z, w; Color c; double u, v; };

struct Screen {
    double wide = 1.4, tall = 1.0, near = 10, far = 10000;      /* the projection's slopes */
    Lamp lamp;
    Matrix eye;                                     /* when the model was opened */
    std::vector<Color> pixels = std::vector<Color>(640 * 480);
    std::vector<double> depth = std::vector<double>(640 * 480);
    std::vector<uint8_t> edge = std::vector<uint8_t>(640 * 480);
    void clear(Color c) { std::fill(pixels.begin(), pixels.end(), c), std::fill(depth.begin(), depth.end(), 1.0), std::fill(edge.begin(), edge.end(), 0); }

    /* GX's projection, and its viewport of 640 x 456 lines from line 12 on */
    Corner project(const Point& p, const Color& c, double u, double v) const {
        const double w = -p[2], z = (near * p[2] + near * far) / (near - far);
        return {320 + p[0] / wide / w * 320, 12 + 228 - p[1] / tall / w * 228, 1 + z / w, w, c, u, v};
    }
    void triangle(const models::Material& m, const files::Texture* t, const Corner& a, const Corner& b, const Corner& c) {
        const double area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);     /* above 0: clockwise, which is the front */
        if (fabs(area) < 1e-9 || (m.cull == 2 && area < 0) || (m.cull == 1 && area > 0)) return;
        const Corner* const at[3] = {&a, &b, &c};
        const int x0 = std::max(0, (int)floor(std::min({a.x, b.x, c.x}))), x1 = std::min(639, (int)ceil(std::max({a.x, b.x, c.x})));
        const int y0 = std::max(12, (int)floor(std::min({a.y, b.y, c.y}))), y1 = std::min(467, (int)ceil(std::max({a.y, b.y, c.y})));
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                const double cx = x + 0.5, cy = y + 0.5;
                double e[3], nearest = 1e9;
                bool in = true;
                for (int i = 0; i < 3; i++) {
                    const Corner &p = *at[(i + 1) % 3], &q = *at[(i + 2) % 3];
                    e[i] = ((q.x - p.x) * (cy - p.y) - (q.y - p.y) * (cx - p.x)) / area;
                    const double away = e[i] * fabs(area) / hypot(q.x - p.x, q.y - p.y);
                    nearest = std::min(nearest, away), in &= away >= 0;
                }
                const size_t i = (size_t)(y * 640 + x);
                if (fabs(nearest) < 0.03) edge[i] = 1;      /* rounding decides whether it is in */
                if (!in) continue;
                const double z = e[0] * a.z + e[1] * b.z + e[2] * c.z;
                if (fabs(z - depth[i]) < 2e-6 && z < 0.999999) edge[i] = 1;
                if (z > depth[i]) continue;
                double k[3], sum = 0;
                for (int n = 0; n < 3; n++) k[n] = e[n] / at[n]->w, sum += k[n];
                Color ras = {0, 0, 0, 0};
                double u = 0, v = 0;
                for (int n = 0; n < 3; n++) {
                    const float f = (float)(k[n] / sum);
                    const Color& q = at[n]->c;
                    ras.r += f * q.r, ras.g += f * q.g, ras.b += f * q.b, ras.a += f * q.a;
                    u += k[n] / sum * at[n]->u, v += k[n] / sum * at[n]->v;
                }
                Color s = ras;
                if (t) {
                    files::Layer l{};
                    l.wrap_s = l.wrap_t = 1, l.sx = l.sy = 1;
                    s = reference::times(reference::sample(*t, l, u, v), ras);
                }
                if (m.registers) {
                    s = reference::times(s, reference::of(m.c0));
                    s = reference::times(s, reference::of({{m.k0[0], m.k0[1], m.k0[2], m.k0[3]}}));
                }
                if (m.mode == 2) {
                    if (fabs(s.a * 255 - 127.5) < 3) edge[i] = 1;
                    if (s.a * 255 < 127.5) continue;
                }
                if (m.mode == 4) {
                    const float f = s.a;
                    const Color& to = pixels[i];
                    pixels[i] = {s.r * f + to.r * (1 - f), s.g * f + to.g * (1 - f), s.b * f + to.b * (1 - f), 1};
                } else pixels[i] = s, depth[i] = z;
            }
    }

    static Point unit(const Point& p) { const double l = sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]); return l > 0 ? Point{{p[0] / l, p[1] / l, p[2] / l}} : p; }
    static double dot(const Point& a, const Point& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
    /* What J3D leaves of a matrix whose shape always faces the camera */
    static Matrix facing(const Matrix& a, int type) {
        double l[3];
        for (int k = 0; k < 3; k++) l[k] = sqrt(a.m[0][k] * a.m[0][k] + a.m[1][k] * a.m[1][k] + a.m[2][k] * a.m[2][k]);
        Matrix r = a;
        for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++) r.m[i][k] = i == k ? l[k] : 0;
        if (type == GXB_MTX_Y_BILLBOARD) {              /* the upright one keeps its own y axis */
            const double s = l[2] / hypot(a.m[2][1], a.m[1][1]);
            for (int i = 0; i < 3; i++) r.m[i][1] = a.m[i][1];
            r.m[1][2] = -a.m[2][1] * s, r.m[2][2] = a.m[1][1] * s;
        }
        return r;
    }

    /* One shape. `matrices`: what palettes count, already as the camera sees them */
    void shape(const models::Model& model, int number, const std::vector<Matrix>& matrices) {
        const models::Shape& s = model.shapes[(size_t)number];
        const models::Material& m = model.materials[(size_t)number];
        const files::Texture* const t = m.texture < 0 ? nullptr : model.textures[(size_t)m.texture];
        for (const models::Batch& b : s.batches) {
            const auto corner = [&](size_t i) {
                const models::Vertex& v = s.v[b.index[i]];
                const Matrix& own = matrices[b.palette[(size_t)(s.skinned ? v.slot : 0)]];
                const Matrix now = s.skinned || s.type == GXB_MTX_SINGLE ? own : facing(own, s.type);
                const Point p = now.at({{v.p[0], v.p[1], v.p[2]}}), n = unit(now.at({{v.n[0], v.n[1], v.n[2]}}, 0));
                const auto of = [](const Color8& c) { return Color{c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f}; };
                Color c = m.vertex_color && s.colors ? of(v.c) : of(m.color);
                if (m.light) {
                    const double f = std::max(0.0, dot(n, unit({{lamp.at[0] - p[0], lamp.at[1] - p[1], lamp.at[2] - p[2]}})));
                    const Color a = of(m.ambient);
                    const auto lit = [&](float c, float ambient, float lamp) { return c * std::min(1.0f, ambient + (float)f * lamp); };
                    c = {lit(c.r, a.r, lamp.color.r), lit(c.g, a.g, lamp.color.g), lit(c.b, a.b, lamp.color.b), c.a};
                }
                /* the texture's own matrix, around its middle */
                const double turn = m.move.turn * 3.14159265358979323846 / 32768, cr = cos(turn), sr = sin(turn), x = v.u - 0.5, y = v.v - 0.5;
                double tu = m.move.sx * (cr * x - sr * y) + 0.5 + m.move.tx, tv = m.move.sy * (sr * x + cr * y) + 0.5 + m.move.ty;
                if (m.source == 1) {
                    /* A picture of the surroundings, by the normal as the camera sees it. A stiff shape's matrix is in the list made when
                     * the model was opened: the camera of then, without the model's own turns (docs/model-format.md, "MAT3") */
                    const Point q = s.skinned ? n : unit(eye.at({{v.n[0], v.n[1], v.n[2]}}, 0));
                    tu = q[0] * 0.5 + 0.5, tv = -q[1] * 0.5 + 0.5;
                }
                return project(p, c, tu, tv);
            };
            const size_t n = b.index.size();
            if (b.strip) for (size_t i = 0; i + 2 < n; i++) i & 1 ? triangle(m, t, corner(i + 1), corner(i), corner(i + 2)) : triangle(m, t, corner(i), corner(i + 1), corner(i + 2));
            else for (size_t i = 0; i + 2 < n; i += 3) triangle(m, t, corner(i), corner(i + 1), corner(i + 2));
        }
    }
    using Color8 = models::Color8;
};

/* The game's order: solid shapes and those with holes, then see-through ones. `hidden` has a bit for each shape */
inline void model(Screen& to, const models::Model& m, const Matrix& view, const Matrix& base, const std::vector<models::Pose>& poses = {}, unsigned hidden = 0, int only = 0) {
    std::vector<Matrix> all = m.draw_matrices(poses);
    for (Matrix& x : all) x = view * base * x;
    for (int pass = 1; pass <= 2; pass++)
        for (size_t i = 0; i < m.shapes.size(); i++)
            if ((m.materials[i].mode == 4) == (pass == 2) && !(hidden >> i & 1) && (!only || only == pass)) to.shape(m, (int)i, all);
}

} /* namespace reference3d */
#endif

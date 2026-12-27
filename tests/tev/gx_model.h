// gx_model.h - software GX TEV, for tests only.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Integer behavior as documented by Dolphin's software renderer (Tev.cpp, read, not copied): registers are 11-bit
// signed, inputs a, b and c are cut to 8 bits, the lerp works in 256ths with c + (c >> 7), and rounding comes after
// the scale. One deliberate difference: for a subtracting alpha stage Dolphin's software path rounds the other way
// from its color path and from its hardware renderers, so that x - 0 loses a step. This model rounds both alike.
//
// Shares only the State struct with the compiler, none of its code.
#pragma once
#include <cstdint>
#include "../../src/gx/tev/tev.h"

struct GxInputs {
    uint8_t tex[256][4];       // by the stage's tex byte (map | coordinate << 4)
    uint8_t ras[2][4];
    int16_t reg[4][4];         // PREV, REG0..2
    uint8_t konst[4][4];
};

struct GxOutput {
    int color[4];
    bool pass;                 // alpha compare
};

namespace gx_model {

inline bool compare(int func, int a, int ref) {
    const bool lt = a < ref, eq = a == ref;
    return ((func & 1) && lt) || ((func & 2) && eq) || ((func & 4) && !lt && !eq);   // GXCompare is a bit set
}
inline bool alpha_pass(const gxb::tev::State& s, int alpha) {
    const bool p = compare(s.acomp & 7, alpha, s.aref0), q = compare(s.acomp >> 4 & 7, alpha, s.aref1);
    switch (s.alogic) {
        case 0: return p && q;
        case 1: return p || q;
        case 2: return p != q;
        default: return p == q;
    }
}

inline int konst(const GxInputs& in, int sel, int ch) {
    if (sel < 8) return sel == 0 ? 255 : (8 - sel) * 32 - (sel < 4 ? 1 : 0);
    if (sel >= 12 && sel < 16) return ch == 3 ? 0 : in.konst[sel - 12][ch];
    if (sel >= 16 && sel < 32) return in.konst[(sel - 16) % 4][(sel - 16) / 4];
    return 0;
}

inline int combine(int op, int bias, int scale, bool clamp, int a, int b, int c, int d) {
    a &= 255; b &= 255; c &= 255;
    const int shl = scale == 1 ? 1 : scale == 2 ? 2 : 0;
    const int c256 = c + (c >> 7);
    int l = (a * (256 - c256) + b * c256) << shl;
    if (scale != 3) l += op ? 127 : 128;
    l >>= 8;
    const int add = bias == 1 ? 128 : bias == 2 ? -128 : 0;
    int r = (d + add) * (1 << shl) + (op ? -l : l);
    if (scale == 3) r >>= 1;
    const int lo = clamp ? 0 : -1024, hi = clamp ? 255 : 1023;
    return r < lo ? lo : r > hi ? hi : r;
}

// Where a value didn't fit, for who wants to know: the result depends on it, or a clamp would have changed it
enum { kCutRegister = 1,       // a, b or c read a register that the draw came with, outside 0..255
       kCutStage = 2,          // or what an earlier stage left there
       kCutResult = 4,         // the last stage's result isn't clamped, and the frame buffer took its low 8 bits
       kBigD = 8 };            // d read more than 255 or less than -255

inline GxOutput run(const gxb::tev::State& s, const GxInputs& in, unsigned* cut = nullptr) {
    bool made[4][2] = {};      // register, rgb or alpha: a stage wrote it
    int reg[4][4];
    for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) reg[r][k] = in.reg[r][k];
    int cdst = 0, adst = 0;
    for (int i = 0; i < s.nstages; i++) {
        const gxb::tev::Stage& t = s.st[i];
        int tex[4], ras[4];
        for (int k = 0; k < 4; k++) {
            tex[k] = t.tex == 0xFF ? 255 : in.tex[t.tex][t.tex_swz >> (2 * k) & 3];
            ras[k] = t.ras == 4 || t.ras == 5 ? in.ras[t.ras - 4][t.ras_swz >> (2 * k) & 3] : 0;
        }
        const int carg[4] = {t.c_ab & 15, t.c_ab >> 4, t.c_cd & 15, t.c_cd >> 4};
        const int aarg[4] = {t.a_ab & 7, t.a_ab >> 4 & 7, t.a_cd & 7, t.a_cd >> 4 & 7};
        int v[4][4];           // input, channel
        for (int n = 0; n < 4; n++) {
            for (int k = 0; k < 3; k++) {
                const int a = carg[n];
                v[n][k] = a < 8 ? reg[a / 2][a % 2 ? 3 : k] : a == 8 ? tex[k] : a == 9 ? tex[3] : a == 10 ? ras[k]
                        : a == 11 ? ras[3] : a == 12 ? 255 : a == 13 ? 128 : a == 14 ? konst(in, t.kcsel, k) : 0;
            }
            const int a = aarg[n];
            v[n][3] = a < 4 ? reg[a][3] : a == 4 ? tex[3] : a == 5 ? ras[3]
                    : a == 6 ? (t.kasel >= 12 && t.kasel < 16 ? 0 : konst(in, t.kasel, 3)) : 0;
        }
        const auto look = [&](int n, int k, int from) {   // from: the register, or none
            if (from < 0) return;
            const bool out = v[n][k] < 0 || v[n][k] > 255, big = v[n][k] < -255 || v[n][k] > 255;
            if (n < 3 && out) *cut |= made[from / 2][from & 1] ? kCutStage : kCutRegister;
            if (n == 3 && big) *cut |= kBigD;
        };
        for (int n = 0; cut && n < 4; n++) {
            for (int k = 0; k < 3; k++) look(n, k, carg[n] < 8 ? carg[n] : -1);
            look(n, 3, aarg[n] < 4 ? aarg[n] * 2 + 1 : -1);
        }
        int res[4];
        for (int k = 0; k < 4; k++) {
            const int op = k == 3 ? t.op >> 4 : t.op & 15, out = k == 3 ? t.a_out : t.c_out;
            const bool clamp = out >> 4 & 1;
            if (op < 8) {
                res[k] = combine(op, out & 3, out >> 2 & 3, clamp, v[0][k], v[1][k], v[2][k], v[3][k]);
                continue;
            }
            const int width = (op - 8) / 2;
            long x = 0, y = 0;
            if (width == 3) { x = v[0][k] & 255; y = v[1][k] & 255; }
            else for (int j = width; j >= 0; j--) { x = x * 256 + (v[0][j] & 255); y = y * 256 + (v[1][j] & 255); }
            int r = v[3][k] + ((op & 1 ? x == y : x > y) ? v[2][k] & 255 : 0);
            const int lo = clamp ? 0 : -1024, hi = clamp ? 255 : 1023;
            res[k] = r < lo ? lo : r > hi ? hi : r;
        }
        cdst = t.c_out >> 5 & 3;
        adst = t.a_out >> 5 & 3;
        for (int k = 0; k < 3; k++) reg[cdst][k] = res[k];
        reg[adst][3] = res[3];
        made[cdst][0] = made[adst][1] = true;
    }
    GxOutput o;
    for (int k = 0; cut && k < 4; k++)
        if (const int x = reg[k < 3 ? cdst : adst][k]; x < 0 || x > 255) *cut |= kCutResult;
    for (int k = 0; k < 3; k++) o.color[k] = reg[cdst][k] & 255;
    o.color[3] = reg[adst][3] & 255;
    o.pass = alpha_pass(s, o.color[3]);
    return o;
}

}  // namespace gx_model

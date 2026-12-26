// nv2a_model.h - software NV2A register combiners, for tests only. Runs the raw register words.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where each part comes from. None of it was measured on a console by this project.
//   NV_register_combiners (the OpenGL extension for the same unit) and xemu's psh.c (read, not copied):
//     word layout, input mappings, output scale and bias, clamping to -1..1 only at the end, dot products,
//     the mux taking CD when R0.a >= 0.5, blue to alpha, reads before writes in a stage, the final combiner.
//   Assumed:
//     - registers hold steps of 1/255 and results round to the nearest one (kNearest). The real unit has about
//       nine bits with a sign; its exact steps and rounding are not public. kFloat keeps full precision, as xemu.
//     - 0.5 in the mappings and the bias is exactly a half.
//     - T0-T3, V0, V1 can be written like R0 and R1.
//     - the final combiner's G can be any register's alpha or blue.
//     - the alpha test and blending see the output rounded to 8 bits.
#pragma once
#include <cmath>
#include <cstdint>

enum class NvRounding { kNearest, kFloat };

struct NvWords {
    const uint32_t *color_icw, *color_ocw, *alpha_icw, *alpha_ocw;
    uint32_t control, cw0, cw1;
    double c[8][2][4];         // C0 and C1 of each stage, r g b a
    double fc[2][4];           // and of the final combiner
};

struct NvCombiners {
    double r[16][4];           // the register file by source number
    NvRounding rounding = NvRounding::kNearest;

    double store(double x) const {
        x = x < -1 ? -1 : x > 1 ? 1 : x;
        return rounding == NvRounding::kNearest ? std::floor(x * 255 + 0.5) / 255 : x;
    }
    static double map(int m, double x) {
        const double pos = x > 0 ? x : 0;
        switch (m) {
            case 0: return pos;
            case 1: return 1 - (pos < 1 ? pos : 1);
            case 2: return 2 * pos - 1;
            case 3: return 1 - 2 * pos;
            case 4: return pos - 0.5;
            case 5: return 0.5 - pos;
            case 6: return x;
            default: return -x;
        }
    }
    static double scale(int op, double x) {
        switch (op) {
            case 0: return x;
            case 1: return x - 0.5;
            case 2: return x * 2;
            case 3: return (x - 0.5) * 2;
            case 4: return x * 4;
            case 6: return x / 2;
            default: return NAN;
        }
    }
    double in(int byte, int k) const {   // k: 0..2 of a color operation, 3 an alpha operation
        const int src = byte & 15;
        const int ch = byte & 16 ? 3 : k == 3 ? 2 : k;
        return map(byte >> 5, r[src][ch]);
    }

    void stage(uint32_t ci, uint32_t co, uint32_t ai, uint32_t ao) {
        double ab[4], cd[4], sum[4];
        const bool pick_cd = r[12][3] >= 0.5;
        for (int k = 0; k < 4; k++) {
            const uint32_t i = k == 3 ? ai : ci;
            ab[k] = in(i >> 24 & 255, k) * in(i >> 16 & 255, k);
            cd[k] = in(i >> 8 & 255, k) * in(i & 255, k);
        }
        if (co >> 13 & 1) ab[0] = ab[1] = ab[2] = ab[0] + ab[1] + ab[2];
        if (co >> 12 & 1) cd[0] = cd[1] = cd[2] = cd[0] + cd[1] + cd[2];
        for (int k = 0; k < 4; k++) {
            const uint32_t o = k == 3 ? ao : co;
            sum[k] = o >> 14 & 1 ? (pick_cd ? cd[k] : ab[k]) : ab[k] + cd[k];
            const int op = o >> 15 & 7;
            ab[k] = store(scale(op, ab[k]));
            cd[k] = store(scale(op, cd[k]));
            sum[k] = store(scale(op, sum[k]));
        }
        for (int k = 0; k < 4; k++) {
            const uint32_t o = k == 3 ? ao : co;
            if (o >> 4 & 15) r[o >> 4 & 15][k] = ab[k];
            if (o & 15) r[o & 15][k] = cd[k];
            if (o >> 8 & 15) r[o >> 8 & 15][k] = sum[k];
        }
        if (co >> 19 & 1) r[co >> 4 & 15][3] = ab[2];
        if (co >> 18 & 1) r[co & 15][3] = cd[2];
        for (int k = 0; k < 4; k++) r[0][k] = 0;
    }

    // r must hold V0, V1, T0-T3, FOG, and whatever junk R0 and R1 start with
    void run(const NvWords& w, double out[4]) {
        const int n = w.control & 255;
        for (int k = 0; k < 4; k++) r[0][k] = 0;
        for (int i = 0; i < n; i++) {
            for (int k = 0; k < 4; k++) { r[1][k] = w.c[i][0][k]; r[2][k] = w.c[i][1][k]; }
            stage(w.color_icw[i], w.color_ocw[i], w.alpha_icw[i], w.alpha_ocw[i]);
        }
        for (int k = 0; k < 4; k++) { r[1][k] = w.fc[0][k]; r[2][k] = w.fc[1][k]; }
        for (int k = 0; k < 3; k++) r[15][k] = fin(w.cw1 >> 24, k) * fin(w.cw1 >> 16, k);
        r[15][3] = 0;
        for (int k = 0; k < 3; k++) {
            const double a = fin(w.cw0 >> 24, k), b = fin(w.cw0 >> 16, k), c = fin(w.cw0 >> 8, k), d = fin(w.cw0, k);
            out[k] = a * b + (1 - a) * c + d;
        }
        out[3] = fin(w.cw1 >> 8, 3);
        for (int k = 0; k < 4; k++) out[k] = std::floor((out[k] > 1 ? 1 : out[k]) * 255 + 0.5);
    }
    double fin(uint32_t byte, int k) const { return in(byte & 0x3F, k); }   // only plain and inverted
};

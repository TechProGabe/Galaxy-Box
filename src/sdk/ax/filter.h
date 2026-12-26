// SPDX-License-Identifier: GPL-3.0-or-later
//
// The chip has one low-pass for each voice. The Wii's mixer had two filters of eight numbers each, and a sequence could load any.
// The game's own table of 128 is all low-passes, so what is carried over is where the sound is 3 dB down. Pure arithmetic, and
// tested against the filters themselves in tests/audio/.
#pragma once

#include "gxb/audio.h"

namespace gxb::filter {

constexpr float kRate = static_cast<float>(GXB_AUDIO_RATE_NUM) / GXB_AUDIO_RATE_DEN;
constexpr float kPi = 3.14159265f;

inline float root(float x) { return __builtin_sqrtf(x); }

// Within 0.0001: a tenth of a hertz per 200 Hz. The math library's would pull in its error handling.
inline float arc_cosine(float x) {
    const float a = x < 0 ? -x : x;
    const float y = root(1 - a) * (1.5707288f + a * (-0.2121144f + a * (0.0742610f - 0.0187293f * a)));
    return x < 0 ? kPi - y : y;
}

inline unsigned hertz(float cosine) { return static_cast<unsigned>(arc_cosine(cosine) * (kRate / (2 * kPi)) + 0.5f); }

// y = (k[0] * x1 + k[1] * x2 + k[2] * y1 + k[3] * y2) / 32768. 0: nothing to filter, or no low-pass.
inline unsigned biquad(const short* k) {
    const float b0 = k[0] / 32768.0f, b1 = k[1] / 32768.0f, a1 = -k[2] / 32768.0f, a2 = -k[3] / 32768.0f;
    const float below = 1 + a1 + a2, above = b0 + b1;
    if (below < 1e-4f && below > -1e-4f) return 0;
    const float dc = above / below;
    if (dc * dc < 0.25f) return 0;  // takes the low notes away: the chip can't
    // |N|^2 = half * |D|^2 at c = cos w is a quadratic: both are p + q * c + r * c^2.
    const float half = dc * dc / 2;
    const float p = b0 * b0 + b1 * b1 - half * (1 + a1 * a1 + a2 * a2 - 2 * a2);
    const float q = 2 * b0 * b1 - half * 2 * (a1 + a1 * a2);
    const float r = -half * 4 * a2;
    float best = -2;
    const auto root_at = [&](float c) {
        if (c > -1 && c < 1 && c > best) best = c;
    };
    if (r < 1e-7f && r > -1e-7f) {
        if (q != 0) root_at(-p / q);
    } else {
        const float inside = q * q - 4 * r * p;
        if (inside >= 0) {
            const float s = root(inside);
            root_at((-q + s) / (2 * r));
            root_at((-q - s) / (2 * r));
        }
    }
    return best < -1 ? 0 : hertz(best);
}

// y = the sum of k[i] * x[n - i] / 32768.
inline unsigned fir8(const short* k) {
    float same[8];  // |H|^2 = same[0] + 2 * sum of same[m] * cos(m w)
    for (int m = 0; m < 8; ++m) {
        same[m] = 0;
        for (int i = 0; i + m < 8; ++i) same[m] += (k[i] / 32768.0f) * (k[i + m] / 32768.0f);
    }
    const auto power = [&](float c) {
        float before = 1, at = c, sum = same[0];
        for (int m = 1; m < 8; ++m) {
            sum += 2 * same[m] * at;
            const float next = 2 * c * at - before;
            before = at, at = next;
        }
        return sum;
    };
    const float dc = power(1), half = dc / 2;
    if (dc < 0.25f) return 0;
    constexpr float kTurn = 0.99879546f;  // cos(pi / 64)
    float older = 1, c = kTurn, last = dc;
    for (int i = 1; i <= 64; ++i) {
        const float now = power(c);
        if (now < half) return static_cast<unsigned>((static_cast<float>(i - 1) + (last - half) / (last - now)) * (kRate / 128) + 0.5f);
        last = now;
        const float next = 2 * kTurn * c - older;
        older = c, c = next;
    }
    return 0;
}

// Whether a filter leaves less than half of the lowest notes, but more than half of others. The chip has nothing for those.
template <class Power>
bool cuts_low(Power power) {
    if (power(1.0f) >= 0.25f) return false;
    for (int i = 1; i <= 32; ++i) {
        if (power(1 - static_cast<float>(i) / 16) > 0.25f) return true;
    }
    return false;
}
inline bool fir8_cuts_low(const short* k) {
    return cuts_low([k](float c) {
        float real = 0, imaginary = 0, x = 1, y = 0;  // z to the power of i
        const float s = root(1 - c * c);
        for (int i = 0; i < 8; ++i) {
            real += k[i] / 32768.0f * x, imaginary += k[i] / 32768.0f * y;
            const float next = x * c - y * s;
            y = x * s + y * c, x = next;
        }
        return real * real + imaginary * imaginary;
    });
}
inline bool biquad_cuts_low(const short* k) {
    const float b0 = k[0] / 32768.0f, b1 = k[1] / 32768.0f, a1 = -k[2] / 32768.0f, a2 = -k[3] / 32768.0f;
    return cuts_low([=](float c) {
        const float below = 1 + a1 * a1 + a2 * a2 - 2 * a2 + 2 * (a1 + a1 * a2) * c + 4 * a2 * c * c;
        return below > 1e-6f ? (b0 * b0 + b1 * b1 + 2 * b0 * b1 * c) / below : 0;
    });
}

}  // namespace gxb::filter

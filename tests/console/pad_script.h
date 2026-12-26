// SPDX-License-Identifier: GPL-3.0-only
//
// What somebody would do with a controller, as text (cards H02 and H03; the format is in docs/testing.md, "Pad scripts"). Used by
// tools/play.py, and made to go onto the console as it is: no exceptions, no allocation, no file.
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace pad_script {

struct Pad {
    uint32_t buttons = 0;       // GXB_PAD_ bits (include/gxb/pad.h)
    float stick[2][2] = {};     // left and right, x and y, -1 to 1. Up is positive
};

struct When {
    char point[32] = "";        // a place in the game, or "": the start
    double seconds = 0;         // after it

    // "12.5", "title", "title+0.5"
    bool read(const char* text) {
        char* end;
        seconds = strtod(text, &end);
        if (end != text) return !*end && seconds >= 0;
        const char* const plus = strchr(text, '+');
        const size_t n = plus ? static_cast<size_t>(plus - text) : strlen(text);
        if (!n || n >= sizeof point) return false;
        memcpy(point, text, n);
        point[n] = 0;
        seconds = plus ? strtod(plus + 1, &end) : 0;
        return !plus || (end != plus + 1 && !*end && seconds >= 0);
    }
};

struct Line {
    enum What { PRESS, RELEASE, TAP, STICK } what;
    When when;
    uint32_t buttons;
    int which;                  // stick
    float x, y;
};

template <int kLines>
struct Script {
    static constexpr double kTap = 0.1;  // seconds
    Line lines[kLines];
    int count = 0;
    int bad = 0;                // the number of the first line that can't be understood

    bool read(const char* text) {
        for (int number = 1; *text; ++number) {
            char line[160];
            const size_t n = strcspn(text, "\n");
            const bool fits = n < sizeof line;
            memcpy(line, text, fits ? n : 0);
            line[fits ? n : 0] = 0;
            text += n + (text[n] == '\n');
            line[strcspn(line, "#\r")] = 0;
            char* words[12];
            int k = 0;
            for (char* p = line; k < 12;) {
                p += strspn(p, " \t");
                if (!*p) break;
                words[k++] = p;
                p += strcspn(p, " \t");
                if (*p) *p++ = 0;
            }
            if (fits && !k) continue;
            if (!fits || count == kLines || !one(words, k, lines[count])) {
                bad = number;
                return false;
            }
            ++count;
        }
        return true;
    }

    // What is held `now`. `reached(point)`: the time at which the game got there, or less than 0.
    template <typename Reached>
    Pad at(double now, Reached reached) const {
        Pad pad;
        for (int pass = 0; pass < 2; ++pass) {
            // In the order of time; lines at the same time in the script's order
            double last = -1;
            int last_line = -1;
            for (;;) {
                int next = -1;
                double soonest = 0;
                for (int i = 0; i < count; ++i) {
                    const double from = lines[i].when.point[0] ? reached(lines[i].when.point) : 0;
                    const double t = from + lines[i].when.seconds;
                    if (from < 0 || t > now || t < last || (t == last && i <= last_line)) continue;
                    if (next < 0 || t < soonest) next = i, soonest = t;
                }
                if (next < 0) break;
                last = soonest, last_line = next;
                const Line& l = lines[next];
                if (pass == (l.what == Line::TAP)) {
                    if (l.what == Line::PRESS) pad.buttons |= l.buttons;
                    if (l.what == Line::RELEASE) pad.buttons &= ~l.buttons;
                    if (l.what == Line::STICK) pad.stick[l.which][0] = l.x, pad.stick[l.which][1] = l.y;
                    if (l.what == Line::TAP && now < soonest + kTap) pad.buttons |= l.buttons;
                }
            }
        }
        return pad;
    }

  private:
    static bool number(const char* text, float& to) {
        char* end;
        to = static_cast<float>(strtod(text, &end));
        return end != text && !*end && to >= -1 && to <= 1;
    }
    static uint32_t button(const char* name) {
        static const struct { const char* name; uint32_t bit; } names[] = {
            {"UP", 1}, {"DOWN", 2}, {"LEFT", 4}, {"RIGHT", 8}, {"START", 0x10}, {"BACK", 0x20}, {"LSTICK", 0x40}, {"RSTICK", 0x80},
            {"A", 0x10000}, {"B", 0x20000}, {"X", 0x40000}, {"Y", 0x80000}, {"BLACK", 0x100000}, {"WHITE", 0x200000}, {"L", 0x400000},
            {"R", 0x800000},
        };
        for (const auto& n : names) {
            if (!strcmp(n.name, name)) return n.bit;
        }
        return 0;
    }
    static bool one(char** words, int n, Line& to) {
        to = Line{};
        if (n < 3 || !to.when.read(words[0])) return false;
        if (!strcmp(words[1], "stick")) {
            to.what = Line::STICK;
            to.which = !strcmp(words[2], "right");
            return n == 5 && (to.which || !strcmp(words[2], "left")) && number(words[3], to.x) && number(words[4], to.y);
        }
        if (!strcmp(words[1], "press")) to.what = Line::PRESS;
        else if (!strcmp(words[1], "release")) to.what = Line::RELEASE;
        else if (!strcmp(words[1], "tap")) to.what = Line::TAP;
        else return false;
        for (int i = 2; i < n; ++i) {
            const uint32_t bit = button(words[i]);
            if (!bit) return false;
            to.buttons |= bit;
        }
        return true;
    }
};

}  // namespace pad_script

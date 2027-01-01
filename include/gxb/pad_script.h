// SPDX-License-Identifier: GPL-3.0-only
//
// What somebody would do with a controller, as text (card H03; the format is in docs/testing.md, "Pad scripts"). Used on the console
// by src/port/autopad.cpp and on a computer by tests/console: no exceptions, no allocation, no file, only the C library.
//
// Time is counted in reads of the pad. The game reads it once in each step, and the loading and options screens once in each
// picture. So a slow moment changes nothing about what the game is told.
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace pad_script {

constexpr int kPerSecond = 60;

struct Pad {
    uint32_t buttons = 0;       // GXB_PAD_ bits (gxb/pad.h)
    float stick[2][2] = {};     // left and right, x and y, -1 to 1. Up is positive
};

struct When {
    char point[24] = "";        // a place in the game, or "": the start
    double seconds = 0;         // after it

    int steps() const { return static_cast<int>(seconds * kPerSecond + 0.5); }

    // "12.5", "title", "title+0.5", "title+30f": 30 steps
    bool read(const char* text) {
        point[0] = 0;
        if (number(text)) return true;
        const char* const plus = strchr(text, '+');
        const size_t n = plus ? static_cast<size_t>(plus - text) : strlen(text);
        if (!n || n >= sizeof point || (text[0] >= '0' && text[0] <= '9') || text[0] == '-') return false;
        memcpy(point, text, n);
        point[n] = 0;
        seconds = 0;
        return !plus || number(plus + 1);
    }

  private:
    bool number(const char* text) {
        char* end;
        seconds = strtod(text, &end);
        if (end == text || !(seconds >= 0 && seconds < 1e6)) return false;
        if (*end == 'f') seconds /= kPerSecond, ++end;
        return !*end;
    }
};

struct Line {
    enum What { PRESS, RELEASE, TAP, STICK, STAGE, STATE, WHOLE, MISS, SLOW, STAR, ROAM, FAULT } what;
    When when;
    uint32_t buttons;
    int which;                  // stick, scenario, or seed
    float x, y;
    char stage[32];             // or what goes wrong
    bool done;
};

template <int kLines>
struct Script {
    static constexpr int kTap = 6, kUp = 2;  // steps
    Line lines[kLines];
    int count = 0;
    int bad = 0;                // the number of the first line that can't be understood

    bool read(const char* text) {
        count = bad = 0;
        pad_ = Pad();
        memset(from_, 0, sizeof from_);
        memset(tapped_, 0, sizeof tapped_);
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

    // The pad at the read with the number `now`; they have to come in order. reached(place): the number of the read at which the
    // game got there, or less than 0. stage(name, scenario): a line that asks for a stage; false: not now, ask again.
    // state(): a line that asks for all of the state (H04). whole(): from here on, steps that aren't drawn do all of their work too (O07)
    // miss(): a line that loses a life (H08). slow(): from here on, scenes that are skipped run no faster (U10). star(): the stage's star is won (U10)
    // roam(seed, ways): from here on the program plays by itself, fault(what): something goes wrong on purpose (Q03)
    static void no_roam(int, int) {}
    static void no_fault(const char*) {}
    template <typename Reached, typename Stage, typename State, typename Whole, typename Miss, typename Slow, typename Star>
    Pad at(int now, Reached reached, Stage stage, State state, Whole whole, Miss miss, Slow slow, Star star, void (*roam)(int, int) = no_roam,
           void (*fault)(const char*) = no_fault) {
        for (;;) {  // in the order of time; lines of the same time in the script's order
            int next = -1, soonest = 0;
            for (int i = 0; i < count; ++i) {
                if (lines[i].done) continue;
                const int from = lines[i].when.point[0] ? reached(lines[i].when.point) : 0, t = from + lines[i].when.steps();
                if (from >= 0 && t <= now && (next < 0 || t < soonest)) next = i, soonest = t;
            }
            if (next < 0) break;
            Line& l = lines[next];
            if (l.what == Line::STAGE && !stage(l.stage, l.which)) break;  // what comes later waits with it
            l.done = true;
            if (l.what == Line::STATE) state();
            if (l.what == Line::WHOLE) whole();
            if (l.what == Line::MISS) miss();
            if (l.what == Line::SLOW) slow();
            if (l.what == Line::STAR) star();
            if (l.what == Line::ROAM) roam(l.which, static_cast<int>(l.x));
            if (l.what == Line::FAULT) fault(l.stage);
            if (l.what == Line::PRESS) pad_.buttons |= l.buttons;
            if (l.what == Line::RELEASE) pad_.buttons &= ~l.buttons;
            if (l.what == Line::STICK) pad_.stick[l.which][0] = l.x, pad_.stick[l.which][1] = l.y;
            for (int bit = 0; bit < 24 && l.what == Line::TAP; ++bit) {
                if (!(l.buttons >> bit & 1)) continue;
                const bool held = pad_.buttons >> bit & 1;  // then it is let go first, or the game wouldn't see a new press
                pad_.buttons &= ~(1u << bit);
                from_[bit] = now + (held ? kUp : 0);
                tapped_[bit] = from_[bit] + kTap;
            }
        }
        Pad pad = pad_;
        for (int bit = 0; bit < 24; ++bit) {
            if (now >= from_[bit] && now < tapped_[bit]) pad.buttons |= 1u << bit;
        }
        return pad;
    }

  private:
    Pad pad_;                   // without the taps
    int from_[24] = {}, tapped_[24] = {};  // from when, until when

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
        if (n < 2 || !to.when.read(words[0])) return false;
        if (!strcmp(words[1], "state")) {
            to.what = Line::STATE;
            return n == 2;
        }
        if (!strcmp(words[1], "whole")) {
            to.what = Line::WHOLE;
            return n == 2;
        }
        if (!strcmp(words[1], "miss")) {
            to.what = Line::MISS;
            return n == 2;
        }
        if (!strcmp(words[1], "slow")) {
            to.what = Line::SLOW;
            return n == 2;
        }
        if (!strcmp(words[1], "star")) {
            to.what = Line::STAR;
            return n == 2;
        }
        if (!strcmp(words[1], "luigi")) {  // from here on the save is his. Before a line `stage`
            to.what = Line::FAULT;
            strcpy(to.stage, "luigi");
            return n == 2;
        }
        if (!strcmp(words[1], "door")) {  // the next line `stage` leaves as a door of the observatory does
            to.what = Line::FAULT;
            strcpy(to.stage, "door");
            return n == 2;
        }
        if (n < 3) return false;
        if (!strcmp(words[1], "roam")) {
            to.what = Line::ROAM;
            to.which = atoi(words[2]);
            int ways = 0;  // GXB_ROAM_ in gxb/autopad.h
            for (int i = 3; i < n; ++i) {
                const int way = !strcmp(words[i], "warps") ? 1 : !strcmp(words[i], "home") ? 2 : 0;
                if (!way) return false;
                ways |= way;
            }
            to.x = static_cast<float>(ways);
            return true;
        }
        if (!strcmp(words[1], "fault")) {
            to.what = Line::FAULT;
            strncpy(to.stage, words[2], sizeof to.stage - 1);
            return n == 3;
        }
        if (!strcmp(words[1], "stick")) {
            to.what = Line::STICK;
            to.which = !strcmp(words[2], "right");
            return n == 5 && (to.which || !strcmp(words[2], "left")) && number(words[3], to.x) && number(words[4], to.y);
        }
        if (!strcmp(words[1], "stage")) {  // a galaxy's name in the game's files, and the number of its star
            to.what = Line::STAGE;
            to.which = n == 4 ? atoi(words[3]) : 0;
            const size_t length = strlen(words[2]);
            memcpy(to.stage, words[2], length < sizeof to.stage ? length + 1 : 0);
            return length < sizeof to.stage && to.which >= 1 && to.which <= 9 && !words[3][1];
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

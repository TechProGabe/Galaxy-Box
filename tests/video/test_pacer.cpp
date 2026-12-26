// The pacer (include/gxb/frame_core.h) against made-up screens, clocks and drawing times, over simulated hours; and the choice of
// the screen mode. Everything is exact arithmetic in virtual time, so it runs the same everywhere.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <initializer_list>

#include "gxb/frame_core.h"
#include "gxb/video_core.h"

using gxb::core::Pacer;

namespace {

constexpr double kStepNs = 1001e9 / 60000;
constexpr uint64_t kMs = 1000000, kSecond = 1000 * kMs, kHour = 3600 * kSecond;
constexpr uint32_t kLate = 99;  // blanks enough: only the clock counts
int checks;

void check(bool ok, const char* format, ...) {
    ++checks;
    if (ok) return;
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    printf("\n");
    exit(1);
}

struct Random {
    uint32_t state = 12345;
    uint32_t next() {
        state ^= state << 13, state ^= state >> 17, state ^= state << 5;
        return state;
    }
    uint64_t upto(uint64_t most) { return next() % (most + 1); }
};

struct Run {
    const char* name;
    double field_ns = kStepNs;     // of the screen
    int least = 2;
    uint64_t length = kHour;
    uint64_t (*draw)(Random&, unsigned picture) = [](Random&, unsigned) -> uint64_t { return 10 * kMs; };
    uint64_t late = 200000;        // how much later than the blank the clock is read, at most
};

struct Result {
    uint64_t steps = 0, pictures = 0, elapsed = 0, lost = 0;
    uint64_t with[Pacer::kMost + 1] = {};
    unsigned longest_fields = 0;
    uint32_t pauses = 0;
};

// The loop of src/port/frame.cpp: draw, then look at each blank whether it is time.
Result play(const Run& run) {
    Random random;
    Pacer pacer;
    Result r;
    const uint64_t begin = static_cast<uint64_t>(300 * run.field_ns) + 1;
    uint64_t now = begin, drawn_from = begin;
    pacer.start(now, run.least);
    while (now - begin < run.length) {
        now += run.draw(random, static_cast<unsigned>(r.pictures));
        const uint64_t from = static_cast<uint64_t>(static_cast<double>(drawn_from) / run.field_ns);
        while (!pacer.due(now, static_cast<uint32_t>(static_cast<uint64_t>(static_cast<double>(now) / run.field_ns) - from))) {
            const uint64_t blank = static_cast<uint64_t>((static_cast<uint64_t>(now / run.field_ns) + 1) * run.field_ns) + 1;
            now = blank + random.upto(run.late);
        }
        const int steps = pacer.take(now);
        check(steps >= run.least && steps <= Pacer::kMost, "%s: %d steps in a picture", run.name, steps);
        ++r.with[steps];
        ++r.pictures;
        r.steps += static_cast<uint64_t>(steps);
        const unsigned fields = static_cast<unsigned>((now - drawn_from) / run.field_ns + 0.5);
        if (fields > r.longest_fields) r.longest_fields = fields;
        drawn_from = now;
        // At every moment, not only at the end: what was played and what was dropped is the time that has passed.
        const double off = static_cast<double>(now - begin) - static_cast<double>(pacer.lost_ns()) - static_cast<double>(r.steps) * kStepNs;
        check(off > -kStepNs && off < kStepNs, "%s: %.3f steps off after %llu pictures", run.name, off / kStepNs,
              static_cast<unsigned long long>(r.pictures));
    }
    r.elapsed = now - begin;
    r.lost = pacer.lost_ns();
    r.pauses = pacer.pauses();
    printf("  %-34s %7.3f steps/s, %6.2f pictures/s; 1-4 steps: %llu %llu %llu %llu; lost %llu ms\n", run.name,
           static_cast<double>(r.steps) * 1e9 / static_cast<double>(r.elapsed), static_cast<double>(r.pictures) * 1e9 / static_cast<double>(r.elapsed),
           static_cast<unsigned long long>(r.with[1]), static_cast<unsigned long long>(r.with[2]), static_cast<unsigned long long>(r.with[3]),
           static_cast<unsigned long long>(r.with[4]), static_cast<unsigned long long>(r.lost / kMs));
    return r;
}

template <int ms> uint64_t steady(Random&, unsigned) { return ms * kMs; }

void full_speed(const Run& run, double pictures_a_second) {
    const Result r = play(run);
    const double expected = static_cast<double>(r.elapsed) / kStepNs;
    check(r.lost == 0 && r.pauses == 0, "%s: time was dropped", run.name);
    check(static_cast<double>(r.steps) > expected - 1 && static_cast<double>(r.steps) < expected + 1, "%s: %llu steps, not %.1f", run.name,
          static_cast<unsigned long long>(r.steps), expected);
    const double rate = static_cast<double>(r.pictures) * 1e9 / static_cast<double>(r.elapsed);
    check(rate > pictures_a_second * 0.98 && rate < pictures_a_second * 1.02, "%s: %.2f pictures a second", run.name, rate);
}

void test_rates() {
    // The usual case has to be perfectly even: two steps, always.
    const Result usual = play({"10 ms, 30 wanted, 4 hours", kStepNs, 2, 4 * kHour});
    check(usual.with[2] == usual.pictures && usual.longest_fields == 2, "30 pictures a second aren't even");
    const Result sixty = play({"10 ms, 60 wanted", kStepNs, 1});
    check(sixty.with[1] == sixty.pictures && sixty.longest_fields == 1, "60 pictures a second aren't even");

    full_speed({"30 ms, 30 wanted", kStepNs, 2, kHour, steady<30>}, 29.97);
    full_speed({"22 ms, 60 wanted", kStepNs, 1, kHour, steady<22>}, 1000.0 / 22);
    full_speed({"33 ms, 60 wanted", kStepNs, 1, kHour, steady<33>}, 1000.0 / 33);
    full_speed({"50 ms, 30 wanted", kStepNs, 2, kHour, steady<50>}, 20);
    full_speed({"66 ms, 30 wanted", kStepNs, 2, kHour, steady<66>}, 1000.0 / 66);
    full_speed({"1 to 60 ms at random", kStepNs, 2, 8 * kHour, [](Random& r, unsigned) { return kMs + r.upto(59 * kMs); }}, 26);
    full_speed({"a slow picture every 100", kStepNs, 2, kHour, [](Random&, unsigned n) { return n % 100 == 50 ? 60 * kMs : 12 * kMs; }}, 29.4);
    full_speed({"no drawing time at all", kStepNs, 1, kHour, steady<0>}, 59.94);
}

void test_screens() {
    full_speed({"50 Hz screen", 20e6, 2}, 25);
    full_speed({"50 Hz screen, 60 wanted", 20e6, 1}, 50);
    full_speed({"50 Hz screen, slow", 20e6, 2, kHour, steady<45>}, 1000.0 / 45);
    // A crystal that is off by 100 parts in a million slips a field against our clock every three minutes. That may cost one
    // uneven picture each time, not a row of them.
    for (double off : {-1e-4, 1e-4, 1e-3}) {
        const Run run = {"crystals drift apart", kStepNs * (1 + off), 2};
        const Result r = play(run);
        const double slips = 3600e9 / kStepNs * (off < 0 ? -off : off);
        check(r.pictures - r.with[2] <= slips + 2 && r.lost == 0, "drift %g: %llu uneven pictures, %.0f slips", off,
              static_cast<unsigned long long>(r.pictures - r.with[2]), slips);
        check(r.longest_fields <= 3, "drift %g: a picture stood for %u fields", off, r.longest_fields);
    }
}

void test_too_slow() {
    // 12 pictures a second: the game slows down to 4 steps for each, evenly, and doesn't try to catch up later.
    const Result r = play({"83 ms", kStepNs, 2, kHour, steady<83>});
    check(r.with[4] == r.pictures && r.pauses == 0, "a slow game isn't even");
    const Result loads = play({"loads of up to 4 s", kStepNs, 2, kHour, [](Random& r, unsigned n) { return n % 1000 == 999 ? r.upto(4 * kSecond) : 12 * kMs; }});
    check(loads.pauses > 80 && loads.lost > 150 * kSecond, "loads: %u pauses", loads.pauses);
    Pacer pacer;
    uint64_t now = kSecond;
    pacer.start(now, 2);
    for (int i = 0; i < 100; ++i) {
        now += 120 * kMs;
        check(pacer.due(now, kLate), "late but not due");
        pacer.take(now);
    }
    now += 2 * 16683334;
    check(pacer.due(now, kLate) && pacer.take(now) == 2, "a burst after a slow stretch");
}

void test_pauses() {
    for (uint64_t gap : {251 * kMs, 3 * kSecond, 20 * kHour, 300 * 24 * kHour, uint64_t(1) << 63}) {
        for (int least : {1, 2}) {
            Pacer pacer;
            uint64_t now = kSecond;
            pacer.start(now, least);
            for (int i = 0; i < 50; ++i) {
                now += static_cast<uint64_t>(least) * 16683334;
                check(pacer.due(now, kLate) && pacer.take(now) == least, "steady");
            }
            now += gap;
            check(pacer.due(now, kLate) && pacer.take(now) == least, "a pause of %llu ms makes the game run on", static_cast<unsigned long long>(gap / kMs));
            check(pacer.pauses() == 1, "pause not counted");
            check(!pacer.due(now + kMs, kLate), "due again right after a pause");
            for (int i = 0; i < 50; ++i) {
                now += static_cast<uint64_t>(least) * 16683334;
                check(pacer.due(now, kLate) && pacer.take(now) == least, "a burst after a pause");
            }
        }
    }
}

void test_clock_jumps() {
    // Back by a minute, or to 0: no step is lost or doubled beyond the picture it happens in.
    for (uint64_t back : {uint64_t(1), 10 * kMs, 60 * kSecond, 100 * kSecond}) {
        Pacer pacer;
        uint64_t now = 100 * kSecond;
        pacer.start(now, 2);
        for (int i = 0; i < 10; ++i) {
            now += 33366667;
            pacer.due(now, kLate);
            pacer.take(now);
        }
        now -= back;
        check(!pacer.due(now, kLate), "due after a jump back");
        now += 33366667;
        check(pacer.due(now, kLate) && pacer.take(now) == 2, "stuck after a jump back of %llu ns", static_cast<unsigned long long>(back));
    }
    // A clock that jumps both ways all the time still never gives a picture outside the limits.
    Random random;
    Pacer pacer;
    pacer.start(0, 2);
    uint64_t now = 0;
    for (int i = 0; i < 1000000; ++i) {
        const uint64_t by = random.upto(80 * kMs);
        now = random.next() % 4 == 0 ? (now > by ? now - by : 0) : now + by;
        if (random.next() % 1000 == 0) now = static_cast<uint64_t>(random.next()) << (random.next() % 33);
        if (!pacer.due(now, kLate)) continue;
        const int steps = pacer.take(now);
        check(steps >= 2 && steps <= 4, "%d steps with a jumping clock", steps);
    }
}

void test_change() {
    Pacer pacer;
    uint64_t now = kSecond;
    pacer.start(now, 2);
    now += 33366667;
    check(pacer.due(now, kLate) && pacer.take(now) == 2, "30");
    pacer.set_least(1);
    for (int i = 0; i < 100; ++i) {
        now += 16683334;
        check(pacer.due(now, kLate) && pacer.take(now) == 1, "30 to 60");
    }
    pacer.set_least(2);
    for (int i = 0; i < 100; ++i) {
        now += 16683334;
        check(!pacer.due(now, kLate), "60 to 30: too early");
        now += 16683334;
        check(pacer.due(now, kLate) && pacer.take(now) == 2, "60 to 30");
    }
    pacer.set_least(0);
    check(pacer.least() == 1, "least 0");
    pacer.set_least(9);
    check(pacer.least() == Pacer::kMost, "least 9");
}

void test_modes() {
    using gxb::core::Mode;
    using gxb::core::mode_score;
    const Mode i60 = {640, 480, 60, false, false, false}, p60 = {640, 480, 60, true, false, false}, i50 = {640, 480, 50, false, false, false};
    const Mode p60w = {640, 480, 60, true, true, false}, i60w = {640, 480, 60, false, true, false}, i50w = {640, 480, 50, false, true, false};
    check(mode_score(p60, false) > mode_score(i60, false) && mode_score(i60, false) > mode_score(i50, false) && mode_score(i50, false) >= 0, "order");
    check(mode_score(p60w, true) > mode_score(p60, true) && mode_score(p60, true) > mode_score(i60w, true), "wide order");
    check(mode_score(i60, true) > mode_score(i50w, true), "50 Hz over 60 for the wide signal");
    check(mode_score(i60, false, true) > mode_score(p60, false, true) && mode_score(p60, false, true) >= 0, "480i asked for, and a cable that has only 480p");
    for (const Mode& m : {p60w, i60w, i50w}) check(mode_score(m, false) < 0, "a wide signal nobody asked for");
    for (const Mode& m : {Mode{720, 480, 60, true, false, false}, Mode{1280, 720, 60, true, true, false}, Mode{640, 576, 50, false, false, false},
                          Mode{1920, 1080, 60, false, true, false}, Mode{640, 480, 60, true, false, true}})
        check(mode_score(m, true) < 0, "%u x %u", m.width, m.height);
}

void test_area() {
    using gxb::core::Area;
    using gxb::core::picture_area;
    using gxb::core::Wish;
    const auto is = [](const Area& a, int x, int y, int width, int height, const char* what) {
        check(a.x == x && a.y == y && a.width == width && a.height == height, "%s: %d, %d, %d x %d", what, a.x, a.y, a.width, a.height);
    };
    is(picture_area(640, 456, {100, 100, 0, 0}, false, false, false), 0, 12, 640, 456, "pixel for pixel");
    is(picture_area(640, 456, {0, 0, 0, 0}, false, false, false), 12, 12, 608, 456, "as on a Wii");
    is(picture_area(640, 456, {0, 0, 0, 0}, false, true, false), 6, 12, 620, 456, "as on a Wii, 16:9");
    is(picture_area(640, 456, {0, 0, 0, 0}, false, false, true), 18, 12, 596, 456, "as on a Wii, with a Focus");
    is(picture_area(640, 456, {0, 0, 0, 0}, false, true, true), 12, 12, 608, 456, "as on a Wii, 16:9, with a Focus");
    is(picture_area(640, 456, {0, 0, 0, 0}, true, false, true), 0, 12, 640, 456, "480p, with a Focus");
    is(picture_area(640, 456, {0, 0, 0, 0}, true, false, false), 0, 12, 640, 456, "480p");
    is(picture_area(640, 456, {95, 0, 0, 0}, true, false, false), 16, 12, 608, 456, "480p, 95 %");
    is(picture_area(640, 456, {100, 100, 48, 48}, false, false, false), 0, 24, 640, 456, "no room to the side");
    for (int width = 0; width <= 100; width = width ? width + 1 : 85)
        for (int height = 0; height <= 100; height = height ? height + 1 : 85)
            for (int move = -48; move <= 48; move += 2) {
                const Area a = picture_area(640, 456, {width, height, move, -move}, false, false, false);
                check(a.x >= 0 && a.y >= 0 && a.x + a.width <= 640 && a.y + a.height <= 480 && !(a.width & 3) && !(a.height & 3) && a.width >= 540 &&
                          a.height >= 384, "%d %d %d: %d, %d, %d x %d", width, height, move, a.x, a.y, a.width, a.height);
            }
}

}  // namespace

int main() {
    test_rates();
    test_screens();
    test_too_slow();
    test_pauses();
    test_clock_jumps();
    test_change();
    test_modes();
    test_area();
    printf("pacer: %d checks ok\n", checks);
}

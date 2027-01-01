// The star pointer (src/port/pointer.cpp) on made-up targets: what a thumb does, and what comes out.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include <vector>

#include "gxb/pointer.h"

static int steps;
#define CHECK(what) \
    do { \
        if (!(what)) printf("%s:%d: failed in %s, step %d: %s\n", __FILE__, __LINE__, __func__, steps, #what), exit(1); \
    } while (0)

using gxb::PointerTarget;

static gxb::PointerScene scene;
void gxb_pointer_scene(int, gxb::PointerScene* out) { *out = scene; }

constexpr float W = 608, H = 456;
static GxbPad pad;
static float x, y;  // as the game gets it
static std::vector<PointerTarget> targets;
static int who;

static float px() { return (x + 1) * W / 2; }
static float py() { return (y + 1) * H / 2; }
static void put(float at_x, float at_y) { x = at_x / W * 2 - 1, y = at_y / H * 2 - 1; }

static unsigned seed = 7;
static float some(float from, float to) {
    seed = seed * 1664525u + 1013904223u;
    return from + (to - from) * static_cast<float>(seed >> 8) / 16777216.0f;
}
static int pick(int n) { return static_cast<int>(some(0, static_cast<float>(n) - 0.001f)); }

static void step(int times = 1) {
    while (times--) {
        ++steps;
        CHECK(gxb::pointer_step(who, pad, 1 / 60.0f, x, y));
        CHECK(fabsf(x) <= 1 && fabsf(y) <= 1);
        for (const PointerTarget& t : targets) gxb::pointer_offer(who, t.key, t.x, t.y, t.half_w, t.half_h, t.flags);
    }
}
static void fresh(bool menu) {
    const unsigned times = pad.times + 1;
    pad = GxbPad();
    pad.connected = 1, pad.times = times;
    scene = {W, H, menu, true, menu, false, false, false, false};
    targets.clear();
    put(W / 2, H / 2);
    step(2);
}
static bool on(const PointerTarget& t) { return fabsf(px() - t.x) <= t.half_w && fabsf(py() - t.y) <= t.half_h; }
static int where() {
    for (size_t i = 0; i < targets.size(); ++i) {
        if (on(targets[i])) return static_cast<int>(i);
    }
    return -1;
}
static void tap(unsigned button) { pad.held = button, step(2), pad.held = 0, step(2); }

constexpr unsigned kButton = gxb::kTargetJump | gxb::kTargetPull, kThing = gxb::kTargetPull | gxb::kTargetRound;

static void speed() {
    fresh(false);
    put(0, H / 2), pad.rx = 1;
    int took = 0;
    for (; x < 1; ++took) step();
    CHECK(took >= 46 && took <= 56);  // 0.8 s from edge to edge
    pad.rx = 0, step(), pad.ry = 0.5f, put(W / 2, H / 2), step(10);
    const float half = H / 2 - py();
    pad.ry = 0, step(), put(W / 2, H / 2), pad.ry = 1, step(10);
    CHECK(half > 0 && H / 2 - py() > 2.4f * half);  // a small push is much slower than its share
    pad.ry = 0, pad.held = GXB_PAD_RSTICK, step();
    CHECK(x == 0 && y == 0);
}

// Whatever is offered, and wherever: with the sticks at rest nothing moves it.
static void at_rest() {
    for (int i = 0; i < 3000; ++i) {
        fresh(pick(2));
        for (int n = pick(20); n >= 0; --n) {
            targets.push_back({static_cast<unsigned>(n + 1), static_cast<unsigned>(pick(16)), some(0, W), some(0, H), some(5, 80), some(5, 80)});
        }
        put(some(0, W), some(0, H));
        const float ox = x, oy = y;
        for (int k = 0; k < 20; ++k) {
            pad.held = pick(2) ? GXB_PAD_A : pick(2) ? GXB_PAD_R : 0;
            for (PointerTarget& t : targets) t.x += some(-3, 3);
            step();
            CHECK(x == ox && y == oy);
        }
    }
}

// Pushes past a target of the given kind and says how close to its middle that comes, and how long it takes to cross.
static float pass(unsigned flags, float beside, float push, int& took, int magnet = 1) {
    fresh(false);
    gxb::pointer_feel.magnet = magnet;
    targets.push_back({1, flags, W / 2, H / 2, 20, 20});
    put(60, H / 2 + beside), pad.rx = push;
    float least = 1000;
    for (took = 0; px() < W - 1; ++took) {
        step(), least = fminf(least, hypotf(px() - W / 2, py() - H / 2));
        CHECK(took < 1500);
    }
    gxb::pointer_feel.magnet = 1;
    return least;
}
static void magnet() {
    int plain_took, took, star_took;
    for (float beside = -70; beside <= 70; beside += 7) {
        for (float push : {0.1f, 0.5f, 1.0f}) {
            const float plain = pass(kThing, beside, push, plain_took, 0);
            const float thing = pass(kThing, beside, push, took), star = pass(kThing | gxb::kTargetStar, beside, push, star_took);
            const float stride = 7 * push;  // half of a step, between which the closest point may lie
            CHECK(plain > fabsf(beside) - 0.1f && thing <= plain + stride && star <= thing + stride);
            if (fabsf(beside) > 25 && fabsf(beside) < 36) CHECK(thing < plain - 3 && star < thing - 3);
            // It never holds on: all the way across costs little more
            CHECK(took >= plain_took - 1 && took < plain_took * 1.4f + 3 && star_took < plain_took * 1.8f + 5);
        }
    }
    // Out of any crowd, in any direction, at any push
    for (int i = 0; i < 400; ++i) {
        fresh(false);
        for (unsigned n = 1; n < 40; ++n) targets.push_back({n, kThing | (pick(2) ? gxb::kTargetStar : 0u), some(0, W), some(0, H), some(5, 60), 0});
        for (PointerTarget& t : targets) t.half_h = t.half_w;
        const float way = some(0, 6.283f), push = some(0.05f, 1);
        put(some(0, W), some(0, H)), pad.rx = push * cosf(way), pad.ry = push * sinf(way);
        int k = 0;
        for (; k < 3000 && fabsf(x) < 1 && fabsf(y) < 1; ++k) step();
        CHECK(k < 3000);
    }
    // While something is pulled along with A, nothing gets in between
    fresh(false);
    scene.drag = true, pad.held = GXB_PAD_A, targets.push_back({1, kThing | gxb::kTargetStar, W / 2, H / 2, 20, 20});
    put(60, H / 2 + 30), pad.lx = 1;
    step(60);
    CHECK(px() == W && fabsf(py() - H / 2 - 30) < 0.01f);  // and the left stick does it too
}

// Held by a pull star the left stick aims too. The one that was steering Mario when he took hold of it has to be let go first.
static void left_stick() {
    fresh(false);
    pad.lx = 1, step(10);
    CHECK(x == 0 && y == 0);  // it is Mario's
    scene.left = true, step(30);
    CHECK(x == 0 && y == 0);
    pad.lx = 0, step(), pad.lx = 1, step(10);
    const float left = x;
    CHECK(left > 0.1f && y == 0);
    pad.lx = 0, step(), put(W / 2, H / 2), pad.rx = 1, step(10);
    CHECK(x == left);  // as fast as the right one,
    pad.rx = 0, step(), put(W / 2, H / 2), pad.lx = pad.rx = 1, step(10);
    CHECK(x == left);  // and no faster with both
    pad.rx = 0, scene.left = false, step(5);
    CHECK(x == left);  // let go of: Mario has it back at once,
    scene.left = true, step(5);
    CHECK(x == left);  // and the next star needs it in the middle again
    // The right one never waits for that
    pad.rx = 1, step(5);
    CHECK(x > left);
}

static void grid() {
    fresh(true);
    // The six files, as two rows of three, and Back below them on the left
    for (unsigned i = 0; i < 6; ++i) {
        targets.push_back({i + 1, kButton | gxb::kTargetRound, 150.0f + 150 * (i % 3), 130.0f + 150 * (i / 3), 45, 45});
    }
    targets.push_back({7, kButton, 70, 420, 50, 18});
    step();
    CHECK(where() == -1);
    tap(GXB_PAD_RIGHT);
    CHECK(where() >= 0);
    tap(GXB_PAD_UP), tap(GXB_PAD_LEFT), tap(GXB_PAD_LEFT), tap(GXB_PAD_LEFT);
    CHECK(where() == 0);
    tap(GXB_PAD_RIGHT);
    CHECK(where() == 1 && fabsf(px() - 300) < 0.01f && fabsf(py() - 130) < 0.01f);
    tap(GXB_PAD_DOWN);
    CHECK(where() == 4);
    tap(GXB_PAD_RIGHT), tap(GXB_PAD_RIGHT);
    CHECK(where() == 5);  // no way round
    tap(GXB_PAD_DOWN);
    CHECK(where() == 6);
    tap(GXB_PAD_UP);
    CHECK(where() == 5);  // back the way it came, not to the closest
    tap(GXB_PAD_LEFT), tap(GXB_PAD_LEFT), tap(GXB_PAD_UP);
    CHECK(where() == 0);

    // Held, it goes on after a while
    pad.held = GXB_PAD_RIGHT, step(20);
    CHECK(where() == 1);
    step(8);
    CHECK(where() == 2);
    pad.held = 0, step();
    tap(GXB_PAD_LEFT), tap(GXB_PAD_LEFT);
    CHECK(where() == 0);

    // The left stick doesn't jump. In menus it moves the pointer: kpad.cpp gives it here as the right one
    pad.lx = 1, step(60), pad.lx = 0, step();
    CHECK(where() == 0);

    // Pressed since before the menu came: only the next press counts
    scene.jump = false, pad.held = GXB_PAD_RIGHT, step(30), scene.jump = true, step(120);
    CHECK(where() == 0);
    pad.held = 0, step(2), tap(GXB_PAD_RIGHT);
    CHECK(where() == 1);

    // What the screen does itself with left and right isn't done twice
    scene.own_x = true, tap(GXB_PAD_RIGHT);
    CHECK(where() == 1);
    tap(GXB_PAD_DOWN);
    CHECK(where() == 4);
    scene.own_x = false;

    // The right stick takes over at once
    pad.rx = 1, step(12), pad.rx = 0, step(3);
    CHECK(where() != 4 || px() > 310);
}

static void moving() {
    fresh(true);
    targets.push_back({1, kButton, 100, 100, 30, 30});
    targets.push_back({2, kButton, 400, 100, 30, 30});
    step(), tap(GXB_PAD_RIGHT);
    CHECK(where() == 1);
    for (int i = 0; i < 100; ++i) {
        targets[1].x -= 1, targets[1].y += 1.5f, step();
        CHECK(fabsf(px() - targets[1].x) < 2 && fabsf(py() - targets[1].y) < 3);
    }
    // Switched off: the pointer stays where it is, and nothing that isn't there can be reached
    const PointerTarget gone = targets[1];
    targets.pop_back();
    const float ox = x, oy = y;
    step(20);
    CHECK(fabsf(x - ox) < 0.01f && fabsf(y - oy) < 0.02f);
    tap(GXB_PAD_RIGHT), tap(GXB_PAD_DOWN);
    CHECK(where() == 0);
    targets.push_back(gone), step(5);
    CHECK(where() == 0);
    // One that lies under another one: put where the press goes to the right one
    targets = {{1, kButton, 100, 100, 30, 30}, {3, kButton, 300, 100, 20, 20}, {4, kButton, 310, 100, 40, 40}};
    fresh(true);
    targets = {{1, kButton, 100, 100, 30, 30}, {3, kButton, 300, 100, 20, 20}, {4, kButton, 310, 100, 40, 40}};
    put(100, 100), step(), tap(GXB_PAD_RIGHT), tap(GXB_PAD_RIGHT);
    CHECK(where() == 2);
    // Targets that pull but aren't buttons are no stops
    fresh(true);
    targets = {{1, kButton, 100, 100, 30, 30}, {2, kThing, 300, 100, 20, 20}, {3, kButton, 500, 100, 20, 20}};
    put(100, 100), step(), tap(GXB_PAD_RIGHT);
    CHECK(where() == 2);
}

// Uneven layouts: every button can be reached from every other, and each jump goes the way that was pressed.
static void uneven() {
    int most = 0;
    long hops = 0, pairs = 0;
    for (int layout = 0; layout < 20000; ++layout) {
        std::vector<PointerTarget> t;
        const int count = 2 + pick(layout % 4 ? 24 : 5);
        const bool round = pick(2);
        for (int tries = 0; static_cast<int>(t.size()) < count && tries < 500; ++tries) {
            PointerTarget n = {static_cast<unsigned>(t.size() + 1), kButton | (round ? gxb::kTargetRound : 0u), some(20, W - 20), some(20, H - 20),
                               some(8, round ? 30 : 90), some(8, 30)};
            if (round) n.half_h = n.half_w;
            bool free = true;
            for (const PointerTarget& o : t) free &= fabsf(o.x - n.x) >= o.half_w + n.half_w || fabsf(o.y - n.y) >= o.half_h + n.half_h;
            if (free) t.push_back(n);
        }
        const int n = static_cast<int>(t.size());
        signed char next[gxb::kPointerTargets][4];
        gxb::pointer_ways(t.data(), n, next);
        for (int from = 0; from < n; ++from) {
            std::vector<int> far(static_cast<size_t>(n), -1), queue = {from};
            far[static_cast<size_t>(from)] = 0;
            for (size_t at = 0; at < queue.size(); ++at) {
                const PointerTarget& here = t[static_cast<size_t>(queue[at])];
                for (int way = 0; way < 4; ++way) {
                    const int to = next[queue[at]][way];
                    if (to < 0) continue;
                    const PointerTarget& there = t[static_cast<size_t>(to)];
                    CHECK(way == 0 ? there.y < here.y : way == 1 ? there.y > here.y : way == 2 ? there.x < here.x : there.x > here.x);
                    if (far[static_cast<size_t>(to)] >= 0) continue;
                    far[static_cast<size_t>(to)] = far[static_cast<size_t>(queue[at])] + 1, queue.push_back(to);
                }
            }
            for (int to = 0; to < n; ++to) {
                if (far[static_cast<size_t>(to)] < 0) {
                    printf("layout %d: %d isn't reached from %d\n", layout, to, from);
                    for (const PointerTarget& b : t) printf("  %3.0f %3.0f  %2.0f %2.0f\n", b.x, b.y, b.half_w, b.half_h);
                }
                CHECK(far[static_cast<size_t>(to)] >= 0);
                most = far[static_cast<size_t>(to)] > most ? far[static_cast<size_t>(to)] : most;
                hops += far[static_cast<size_t>(to)], ++pairs;
            }
        }
    }
    printf("pointer: uneven layouts of up to 25: %.1f presses on average, %d at most\n", static_cast<double>(hops) / static_cast<double>(pairs), most);
}

static void hiding() {
    fresh(false);
    CHECK(!gxb::pointer_hidden(0) && gxb::pointer_bit_reach(0) == 0);
    pad.rx = 0.2f, step(), pad.rx = 0;
    CHECK(gxb::pointer_bit_reach(0) == 30);
    step(170);
    CHECK(!gxb::pointer_hidden(0) && gxb::pointer_bit_reach(0) == 30);
    step(20);
    CHECK(gxb::pointer_hidden(0) && gxb::pointer_bit_reach(0) == 0);
    const float ox = x;
    pad.held = GXB_PAD_A, pad.lx = 1, step(60);  // playing isn't pointing
    CHECK(gxb::pointer_hidden(0) && x == ox);
    pad.held = 0, pad.lx = 0;
    for (int way = 0; way < 3; ++way) {
        (way == 0 ? pad.held = GXB_PAD_R : way == 1 ? pad.held = GXB_PAD_RSTICK : 0u), pad.ry = way == 2 ? 0.1f : 0;
        step();
        CHECK(!gxb::pointer_hidden(0));
        pad.held = 0, pad.ry = 0, step(200);
        CHECK(gxb::pointer_hidden(0));
    }
    scene.shown = true, step(400);
    CHECK(!gxb::pointer_hidden(0));
    scene.shown = false, step(100);
    CHECK(!gxb::pointer_hidden(0));
    step(100);
    CHECK(gxb::pointer_hidden(0));
}

static void second() {
    who = 1, pad = GxbPad(), pad.connected = 1, pad.times = 1, scene = {W, H, false, true, false, false, false, false, false}, targets.clear();
    x = y = 0, step();
    CHECK(x > 0.1f && y == 0 && !gxb::pointer_hidden(1) && gxb::pointer_hidden(0));
    pad.rx = 1, step(20);
    CHECK(x > 0.5f);
    // Another pad: it goes on from there, and is shown
    pad = GxbPad(), pad.connected = 1, pad.times = 2;
    step(200);
    const float ox = x;
    pad.times = 3, step();
    CHECK(x == ox && !gxb::pointer_hidden(1));
    who = 0;
}

int main() {
    speed();
    at_rest();
    magnet();
    left_stick();
    grid();
    moving();
    uneven();
    hiding();
    second();
    printf("pointer: speed, rest, magnet, left stick, jumps, hiding, player 2: ok, %d steps\n", steps);
    return 0;
}

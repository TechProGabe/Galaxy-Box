// SPDX-License-Identifier: GPL-3.0-only
//
// The star pointer (I04). Interface, numbers and reasons: gxb/pointer.h. Memory: 2.4 KB of statics, no heap.
//
// Steps are counted, not seconds of a clock, and only what the game's own step produced is looked at. So a script gives the same run
// whatever the picture rate, and with the sticks at rest nothing here changes what the game is told.
#include "gxb/pointer.h"

#include <math.h>

namespace gxb {

PointerFeel pointer_feel;

namespace {

enum Way { kUp, kDown, kLeft, kRight, kNowhere };
constexpr unsigned kButtons[4] = {GXB_PAD_UP, GXB_PAD_DOWN, GXB_PAD_LEFT, GXB_PAD_RIGHT};
constexpr Way kBack[4] = {kDown, kUp, kRight, kLeft};
constexpr int kTargets = kPointerTargets;
constexpr int kForgotten = 60;    // steps after which a button that no longer asks isn't followed when it comes back
constexpr int kNever = 1 << 20;

struct Pointer {
    PointerTarget targets[kTargets];
    int count;
    PointerScene scene;
    unsigned times;       // the pad's, to notice another one
    float pushed;         // seconds
    int unused, unmoved;  // steps since it was used in any way, and since the stick moved it
    bool moves;           // in this step

    // Jumps
    unsigned at;          // the target it was put on and stays on, 0: none
    float at_x, at_y;     // where on it, in parts of its half size
    int missing;          // steps since that one asked
    unsigned before;      // where it came from, and the way back
    Way before_way;
    Way way;              // pressed now
    bool old_way;         // pressed since before the menu was there
    float held, next;     // seconds
    unsigned buttons;
};
Pointer pointers[2] = {{{}, 0, {}, 0, 0, kNever, kNever, false, 0, 0, 0, 0, 0, kNowhere, kNowhere, false, 0, 0, 0},
                       {{}, 0, {}, 0, 0, kNever, kNever, false, 0, 0, 0, 0, 0, kNowhere, kNowhere, false, 0, 0, 0}};

float clamped(float v, float low, float high) { return v < low ? low : v > high ? high : v; }

float gap(const PointerTarget& t, float x, float y) {  // to its edge, 0 on it
    if (t.flags & kTargetRound) return fmaxf(hypotf(t.x - x, t.y - y) - t.half_w, 0.0f);
    return hypotf(fmaxf(fabsf(t.x - x) - t.half_w, 0.0f), fmaxf(fabsf(t.y - y) - t.half_h, 0.0f));
}

int find(const Pointer& p, unsigned key) {
    for (int i = 0; key && i < p.count; ++i) {
        if (p.targets[i].key == key) return i;
    }
    return -1;
}

// --- moving ---

// Leans the step (dx, dy) toward the best target and slows it on one. Only what goes toward a target is bent, so leaving is free.
void attract(const Pointer& p, float x, float y, float& dx, float& dy) {
    const PointerFeel& feel = pointer_feel;
    const float length = hypotf(dx, dy);
    if (length == 0) return;
    float best = 0, to_x = 0, to_y = 0, slowed = 1;
    for (int i = 0; i < p.count; ++i) {
        const PointerTarget& t = p.targets[i];
        if (!(t.flags & kTargetPull)) continue;
        const bool star = t.flags & kTargetStar;
        const float reach = star ? feel.star_reach : feel.pull_reach, away = gap(t, x, y);
        if (away > reach) continue;
        if (away == 0) slowed = fminf(slowed, star ? feel.star_slow : feel.slow);
        const float cx = t.x - x, cy = t.y - y, far = hypotf(cx, cy), toward = cx * dx + cy * dy;
        if (toward <= 0 || far <= length) continue;  // it leaves, or gets there by itself
        const float strength = (star ? feel.star_pull : feel.pull) * (1 - away / reach) * toward / (far * length);
        if (strength > best) best = strength, to_x = cx / far, to_y = cy / far;
    }
    const float bent_x = dx / length + to_x * best, bent_y = dy / length + to_y * best;
    const float size = length * slowed / hypotf(bent_x, bent_y);
    dx = bent_x * size, dy = bent_y * size;
}

// --- jumping ---

bool covered(const Pointer& p, int target, float x, float y) {  // by one that the game asks first, and that would get the press
    for (int i = 0; i < target; ++i) {
        if ((p.targets[i].flags & kTargetJump) && gap(p.targets[i], x, y) == 0) return true;
    }
    return false;
}

void go_to(Pointer& p, int target) {
    static const float kPlaces[][2] = {{0, 0}, {0, 0.6f}, {0, -0.6f}, {0.6f, 0}, {-0.6f, 0}, {0.6f, 0.6f}, {-0.6f, 0.6f}, {0.6f, -0.6f}, {-0.6f, -0.6f}};
    const PointerTarget& t = p.targets[target];
    p.at = t.key, p.at_x = p.at_y = 0, p.missing = 0;
    for (const auto& place : kPlaces) {
        const float x = t.x + place[0] * t.half_w, y = t.y + place[1] * t.half_h;
        if (gap(t, x, y) > 0 || covered(p, target, x, y)) continue;
        p.at_x = place[0], p.at_y = place[1];
        break;
    }
}

Way pressed_way(const Pointer& p, const GxbPad& pad, bool stick) {
    Way held = kNowhere;
    for (int i = 0; i < 4; ++i) {
        if (!(pad.held & kButtons[i])) continue;
        if (!(p.buttons & kButtons[i])) return static_cast<Way>(i);  // the newest one
        if (held == kNowhere || p.way == i) held = static_cast<Way>(i);
    }
    if (held != kNowhere || !stick) return held;
    const float x = fabsf(pad.lx), y = fabsf(pad.ly), most = fmaxf(x, y);
    const Way way = x > y ? (pad.lx > 0 ? kRight : kLeft) : (pad.ly > 0 ? kUp : kDown);
    if (p.way != kNowhere && most > pointer_feel.jump_release) {
        // Another direction only when it is clear, so that a thumb that slides around the edge doesn't jump
        const float same = p.way == kLeft ? -pad.lx : p.way == kRight ? pad.lx : p.way == kUp ? pad.ly : -pad.ly;
        if (same > pointer_feel.jump_release && most < 1.5f * same) return p.way;
    }
    return most >= pointer_feel.jump_push ? way : kNowhere;
}

// Whether a jump is due in this step, and where to.
Way jump_way(Pointer& p, const GxbPad& pad, float seconds) {
    const Way way = pressed_way(p, pad, true);
    p.buttons = pad.held;
    if (way != p.way) {
        p.way = way;
        p.held = 0, p.next = pointer_feel.repeat_first;
        p.old_way = !p.scene.jump;
        if (p.old_way) return kNowhere;
    } else {
        if (way == kNowhere) return way;
        if (!p.scene.jump) p.old_way = true;
        p.held += seconds;
        if (p.old_way || p.held < p.next) return kNowhere;
        p.next += pointer_feel.repeat_next;
    }
    if (way == kNowhere || (way <= kDown ? p.scene.own_y : p.scene.own_x)) return kNowhere;
    return way;
}

// How far it is from one to the other in the direction pressed, -1: it isn't that way. `any`: also when it is more beside than ahead.
float cost(const PointerTarget& from, const PointerTarget& to, int way, bool any = false) {
    const PointerFeel& feel = pointer_feel;
    const bool upright = way <= kDown;
    const float sign = way == kUp || way == kLeft ? -1.0f : 1.0f;
    const auto along_half = [upright](const PointerTarget& t) { return upright && !(t.flags & kTargetRound) ? t.half_h : t.half_w; };
    const auto across_half = [upright](const PointerTarget& t) { return upright || (t.flags & kTargetRound) ? t.half_w : t.half_h; };
    const float along = sign * (upright ? to.y - from.y : to.x - from.x), across = fabsf(upright ? to.x - from.x : to.y - from.y);
    if (along < 1) return -1;
    const float ahead = fmaxf(along - along_half(from) - along_half(to), 0.0f), aside = fmaxf(across - across_half(from) - across_half(to), 0.0f);
    if (!any && along < feel.slant * across && (aside > 0 || ahead == 0)) return -1;
    // The gaps between the edges decide. The centers only do where those are the same, as in a grid
    return ahead + (aside > 0 ? feel.across_cost * aside + feel.crooked_cost : 0) + 0.25f * across + 0.1f * along;
}

int closest(const PointerTarget* targets, int count, const PointerTarget& from, int way) {
    int best = -1;
    float least = 0;
    for (int i = 0; i < count; ++i) {
        if (!(targets[i].flags & kTargetJump) || &targets[i] == &from) continue;
        const float c = cost(from, targets[i], way);
        if (c >= 0 && (best < 0 || c < least)) best = i, least = c;
    }
    return best;
}

signed char ways[kTargets][4];

int nearest(const Pointer& p, float x, float y) {
    int best = -1;
    for (int i = 0; i < p.count; ++i) {
        if (!(p.targets[i].flags & kTargetJump)) continue;
        if (best < 0 || gap(p.targets[i], x, y) < gap(p.targets[best], x, y)) best = i;
    }
    return best;
}

void jump(Pointer& p, Way way, float x, float y) {
    int from = find(p, p.at);
    if (from < 0) from = nearest(p, x, y);
    if (from >= 0 && p.targets[from].key != p.at && gap(p.targets[from], x, y) > 0) from = -1;  // it is on nothing
    // Back the way it came, also where another button would be a little closer
    int to = p.at && p.before_way == way ? find(p, p.before) : -1;
    if (to >= 0 && !(p.targets[to].flags & kTargetJump)) to = -1;
    if (to < 0 && from >= 0) {
        pointer_ways(p.targets, p.count, ways);
        to = ways[from][way];
    }
    if (to < 0 && from < 0) to = closest(p.targets, p.count, {0, 0, x, y, 0, 0}, way);
    if (to < 0 && from < 0) to = nearest(p, x, y);  // nothing that way, but the first press should show something
    if (to < 0) return;
    p.before = from >= 0 ? p.targets[from].key : 0;
    p.before_way = kBack[way];
    go_to(p, to);
}

}  // namespace

// The closest ones, and then a repair: in about one of 70 made-up layouts that alone leaves a button that none leads to. Such a one
// gets the direction whose own target loses the least by it and can be reached some other way. Only done
// in the step in which a direction is pressed.
void pointer_ways(const PointerTarget* targets, int count, signed char (*next)[4]) {
    unsigned char led[kTargets] = {};  // how many lead there
    for (int i = 0; i < count; ++i) {
        for (int way = 0; way < 4; ++way) {
            next[i][way] = targets[i].flags & kTargetJump ? static_cast<signed char>(closest(targets, count, targets[i], way)) : -1;
            if (next[i][way] >= 0) ++led[next[i][way]];
        }
    }
    for (int root = 0; root < count; ++root) {
        if (!(targets[root].flags & kTargetJump)) continue;
        unsigned char queue[kTargets];
        bool reached[kTargets] = {};
        int found = 1;
        queue[0] = static_cast<unsigned char>(root), reached[root] = true;
        for (int at = 0; at < found; ++at) {
            for (const signed char to : next[queue[at]]) {
                if (to >= 0 && !reached[to]) reached[to] = true, queue[found++] = static_cast<unsigned char>(to);
            }
        }
        for (int lost = 0; lost < count; ++lost) {
            if (reached[lost] || !(targets[lost].flags & kTargetJump)) continue;
            signed char* best = nullptr;
            float least = 0;
            for (int i = 0; i < count; ++i) {
                if (i == lost || !reached[i]) continue;
                for (int way = 0; way < 4; ++way) {
                    const int now = next[i][way];
                    if (now >= 0 && led[now] < 2) continue;
                    float worse = cost(targets[i], targets[lost], way, true);
                    if (worse < 0) continue;
                    if (now >= 0) worse -= cost(targets[i], targets[now], way, true);
                    if (!best || worse < least) best = &next[i][way], least = worse;
                }
            }
            if (!best) continue;
            if (*best >= 0) --led[*best];
            *best = static_cast<signed char>(lost), ++led[lost], reached[lost] = true;
        }
    }
}

void pointer_offer(int player, unsigned key, float x, float y, float half_w, float half_h, unsigned flags) {
    Pointer& p = pointers[player & 1];
    const int same = find(p, key);  // asked twice in a step, or in the step before while nobody read the pad
    if (same < 0 && p.count == kTargets) return;
    if (same >= 0) flags |= p.targets[same].flags & kTargetJump;
    p.targets[same < 0 ? p.count++ : same] = {key, flags, x, y, half_w, half_h};
}

static void place(const Pointer& p, float x, float y, float& px, float& py) {
    px = (x + 1) * 0.5f * p.scene.width, py = (y + 1) * 0.5f * p.scene.height;
}

static float last_x[2], last_y[2];  // in pixels

bool pointer_near(int player, float x, float y, float radius, unsigned flags) {
    const Pointer& p = pointers[player & 1];
    const float reach = flags & kTargetStar ? pointer_feel.star_reach : pointer_feel.pull_reach;
    // A step moves it by 13 pixels at most at the usual speed, and by twice that at 200%
    return p.moves && pointer_feel.magnet && hypotf(x - last_x[player & 1], y - last_y[player & 1]) < radius + reach + 32;
}

bool pointer_step(int player, const GxbPad& pad, float seconds, float& x, float& y) {
    const PointerFeel& feel = pointer_feel;
    Pointer& p = pointers[player & 1];
    p.scene = {};
    gxb_pointer_scene(player, &p.scene);
    if (pad.times != p.times) {
        if (!p.times && player == 1) x = feel.second_x;
        p.times = pad.times;
        p.count = 0, p.at = p.before = 0, p.way = kNowhere, p.pushed = 0, p.unused = 0, p.unmoved = kNever, p.buttons = pad.held;
    }
    if (p.unused < kNever) ++p.unused;
    if (p.unmoved < kNever) ++p.unmoved;
    if (p.scene.shown || (pad.held & (GXB_PAD_RSTICK | GXB_PAD_R))) p.unused = 0;

    const bool dragging = p.scene.drag && (pad.held & GXB_PAD_A);
    float right = pad.rx, up = pad.ry;
    if (p.scene.left || dragging) right += pad.lx, up += pad.ly;
    float push = hypotf(right, up);
    if (push > 1) right /= push, up /= push, push = 1;
    p.moves = push > 0;

    const Way way = jump_way(p, pad, seconds);
    if (pad.held & GXB_PAD_RSTICK) {
        x = y = 0;
        p.at = 0, p.pushed = 0;
    } else if (push > 0) {
        p.at = 0, p.unused = p.unmoved = 0;
        p.pushed += seconds;
        const float ramp = p.pushed < feel.ramp_seconds ? feel.ramp_start + (1 - feel.ramp_start) * p.pushed / feel.ramp_seconds : 1;
        const float move = 2 / feel.cross_seconds * seconds * ramp * (1 - feel.curve + feel.curve * push);
        float dx = right * move, dy = -up * move * feel.aspect;
        if (feel.magnet && p.scene.magnet && !dragging && p.count) {
            float px, py;
            const float to_x = 0.5f * p.scene.width, to_y = 0.5f * p.scene.height;
            place(p, x, y, px, py);
            dx *= to_x, dy *= to_y;
            attract(p, px, py, dx, dy);
            dx /= to_x, dy /= to_y;
        }
        x = clamped(x + dx, -1, 1), y = clamped(y + dy, -1, 1);
    } else {
        p.pushed = 0;
        if (p.scene.jump && !dragging && way != kNowhere) {
            float px, py;
            place(p, x, y, px, py);
            jump(p, way, px, py);
            p.unused = 0;
        }
        // It stays on the button it was put on, also when that moves, as the galaxies in a dome do
        const int on = p.scene.jump ? find(p, p.at) : -1;
        if (on >= 0) {
            const PointerTarget& t = p.targets[on];
            p.missing = 0;
            x = clamped((t.x + p.at_x * t.half_w) / p.scene.width * 2 - 1, -1, 1);
            y = clamped((t.y + p.at_y * t.half_h) / p.scene.height * 2 - 1, -1, 1);
        } else if (p.at && ++p.missing > kForgotten) {
            p.at = 0;
        }
    }
    place(p, x, y, last_x[player & 1], last_y[player & 1]);
    p.count = 0;
    return true;
}

bool pointer_hidden(int player) {
    return static_cast<float>(pointers[player & 1].unused) >= pointer_feel.hide_seconds * 60;
}

float pointer_bit_reach(int player) {
    const float still = static_cast<float>(pointers[player & 1].unmoved);
    return still < pointer_feel.hide_seconds * 60 ? pointer_feel.bit_reach : 0.0f;
}

}  // namespace gxb

// SPDX-License-Identifier: GPL-3.0-only
//
// The star pointer on a controller (I04): speed, magnet, jumps between buttons, hiding, player 2. src/port/pointer.cpp decides,
// src/sdk/wpad/pointer_game.cpp asks the game. Built-in types only.
//
// The game marks its targets itself: a button that can be pressed, or an enemy that can be held, asks in every step whether the
// pointer is on it. Whoever asks is offered here, and in the next step the pointer knows what there is. So nothing hidden or
// switched off is ever among them, and no list of menus is needed.
//
// All sizes are pixels of the game's screen, which is 456 high and 608 or 832 wide. Everything runs in the game's step.
#pragma once

#include "gxb/pad.h"

namespace gxb {

// EVERY NUMBER THAT SHAPES THE POINTER. This is the place to tune it; what to try first is in docs/controls-and-ui.md.
struct PointerFeel {
    // --- speed ---
    float cross_seconds = 0.8f;   // From edge to edge of the screen, sideways, with a full push. The "Pointer speed" row divides it.
    float ramp_seconds = 0.15f;   // How long a push takes to reach full speed. Longer is calmer for small steps, and feels heavier.
    float ramp_start = 0.4f;      // The part of the speed that is there at once. At 1 there is no ramp.
    float curve = 0.5f;           // 0: speed follows the push. 1: its square, so a small push is much slower than a full one.
    float aspect = 4.0f / 3.0f;   // Not to tune: the shape of the picture, so that both directions are equally fast. KPADInit() sets it.

    // --- magnet: only bends and slows what the stick does, so a pointer at rest stays where it is ---
    int magnet = 1;               // The "Pointer magnet" row.
    float pull_reach = 40.0f;     // How far from a target's edge the pointer begins to lean toward it.
    float pull = 0.6f;            // How strongly, at the edge. 1 adds as much toward the target as the stick gives in its own direction.
    float slow = 0.65f;           // The part of the speed that is left on a target. Lower makes stopping on it easier, and leaving slower.
    float star_reach = 90.0f;     // The three again for pull stars, which are small, far away and needed in a hurry.
    float star_pull = 1.5f;
    float star_slow = 0.45f;

    // --- star bits ---
    float bit_reach = 30.0f;      // Added to the 15 pixels around the pointer in which the game collects, while it is in use.

    // --- hiding ---
    float hide_seconds = 3.0f;    // Without use for this long it is gone, where the game doesn't need it.

    // --- jumps between buttons, in menus ---
    float jump_push = 0.6f;       // How far the left stick has to go to jump.
    float jump_release = 0.4f;    // And to come back before the next one. The gap keeps a shaky thumb from jumping twice.
    float repeat_first = 0.4f;    // Held, it jumps again after these seconds,
    float repeat_next = 0.16f;    // and then as often as this.
    float across_cost = 3.0f;     // A pixel off to the side of the direction pressed counts as this many ahead. Higher: straighter jumps.
    float crooked_cost = 80.0f;   // Added for a button that isn't straight ahead at all, so that one further on in line comes first.
    float slant = 0.35f;          // A button counts as "above" if it is up by at least this part of what it is off to the side.

    // --- player 2 ---
    float second_x = 0.16f;       // Where the co-star's pointer starts, -1 to 1, so that the two don't cover each other.
};
extern PointerFeel pointer_feel;

// What the game is doing, for one player. Asked once per step.
struct PointerScene {
    float width, height;    // of the screen
    bool shown;             // the game needs it: never hidden
    bool magnet;            // targets pull
    bool jump;              // a menu: the D-pad and the left stick go from button to button
    bool drag;              // while A is held, something is pulled along: no magnet, no jumps, and the left stick moves it too
    bool left;              // the left stick moves the pointer like the right one
    bool own_x, own_y;      // the screen itself uses left and right, or up and down
};

enum {
    kTargetJump = 1,    // a stop for the D-pad
    kTargetPull = 2,    // for the magnet
    kTargetStar = 4,    // a pull star: the stronger numbers
    kTargetRound = 8,   // half_w is its radius
};

// A target that asked in this step. `key` is who, the same in every step.
void pointer_offer(int player, unsigned key, float x, float y, float half_w, float half_h, unsigned flags);
// Whether the magnet could care for a target there: worth a look at whether a wall is in front of it.
bool pointer_near(int player, float x, float y, float radius, unsigned flags);

// remote_hooks.pointer
bool pointer_step(int player, const GxbPad& pad, float seconds, float& x, float& y);

bool pointer_hidden(int player);      // not drawn
float pointer_bit_reach(int player);  // what to add to the radius for star bits

struct PointerTarget {
    unsigned key, flags;
    float x, y, half_w, half_h;
};
enum { kPointerTargets = 64 };  // the galaxy map has the most: about 45
// Where each button leads, up, down, left, right, -1: nowhere. Every one can be reached from every other.
void pointer_ways(const PointerTarget* targets, int count, signed char (*next)[4]);

}  // namespace gxb

// src/sdk/wpad/pointer_game.cpp, or the test
void gxb_pointer_scene(int player, gxb::PointerScene* scene);

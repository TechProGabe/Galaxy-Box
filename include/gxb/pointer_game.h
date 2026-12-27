// SPDX-License-Identifier: GPL-3.0-only
//
// What the game's own pointer code calls (I04), by one-line patches: who asks for the star pointer, and whether to draw it.
// src/sdk/wpad/pointer_game.cpp. The rest is in gxb/pointer.h.
#pragma once

class GalaxyMapTitle;
class LayoutActor;
class LiveActor;
class StarPointerLayoutTarget;
class StarPointerTarget;
namespace JGeometry {
template <typename T>
struct TVec3;
}

// An object, a pane or a circle in a layout asks whether the pointer is on it. `touch`: the pointer reacts to it. That is how the
// game tells what can be used from what only looks. The first returns what to add to the pointer's radius, which is for star bits.
float gxb_pointer_ask(const LiveActor* actor, const StarPointerTarget* target, long channel, bool touch);
void gxb_pointer_ask(const LayoutActor* actor, const char* pane, long channel, bool touch);
void gxb_pointer_ask(const LayoutActor* actor, const StarPointerLayoutTarget* target, long channel);

// The screen uses left and right itself, or up and down. In every step in which it does.
void gxb_pointer_keeps(bool left_right);

// A star bit there comes to Mario without the pointer, while the right stick is the camera (I05), or always with the setting auto_star_bits.
bool gxb_star_bit_near(const JGeometry::TVec3<float>& at);

// 0 when it hasn't been used for a while where the game doesn't need it.
bool gxb_pointer_shown(long channel);

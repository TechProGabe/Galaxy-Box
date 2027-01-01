// The Wii Remote and Nunchuk that the game sees, made from an Xbox pad (I02). kpad.cpp gives them to the game; this is the part
// that other cards plug into. Buttons, what each game action needs and where the game reads it: docs/controls-and-ui.md.
//
// Built-in types only, so files on either side can include it. Everything runs in the game's step, on its thread.
#pragma once

#include "gxb/camera_mode.h"
#include "gxb/pad.h"
#include "gxb/pointer.h"

namespace gxb {

struct Vec {
    float x, y, z;
};

// What the game can't get from buttons alone. A null function means the plain version.
struct RemoteHooks {
    // Tilt (I03, gxb/tilt.h). Which way is down for each hand, in g and in KPAD's axes: x to the left, y out of the face with the
    // buttons, z away from the player. Both come in as {0, -1, 0}: lying flat, buttons up. Once per step.
    void (*tilt)(int player, const GxbPad& pad, Vec& remote, Vec& nunchuk);

    // The pointer (I04, gxb/pointer.h). Moves x and y, -1 to 1, right and down are positive, by one step of `seconds`. False: it
    // points beside the screen. Without a function it stays in the middle.
    bool (*pointer)(int player, const GxbPad& pad, float seconds, float& x, float& y);

    // The right stick as the camera (I05, gxb/camera_mode.h), for player 1. Changes what the game and the pointer see of the pad. True:
    // the pointer goes to the middle.
    bool (*camera)(GxbPad& game, GxbPad& pointer, float seconds);

    // True while Mario can be moved: B then spins. Otherwise, and without this, it is the Remote's B, which cancels.
    bool (*in_play)();

    // True while A would take hold of something with the pointer: a pull star or a pod under it, or the bubble. Player 1's right trigger
    // is then A, so that the thumb can stay on the right stick, and shoots everywhere else.
    bool (*grabs)();

    // True in menus. Player 1's left stick then moves the pointer, as the right one does, and the game doesn't get it.
    bool (*in_menu)();

    // SEAM U03: what is held on all pads, once per step. While this is set, Back is the port's and the game gets no -.
    void (*buttons)(unsigned held);

    // What the first player's pad holds, once per step. The buttons that come back are not for the game until they are let go
    // (gxb/skip.h).
    unsigned (*taken)(unsigned held);

    // Buttons that the first player's pad has in this step although nobody holds them (gxb/skip.h).
    unsigned (*given)();

    // Before the pads are read, once per step. Only in developer builds: scripted input and the state hash (H03, H04).
    void (*step)();

    // SEAM A05: how loud the Remote's speaker is, 0 to 127. At 0, and without this, the game takes it for turned off, and plays
    // another sound on the TV where it has one.
    int (*speaker)();
};
extern RemoteHooks remote_hooks;

// How many Remotes there can be, 1 or 2. With 2, the next pad is the co-star; the game notices by itself.
void remote_players(int count);
int remote_port(int player);  // the pad this player holds, 0 to 3, or -1

// How many samples a second the Remote's radio brings. The game's thresholds are for this rate.
constexpr int kSamplesPerSecond = 200, kStepsPerSecond = 60;

// One shake of a hand: what its accelerometer adds to gravity. The numbers are chosen for WPadHVSwing, which compares each
// sample with the one 20 before it (1 g apart is a swing for the Remote, 2 g for the Nunchuk) after KPAD has smoothed them:
//
//   kick   as hard as the sensor can show, so that the smoothed value passes the threshold within the step
//   hold   a bit over the threshold until the comparison has caught up: one swing of five or six steps
//   fade   so slowly that going back isn't a second swing
//
// The next shake goes the other way, as with a real hand. A press during the first 48 samples waits for its turn: before
// that the game wouldn't take it for a new swing. The Remote shakes along its length, which only the ball looks at.
class Shake {
public:
    enum Hand { kRemote, kNunchuk };
    explicit constexpr Shake(Hand hand) : hand_(hand) {}

    void press() { waiting_ = true; }
    void forget() { waiting_ = false; }  // the press that waits
    void reset() { at_ = kEnd, way_ = -1.0f, waiting_ = false; }
    bool at_rest() const { return at_ >= kEnd && !waiting_; }
    Vec sample();  // the next one, in g, before the sensor's limit

private:
    static constexpr int kKick = 3, kNunchukKick = 5, kHold = 24, kAgain = 48, kEnd = 84;
    Hand hand_;
    int at_ = kEnd;
    float way_ = -1.0f;
    bool waiting_ = false;
};

}  // namespace gxb

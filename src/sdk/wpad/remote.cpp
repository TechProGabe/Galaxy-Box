// The shake and the plain pointer of the synthetic Remote (I02). Interface and reasons: remote.h.
#include "sdk/wpad/remote.h"

namespace gxb {

RemoteHooks remote_hooks;
PointerFeel pointer_feel;

Vec Shake::sample() {
    if (waiting_ && at_ >= kAgain) {
        waiting_ = false;
        at_ = 0;
        way_ = -way_;
    }
    if (at_ >= kEnd) return {0, 0, 0};
    int at = at_++;
    float fade = at < kHold ? 1.0f : static_cast<float>(kEnd - at) / (kEnd - kHold);
    if (hand_ == kRemote) return {0, 0, way_ * (at < kKick ? 3.0f : 1.3f * fade)};
    // The Nunchuk needs twice the change and shows less, so it takes all three directions. Up always, against gravity.
    float side = at < kNunchukKick ? 2.1f : 1.45f * fade, up = at < kNunchukKick ? 3.1f : 1.45f * fade;
    return {way_ * side, up, way_ * side};
}

bool pointer_plain(int player, const GxbPad& pad, float seconds, float& x, float& y) {
    static float pushed[2];  // for how long
    const PointerFeel& feel = pointer_feel;
    if (pad.held & GXB_PAD_RSTICK) {
        x = y = 0;
        return true;
    }
    float push = __builtin_sqrtf(pad.rx * pad.rx + pad.ry * pad.ry);
    float& time = pushed[player & 1];
    if (push == 0) {
        time = 0;
        return true;
    }
    time += seconds;
    float ramp = time < feel.ramp_seconds ? feel.ramp_start + (1 - feel.ramp_start) * time / feel.ramp_seconds : 1;
    float move = 2 / feel.cross_seconds * seconds * ramp * (1 - feel.curve + feel.curve * push);
    x += pad.rx * move;
    y -= pad.ry * move * feel.aspect;
    x = x < -1 ? -1 : x > 1 ? 1 : x;
    y = y < -1 ? -1 : y > 1 ? 1 : y;
    return true;
}

}  // namespace gxb

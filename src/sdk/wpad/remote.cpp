// The shake of the synthetic Remote (I02). Interface and reasons: remote.h.
#include "sdk/wpad/remote.h"

namespace gxb {

RemoteHooks remote_hooks;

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

}  // namespace gxb

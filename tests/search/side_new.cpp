// SPDX-License-Identifier: GPL-3.0-or-later
#include "new_StageEffectDataTable.cpp"
#include "new_AreaObjContainer.cpp"
#include "new_WPadAcceleration.cpp"
#include "new_AudSoundNameConverter.cpp"
#define SIDE side_new
#define SIDE_NAME new_side
#include "side.inc"

// What the acceleration asks of the rest: one pad, with the samples of this step
KPADStatus given[16];
int given_count;
KPADStatus* WPad::getKPadStatus(u32 index) const { return static_cast<int>(index) < given_count ? given + index : nullptr; }
s32 WPad::getValidStatusCount() const { return given_count; }
namespace MR {
bool isDeviceFreeStyle(const KPADStatus*) { return true; }
bool isEqualString(const char* a, const char* b) { return !strcmp(a, b); }
}  // namespace MR
namespace JGadget {
u32 getHashCode(const char*) { return 0; }  // the test gives the hashes
}
extern "C" void KPADSetAccParam(s32, f32, f32) {}

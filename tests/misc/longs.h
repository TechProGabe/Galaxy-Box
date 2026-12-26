// SPDX-License-Identifier: GPL-3.0-or-later
//
// Before MarioActorSpecialDraw.cpp: it asks for a number between 0L and 8L. A long is an s32 on the console, but not on this computer.
#pragma once
#include <Game/Util/MathUtil.hpp>
namespace MR {
inline s32 getRandom(long min, long max) { return getRandom(static_cast<s32>(min), static_cast<s32>(max)); }
}  // namespace MR

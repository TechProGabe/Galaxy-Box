// SPDX-License-Identifier: GPL-3.0-or-later
//
// The driver's console side. Whoever makes the Direct3D device calls these two around CreateDevice.
#ifndef GXB_NV2A_DEVICE_H
#define GXB_NV2A_DEVICE_H

#include <xtl.h>

#include "nv2a/nv2a.h"

namespace gxb {
namespace nv2a {

enum { kPushBytes = 1024 * 1024, kCopiesMost = 1740 * 1024 };   /* the ledger's lines "push" and "copies" */

/* Before CreateDevice: the push buffer's size, a color buffer with alpha, and a 24-bit depth buffer. Direct3D then lays
 * all of them out in tiles and turns depth compression on. The video mode stays the caller's. */
void device_wanted(D3DPRESENT_PARAMETERS* want);

/* After CreateDevice: takes the ring's memory, checks the tiles and starts the driver. copies_bytes: memory for screen
 * copies, or 0. False: the device has no depth buffer, so device_wanted() wasn't called. The driver logs with gxb_log. */
bool device_start(uint32_t copies_bytes);

/* While the game runs: called between two looks at a fence. It must let the game's other threads have the CPU, which only an
 * OS call does (docs/threads.md). Without it the driver gives way to the kernel's threads. */
void device_rest(void (*rest)());

}  // namespace nv2a
}  // namespace gxb
#endif

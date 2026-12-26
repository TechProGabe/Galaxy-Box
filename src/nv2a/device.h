// SPDX-License-Identifier: GPL-3.0-or-later
//
// The driver's console side. Whoever makes the Direct3D device calls these two around CreateDevice.
#ifndef GXB_NV2A_DEVICE_H
#define GXB_NV2A_DEVICE_H

#include <xtl.h>

#include "nv2a/nv2a.h"

namespace gxb {
namespace nv2a {

enum { kCopiesMost = 1740 * 1024 };   /* the ledger's line "copies" */

/* Before CreateDevice: the push buffer's size, a color buffer with alpha, and a 24-bit depth buffer. Direct3D then lays
 * all of them out in tiles and turns depth compression on. The video mode stays the caller's. */
void device_wanted(D3DPRESENT_PARAMETERS* want);

/* After CreateDevice: takes the ring's memory, checks the tiles and starts the driver. copies_bytes: memory for screen
 * copies, or 0. False: no memory; then nothing was started and Direct3D is as it was. */
bool device_start(void (*log)(const char* line), uint32_t copies_bytes);

/* Contiguous, write-combined memory that is never given back. The one place where the driver gets any. NULL is logged. */
uint8_t* device_memory(const char* what, uint32_t bytes, uint32_t* gpu);

}  // namespace nv2a
}  // namespace gxb
#endif

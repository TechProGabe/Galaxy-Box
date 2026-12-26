// The graphics test's screen for an error of the graphics chip. src/hw/gpu_error.cpp; no other build has it.
#pragma once

#include <stdint.h>

#if GXB_GFX_TEST
void gxb_gpu_error_show(const uint32_t* stack, bool drawing);
void gxb_gpu_error_waits(bool);  // the watchdog's thread has nothing to do now, so it can run each second
void gxb_gpu_error_blank();  // from each vertical blank
#endif

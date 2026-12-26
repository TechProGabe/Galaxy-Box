// SPDX-License-Identifier: GPL-3.0-or-later
//
// The profiler's file, prof.bin (O05): src/hw/prof.cpp writes it, tools/prof.py reads it. Little-endian.
// A head of kHead bytes, text: kMagic, then the line that also begins a crash report, with the build and where the program lies, then
// zeros. After it 32-bit words, one for each tick of the kernel's clock and some between them:
//
//   bits 31-30  0: a sample. 29: the CPU was in the kernel. 28-24: the thread's number. 23-0: the address, or if in the kernel, where it
//               was called from (0: not found)
//   bits 31-30  3: 29-24 say what, 23-0 are a number:
//     0 nobody we know had the CPU    1 thread n had, but its place couldn't be read    2 no samples for n ticks: something kept the
//     sampler from running    3 thread n is called..., in the next four words    4 the end, with seven words, see prof.cpp
#pragma once

#include <stdint.h>

#ifdef __cplusplus
namespace gxb::prof {

constexpr uint32_t kHead = 256;
constexpr char kMagic[] = "GXBPROF1 ";
enum What : uint32_t { kNobody, kUnreadable, kLate, kName, kEnd };

constexpr uint32_t special(What what, uint32_t number) { return 3u << 30 | what << 24 | (number & 0xFFFFFF); }
constexpr uint32_t place(uint32_t thread, bool in_kernel, uint32_t address) {
    return (in_kernel ? 1u << 29 : 0) | (thread & 31) << 24 | (address & 0xFFFFFF);
}

}  // namespace gxb::prof
extern "C"
#endif
void gxb_prof_start(void);  // developer builds only. Samples if D:\prof.txt is there

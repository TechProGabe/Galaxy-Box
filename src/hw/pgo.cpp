// SPDX-License-Identifier: GPL-3.0-only
//
// The training build (tools/build.py --train; docs/performance.md, "PGO"): what stands in for LLVM's profile runtime. The compiler puts a counter
// beside each branch, all of them between these two: the linker sorts by what comes after the $. The made-up console reads them at the end
// (tools/play.py writes them to pgo.bin), so nothing here saves them.
#if GXB_TRAIN
extern "C" {
int __llvm_profile_runtime;
__attribute__((section(".lprfc$A"), used)) unsigned long long gxb_pgo_first = 0;
__attribute__((section(".lprfc$Z"), used)) unsigned long long gxb_pgo_last = 0;
}
#endif

// One half of the small program that tests/pgo/test_pgo.py builds like a training build. SPDX-License-Identifier: GPL-3.0-or-later
int step(int);
static __attribute__((noinline)) int own(int x) { return x > 7 ? x * 3 : x - 1; }  // the other file has one of the same name

__attribute__((noinline)) int loop(int n) {
    int sum = 0;
    for (int i = 0; i < n; ++i) sum += i & 1 ? own(i) : step(i);
    return sum;
}

extern "C" int entry() { return loop(10) + own(step(3)); }

// What stands in for LLVM's profile runtime, as src/hw/pgo.cpp will (O03): the linker sorts by what comes after the $
#ifdef TRAINING
extern "C" {
int __llvm_profile_runtime;
__attribute__((section(".lprfc$A"), used)) unsigned long long gxb_pgo_first = 0;
__attribute__((section(".lprfc$Z"), used)) unsigned long long gxb_pgo_last = 0;
}
#endif

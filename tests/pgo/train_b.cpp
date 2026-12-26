// The other half; see train_a.cpp. SPDX-License-Identifier: GPL-3.0-or-later
static __attribute__((noinline)) int own(int x) { return x < 100 ? x : 100; }

__attribute__((noinline)) int step(int x) {
    switch (x) {
        case 1: return 5;
        case 2: return own(x);
        case 9: return 1;
        default: return x ^ 3;
    }
}

// What the graphics chip refused, from where it is noticed to where it is written down (src/hw/chip_error.cpp). No console needed, so
// tests/crash/ has it too.
//
// One side notes and must not wait: Direct3D's deferred call, which no thread can interrupt. The other reads: the watchdog. A mistake of
// ours comes with every picture, so each kind is kept once, the first time with its data, and after that only counted.
#pragma once

#include <stdint.h>

#if defined(__i386__)  // the deferred call may have somebody else's x87 and SSE registers
#pragma clang attribute push(__attribute__((target("general-regs-only"))), apply_to = function)
#endif

namespace gxb::core {

struct Refusal {
    uint32_t source, object_class, method, data, get;
};

class Refusals {
public:
    static constexpr uint32_t kKinds = 8;

    // True for a new kind: another method, class or reason.
    bool note(const Refusal& one) {
        total_ = total_ + 1;
        for (uint32_t i = 0; i < kinds_; ++i) {
            if (kept_[i].method == one.method && kept_[i].object_class == one.object_class && kept_[i].source == one.source) return false;
        }
        if (kinds_ == kKinds) return false;
        kept_[kinds_] = one;
        __atomic_signal_fence(__ATOMIC_SEQ_CST);  // whoever sees the number sees what it counts: there is only one CPU
        kinds_ = kinds_ + 1;
        return true;
    }

    uint32_t kinds() const {
        const uint32_t n = kinds_;
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        return n;
    }
    uint32_t total() const { return total_; }
    const Refusal& operator[](uint32_t i) const { return kept_[i]; }

private:
    Refusal kept_[kKinds] = {};
    volatile uint32_t kinds_ = 0, total_ = 0;
};

}  // namespace gxb::core

#if defined(__i386__)
#pragma clang attribute pop
#endif

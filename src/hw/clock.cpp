// The clock (S02): time from the kernel's ACPI timer, checked against the display, and the CPU's real speed.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The display check, its limits and the correction record are adapted from Prime-X's xbox/src/hw/xhw_sys.c (429ece07,
// GPL-3.0-or-later). Changed: no cycle counter at all, so nothing to calibrate or distrust; blanks are timed in their own
// interrupt instead of once a frame, which makes the correction exact enough to keep; every window must be steady.
// The table of CPU multipliers is from PrometheOS's cpu_gpu.cpp (Team Resurgent, 6c46f93a, GPL-3.0).
//
// The Xbox has one CPU, so with interrupts off nothing else runs. That is the only lock here, and it works at any IRQL.
// tests/clock includes this file with GXB_CLOCK_SIM set and its own hw_ functions.
#include "gxb/clock.h"

#include <stdint.h>

#ifndef GXB_CLOCK_SIM
#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

namespace {

// The timer in the chipset, 3,375,000 Hz. Reading it is one port access inside the kernel.
GXB_INTEGER_ONLY inline uint64_t hw_ticks() { return KeQueryPerformanceCounter(); }
GXB_INTEGER_ONLY inline uint64_t hw_rate() { return KeQueryPerformanceFrequency(); }
inline uint32_t hw_kernel_ms() { return KeTickCount; }
inline void hw_stall(uint32_t us) { KeStallExecutionProcessor(us); }

class InterruptsOff {
public:
    GXB_INTEGER_ONLY InterruptsOff() { __asm__ volatile("pushfl\n\tpopl %0\n\tcli" : "=r"(flags_) : : "memory"); }
    GXB_INTEGER_ONLY ~InterruptsOff() { __asm__ volatile("pushl %0\n\tpopfl" : : "r"(flags_) : "memory", "cc"); }
    InterruptsOff(const InterruptsOff&) = delete;
    InterruptsOff& operator=(const InterruptsOff&) = delete;

private:
    uint32_t flags_;
};

// Keeps the CPU busy for a known number of cycles, and returns that number. Every multiplication needs the one before, and
// on every CPU that fits this console (Pentium III and its relatives) one takes 4 cycles. The loop's own two
// instructions run beside them. So the CPU's speed can be measured without its cycle counter, which BIOSes patch.
uint32_t hw_busy_cycles() {
    constexpr uint32_t kRounds = 4096;
    uint32_t rounds = kRounds, x = 3;
    __asm__ volatile("1:\n\t.rept 64\n\timull %0, %0\n\t.endr\n\tdecl %1\n\tjnz 1b" : "+r"(x), "+r"(rounds) : : "cc");
    return kRounds * 64 * 4;
}

// The CPU bus: a 16.667 MHz crystal times one byte of this register, divided by another.
uint32_t hw_bus_setting() {
    ULONG value = 0;
    HalReadWritePCISpace(0, 3 << 5, 0x6C, &value, sizeof value, FALSE);
    return value;
}

uint32_t hw_multiplier_setting() {
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(0x2A));
    return low >> 22 & 0x2F;
}

}  // namespace
#endif

namespace {

// --- time ----------------------------------------------------------------------------------------

constexpr uint64_t kSecond = 1000000000u;
constexpr uint32_t kKernelRate = 3375000;

// All of it is read and changed with interrupts off.
struct Clock {
    uint64_t last;    // the timer as last read
    uint64_t ticks;   // the same, but it never wraps or goes back
    uint32_t ns_num;  // one tick is ns_num / ns_den nanoseconds: 8000 / 27. Zero until the first call
    uint32_t ns_den;
    // From the display check on: time = to + (timer's time - from) * (whole + part / 2^32)
    uint64_t from, to;
    uint32_t whole, part;
};
Clock clock_state;

// Ticks between two readings. A timer that wraps at 32 bits (every 21 minutes) is followed as long as somebody asks the
// time at least every 10 minutes. One that slips back any other way counts as standing still.
GXB_INTEGER_ONLY uint64_t ticks_between(uint64_t last, uint64_t now) {
    if (now >= last) return now - last;
    uint64_t back = last - now;
    return back >= 0x80000000u && back <= 0xFFFFFFFFu ? 0x100000000u - back : 0;
}

GXB_INTEGER_ONLY uint32_t common_divisor(uint32_t a, uint32_t b) {
    while (b) {
        uint32_t rest = a % b;
        a = b;
        b = rest;
    }
    return a;
}

GXB_INTEGER_ONLY uint64_t scaled(uint64_t ns, uint32_t whole, uint32_t part) {
    uint32_t high = static_cast<uint32_t>(ns >> 32), low = static_cast<uint32_t>(ns);
    return ns * whole + static_cast<uint64_t>(high) * part + (static_cast<uint64_t>(low) * part >> 32);
}

// Interrupts must be off. Without the correction.
GXB_INTEGER_ONLY uint64_t timer_ns() {
    Clock& c = clock_state;
    uint64_t now = hw_ticks();
    if (!c.ns_den) {
        uint64_t rate = hw_rate();
        if (rate == 0 || rate > 0xFFFFFFFFu) rate = kKernelRate;
        uint32_t divisor = common_divisor(static_cast<uint32_t>(kSecond), static_cast<uint32_t>(rate));
        c.ns_num = static_cast<uint32_t>(kSecond) / divisor;
        c.ns_den = static_cast<uint32_t>(rate) / divisor;
        c.whole = 1;
        c.ticks = c.last = now;
    }
    c.ticks += ticks_between(c.last, now);
    // After a tiny step back wait for the timer to catch up, or the same ticks would be counted twice.
    if (now >= c.last || c.last - now > kKernelRate / 1000) c.last = now;
    // Rounded up: then the Wii's ticks, 18 for each of ours, come out exact.
    uint64_t groups = c.ticks / c.ns_den;
    uint64_t rest = (c.ticks - groups * c.ns_den) * c.ns_num;
    return groups * c.ns_num + (rest + c.ns_den - 1) / c.ns_den;
}

GXB_INTEGER_ONLY uint64_t corrected_ns() {
    uint64_t ns = timer_ns();
    const Clock& c = clock_state;
    return c.to + scaled(ns - c.from, c.whole, c.part);
}

uint64_t speed_now() { return static_cast<uint64_t>(clock_state.whole) << 32 | clock_state.part; }

// Changes the clock's speed from this moment on, without a jump. `speed` has 32 bits after the point.
void set_speed(uint64_t speed) {
    InterruptsOff lock;
    uint64_t ns = timer_ns();
    Clock& c = clock_state;
    c.to += scaled(ns - c.from, c.whole, c.part);
    c.from = ns;
    c.whole = static_cast<uint32_t>(speed >> 32);
    c.part = static_cast<uint32_t>(speed);
}

// Units of 100 ns, for library code.
constexpr uint32_t kLibraryRate = 10000000;
GXB_INTEGER_ONLY uint64_t library_count() { return gxb_time_ns() / (kSecond / kLibraryRate); }

// --- display check -------------------------------------------------------------------------------

constexpr uint64_t kWindow = 3 * kSecond;
constexpr uint64_t kGiveUp = 10 * kSecond;  // without enough blanks
constexpr uint32_t kMaxUnsteady = 5;        // windows
constexpr uint32_t kOne = 1u << 28;         // 1.0 for the ratios below

struct Window {
    uint64_t opened;
    uint64_t first_ns, last_ns;
    uint64_t shortest, longest;  // time from one blank to the next
    uint32_t first, last;        // the display's count
    uint32_t kernel_ms;          // the kernel's own tick when the window opened
    bool open, started;
};

struct DisplayCheck {
    Window window;  // shared with the interrupt
    uint64_t old_speed;
    uint32_t refresh_hz, unsteady;
    bool corrected;
    int result;  // GxbClock
};
DisplayCheck check;

void open_window(uint32_t refresh_hz) {
    uint64_t now = gxb_time_ns();
    InterruptsOff lock;
    check.window = {};
    check.window.opened = now;
    check.window.shortest = ~0ull;
    check.window.kernel_ms = hw_kernel_ms();
    check.window.open = true;
    check.refresh_hz = refresh_hz;
}

int finish(int result) {
    InterruptsOff lock;
    check.window.open = false;
    check.result = result;
    return result;
}

}  // namespace

extern "C" {

GXB_INTEGER_ONLY unsigned long long gxb_time_ns(void) {
    InterruptsOff lock;
    return corrected_ns();
}

GXB_INTEGER_ONLY void gxb_clock_vblank(unsigned int count) {
    InterruptsOff lock;
    Window& w = check.window;
    if (!w.open) return;
    uint64_t now = corrected_ns();
    if (!w.started) {
        w.started = true;
        w.first = count;
        w.first_ns = now;
    } else {
        uint32_t blanks = count - w.last;
        if (!blanks || w.last_ns - w.first_ns >= kWindow) return;  // a full window waits to be looked at
        uint64_t each = (now - w.last_ns) / blanks;
        if (each < w.shortest) w.shortest = each;
        if (each > w.longest) w.longest = each;
    }
    w.last = count;
    w.last_ns = now;
}

int gxb_clock_check_display(unsigned int refresh_hz, GxbLog log) {
    if (check.result != GXB_CLOCK_CHECKING) return check.result;
    if (refresh_hz != 50 && refresh_hz != 60) {
        log("clock: can't check it against a display mode of %u Hz", refresh_hz);
        return finish(GXB_CLOCK_UNKNOWN);
    }
    if (!check.window.open || refresh_hz != check.refresh_hz) {
        open_window(refresh_hz);
        return GXB_CLOCK_CHECKING;
    }
    Window w;
    {
        InterruptsOff lock;
        w = check.window;
    }
    uint64_t took = w.last_ns - w.first_ns;
    if (!w.started || took < kWindow) {
        if (gxb_time_ns() - w.opened < kGiveUp) return GXB_CLOCK_CHECKING;
        log("clock: only %u vertical blanks in 10 s, so it can't be checked against the display", w.last - w.first);
        return finish(GXB_CLOCK_UNKNOWN);
    }
    // Blanks that come unevenly mean lost interrupts or a clock that jumps, and then the average says nothing.
    uint32_t blanks = w.last - w.first;
    uint64_t average = took / blanks;
    if (w.shortest * 4 < average * 3 || w.longest * 4 > average * 5) {
        log("clock: uneven vertical blanks, %u to %u us apart", static_cast<unsigned>(w.shortest / 1000),
            static_cast<unsigned>(w.longest / 1000));
        if (++check.unsteady < kMaxUnsteady) {
            open_window(refresh_hz);
            return GXB_CLOCK_CHECKING;
        }
        log("clock: can't be checked against the display, left as it is");
        return finish(GXB_CLOCK_UNKNOWN);
    }

    // "60 Hz" is 60000 / 1001 on every NTSC signal, so 50,050,000 / 3 ns a blank.
    uint64_t expected = refresh_hz == 50 ? blanks * 20000000ull : blanks * 50050000ull / 3;
    uint64_t ratio = (expected << 28) / took;  // true time for each unit of ours
    uint32_t hz = static_cast<uint32_t>(blanks * (1000 * kSecond) / took);  // in thousandths
    uint32_t percent = static_cast<uint32_t>((static_cast<uint64_t>(kOne) * 10000 + ratio / 2) / (ratio ? ratio : 1));  // our speed, in hundredths
    log("clock: %u vertical blanks in %u ms, %u.%03u Hz in a %u Hz mode; the clock runs at %u.%02u%% of real time; kernel tick %u ms",
        blanks, static_cast<unsigned>(took / 1000000), hz / 1000, hz % 1000, refresh_hz, percent / 100, percent % 100,
        hw_kernel_ms() - w.kernel_ms);
    bool agrees = ratio >= kOne / 1000 * 985 && ratio <= kOne / 1000 * 1015;
    if (agrees) {
        log(check.corrected ? "clock: right after the correction" : "clock: agrees with the display");
        return finish(check.corrected ? GXB_CLOCK_CORRECTED : GXB_CLOCK_AGREES);
    }
    if (check.corrected) {
        set_speed(check.old_speed);
        log("clock: the correction didn't help and is undone");
        return finish(GXB_CLOCK_UNDONE);
    }
    if (ratio < kOne / 5 * 2 || ratio > kOne / 2 * 5) {
        log("clock: too far off to be an overclocked bus, left as it is");
        return finish(GXB_CLOCK_UNKNOWN);
    }
    check.old_speed = speed_now();
    check.corrected = true;
    set_speed(check.old_speed * ratio >> 28);
    log("clock: wrong, so from here on it follows the display. Checking once more");
    open_window(refresh_hz);
    return GXB_CLOCK_CHECKING;
}

// --- speed ---------------------------------------------------------------------------------------

void gxb_clock_start(GxbLog log, GxbSpeed* speed) {
    *speed = {};
    uint32_t rate = static_cast<uint32_t>(hw_rate());
    uint64_t start = gxb_time_ns();
    for (int i = 0; i < 1000; ++i) gxb_time_ns();
    uint32_t cost = static_cast<uint32_t>((gxb_time_ns() - start) / 1000);
    start = gxb_time_ns();
    hw_stall(1000);
    uint32_t stall = static_cast<uint32_t>((gxb_time_ns() - start) / 1000);
    log("clock: kernel timer %u Hz%s; reading it takes %u ns; a kernel wait of 1000 us takes %u us", rate,
        rate == kKernelRate ? "" : " (3375000 expected)", cost, stall);

    // The shortest of several runs is the one without interrupts in it.
    uint64_t shortest = ~0ull;
    uint32_t cycles = 0;
    for (int i = 0; i < 8; ++i) {
        start = gxb_time_ns();
        cycles = hw_busy_cycles();
        uint64_t took = gxb_time_ns() - start;
        if (took < shortest) shortest = took;
    }
    if (shortest) speed->cpu_khz = static_cast<uint32_t>(cycles * 1000000ull / shortest);

    uint32_t setting = hw_bus_setting(), divider = setting & 0xFF, factor = setting >> 8 & 0xFF;
    if (divider) speed->bus_khz = 50000 * factor / (3 * divider);
    // Ten times the multiplier, by the CPU's setting.
    static const struct {
        uint8_t setting, times10;
    } kMultipliers[] = {
        {0x01, 30}, {0x05, 35}, {0x02, 40}, {0x06, 45}, {0x00, 50}, {0x04, 55}, {0x0B, 60}, {0x0F, 65},  {0x09, 70},
        {0x0D, 75}, {0x0A, 80}, {0x26, 85}, {0x20, 90}, {0x24, 95}, {0x2B, 100}, {0x2F, 105}, {0x2A, 130}, {0x2C, 140},
    };
    uint32_t multiplier = hw_multiplier_setting(), times10 = 0;
    for (const auto& one : kMultipliers) {
        if (one.setting == multiplier) times10 = one.times10;
    }
    speed->cpu_set_khz = speed->bus_khz / 10 * times10;
    log("clock: CPU measured %u.%u MHz; set to %u.%u MHz, bus %u.%u MHz x %u.%u (settings %08x, %02x)", speed->cpu_khz / 1000,
        speed->cpu_khz / 100 % 10, speed->cpu_set_khz / 1000, speed->cpu_set_khz / 100 % 10, speed->bus_khz / 1000,
        speed->bus_khz / 100 % 10, times10 / 10, times10 % 10, setting, multiplier);
    if (speed->cpu_set_khz) {
        uint32_t apart = speed->cpu_khz > speed->cpu_set_khz ? speed->cpu_khz - speed->cpu_set_khz : speed->cpu_set_khz - speed->cpu_khz;
        if (apart > speed->cpu_set_khz / 33) log("clock: those differ, so the kernel timer may be off; the display check will tell");
    }
}

#if GXB_DEBUG
void gxb_clock_test_skew(unsigned int percent) { set_speed((static_cast<uint64_t>(percent) << 32) / 100); }
#endif

#ifndef GXB_CLOCK_SIM
// Library code asks for the time with these. RXDK's own count CPU cycles and claim a stock CPU (docs/boot-safety.md).
// Objects come before libraries at link time, so these win.
GXB_INTEGER_ONLY BOOL __stdcall QueryPerformanceCounter(LARGE_INTEGER* count) {
    count->QuadPart = static_cast<LONGLONG>(library_count());
    return TRUE;
}

GXB_INTEGER_ONLY BOOL __stdcall QueryPerformanceFrequency(LARGE_INTEGER* rate) {
    rate->QuadPart = kLibraryRate;
    return TRUE;
}
#endif

}  // extern "C"

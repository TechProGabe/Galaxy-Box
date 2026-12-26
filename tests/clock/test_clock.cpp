// Runs src/hw/clock.cpp on a made-up console: a CPU, a chipset timer and a display that each go at a speed of our choosing.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <atomic>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include "sim.h"

namespace {

typedef unsigned __int128 Wide;

constexpr double kStockKhz = 133333.3 * 5.5;  // the bus times the CPU's multiplier

struct Console {
    uint64_t now = 0;  // real time in nanoseconds; everything else follows from it
    uint32_t cpu_percent = 100;    // the CPU against a stock one
    uint32_t timer_percent = 100;  // the chipset timer against its right speed
    uint64_t timer_start = 0;
    uint64_t timer_from = 0, timer_base = 0;  // for a speed that changes on the way
    int64_t timer_slip = 0;
    bool wraps_at_32_bits = false;
    uint32_t read_ns = 900;
    uint32_t bus_setting = 0x0801, multiplier_setting = 0x04;
    std::recursive_mutex interrupts;
    int depth = 0;
    void (*interrupt)() = nullptr;  // runs whenever interrupts come back on

    uint64_t ticks() const {
        uint64_t t = timer_base + static_cast<uint64_t>(static_cast<Wide>(now - timer_from) * 3375000 * timer_percent / 100000000000ull);
        t += timer_start + static_cast<uint64_t>(timer_slip);
        return wraps_at_32_bits ? t & 0xFFFFFFFFu : t;
    }
    void set_timer(uint32_t percent) {
        timer_base = static_cast<uint64_t>(static_cast<Wide>(now - timer_from) * 3375000 * timer_percent / 100000000000ull) + timer_base;
        timer_from = now;
        timer_percent = percent;
    }
    // What a clock that counts CPU cycles for a stock CPU would say.
    double cycle_clock(uint64_t ns) const { return static_cast<double>(ns) * cpu_percent / 100; }
};
Console* console;
std::atomic<uint64_t> thread_ticks{0};
bool threaded;

uint64_t hw_ticks() {
    if (threaded) return ++thread_ticks;
    uint64_t t = console->ticks();
    console->now += console->read_ns;
    return t;
}
uint64_t hw_rate() { return 3375000; }
uint32_t hw_kernel_ms() { return static_cast<uint32_t>(console->now / 1000000); }
void hw_stall(uint32_t us) { console->now += us * 1000ull; }
uint32_t hw_busy_cycles() {
    console->now += static_cast<uint64_t>(1e6 * 1e6 / (kStockKhz * console->cpu_percent / 100));
    return 1000000;
}
uint32_t hw_bus_setting() { return console->bus_setting; }
uint32_t hw_multiplier_setting() { return console->multiplier_setting; }

class InterruptsOff {
public:
    InterruptsOff() {
        console->interrupts.lock();
        ++console->depth;
    }
    ~InterruptsOff() {
        void (*run)() = --console->depth == 0 ? console->interrupt : nullptr;
        console->interrupts.unlock();
        if (run) {
            console->interrupt = nullptr;
            run();
            console->interrupt = run;
        }
    }
};

}  // namespace

#define GXB_CLOCK_SIM
#include "../../src/hw/clock.cpp"

namespace {

Console& fresh() {
    delete console;
    console = new Console;
    clock_state = {};
    check = {};
    log_text.clear();
    return *console;
}

struct Display {
    uint32_t hz = 60;
    double real_hz = 60000.0 / 1001;
    uint32_t count = 1000;
    uint32_t late_ns = 100000;     // the interrupt runs up to this much late
    uint32_t lose_one_in = 0;      // interrupts nobody handles
    uint32_t stop_after = ~0u;
    uint32_t poll_every = 2;       // blanks for each drawn frame
    std::mt19937 random{1};
};

// Runs the display for `blanks`, with the game asking for the verdict at every drawn frame. Returns the last verdict.
int run_display(Display& d, uint32_t blanks) {
    int verdict = GXB_CLOCK_CHECKING;
    double start = static_cast<double>(console->now);
    for (uint32_t i = 1; i <= blanks; ++i) {
        uint64_t at = static_cast<uint64_t>(start + i * 1e9 / d.real_hz) + d.random() % (d.late_ns + 1);
        if (console->now < at) console->now = at;
        if (i <= d.stop_after) ++d.count;
        if (i <= d.stop_after && !(d.lose_one_in && d.random() % d.lose_one_in == 0)) gxb_clock_vblank(d.count);
        if (i % d.poll_every == 0) verdict = gxb_clock_check_display(d.hz, log_line);
    }
    return verdict;
}

// How far our clock is from real time over `ns`, in parts per million.
double error_ppm(uint64_t ns) {
    uint64_t real = console->now, ours = gxb_time_ns();
    // Ask often enough that a 32-bit timer can be followed.
    for (uint64_t done = 0; done < ns; done += 60 * kSecond) {
        console->now += 60 * kSecond;
        gxb_time_ns();
    }
    real = console->now - real;
    ours = gxb_time_ns() - ours;
    return (static_cast<double>(ours) - static_cast<double>(real)) / static_cast<double>(real) * 1e6;
}

void test_units() {
    std::mt19937_64 random(2);
    for (int i = 0; i < 2000000; ++i) {
        uint64_t n = random() >> random() % 64;
        CHECK(gxb_ns_to_os_ticks(n) == static_cast<uint64_t>(static_cast<Wide>(n) * 243 / 4000));
        uint64_t ticks = n / 17;  // as nanoseconds it still fits in 64 bits
        uint64_t ns = gxb_os_ticks_to_ns(ticks);
        CHECK(ns == static_cast<uint64_t>((static_cast<Wide>(ticks) * 4000 + 242) / 243));
        CHECK(gxb_ns_to_os_ticks(ns) == ticks && (!ns || gxb_ns_to_os_ticks(ns - 1) < ticks || !ticks));
    }
    CHECK(gxb_ns_to_os_ticks(kSecond) == GXB_OS_TICKS_PER_SECOND);
    Console& c = fresh();
    c.read_ns = 0;
    c.now = 8 * kSecond;
    CHECK(library_count() == 80000000);
}

// Every tick of the timer is exactly 18 of the Wii's, at any point and also around both 32-bit wraps.
void test_exact() {
    for (int wrap = 0; wrap < 2; ++wrap) {
        Console& c = fresh();
        c.wraps_at_32_bits = wrap;
        c.read_ns = 0;
        c.timer_start = 0xFFFFFFFFu - 5;
        CHECK(gxb_os_ticks() == c.timer_start * 18);
        uint64_t last = 0, timer_wraps = 0, tick_wraps = 0, last_timer = 0;
        std::mt19937_64 random(3);
        while (c.now < 30ull * 24 * 3600 * kSecond) {  // 30 days
            // Often close together, sometimes a long load.
            c.now += random() % 8 ? random() % 40000000 : random() % (600 * kSecond);
            uint64_t want = (c.timer_start + static_cast<uint64_t>(static_cast<Wide>(c.now) * 3375000 / kSecond)) * 18;
            uint64_t got = gxb_os_ticks();
            CHECK(got == want);
            CHECK(got >= last);
            // OSGetTick: the game subtracts two of them, which has to work across their own wrap.
            CHECK(static_cast<uint32_t>(got) - static_cast<uint32_t>(last) == static_cast<uint32_t>(got - last));
            tick_wraps += static_cast<uint32_t>(got) < static_cast<uint32_t>(last);
            timer_wraps += (c.ticks() & 0xFFFFFFFFu) < last_timer;
            last_timer = c.ticks() & 0xFFFFFFFFu;
            last = got;
        }
        CHECK(timer_wraps > 1000 && tick_wraps > 1000);
    }
    // One tick at a time over the wrap.
    Console& c = fresh();
    c.wraps_at_32_bits = true;
    c.read_ns = 0;
    c.timer_start = 0xFFFFFF00u;
    for (uint64_t tick = 0; tick < 1000; ++tick) {
        c.now = (tick * 8000 + 26) / 27;
        CHECK(gxb_os_ticks() == (c.timer_start + tick) * 18);
    }
}

void test_never_back() {
    Console& c = fresh();
    c.timer_start = 5000000;
    std::mt19937 random(4);
    uint64_t last = gxb_time_ns(), first = last, start = c.now;
    for (int i = 0; i < 100000; ++i) {
        c.now += random() % 100000;
        c.timer_slip = -static_cast<int64_t>(random() % 40);  // up to 12 us back
        uint64_t now = gxb_time_ns();
        CHECK(now >= last);
        last = now;
    }
    CHECK(last - first <= c.now - start && c.now - start - (last - first) < 20000);  // nothing counted twice or lost
    c.timer_slip = -4000000;  // a second back, for good: hold on, then go on from there
    CHECK(gxb_time_ns() == last || gxb_time_ns() - last < 100000);
    last = gxb_time_ns();
    c.now += kSecond;
    uint64_t passed = gxb_time_ns() - last;
    CHECK(passed > kSecond - 10000 && passed < kSecond + 10000);
}

// Interrupts that ask for the time themselves, whenever they can happen.
uint64_t seen;
void test_interrupts() {
    Console& c = fresh();
    Display d;
    c.timer_percent = 120;
    seen = 0;
    c.interrupt = [] {
        uint64_t now = gxb_time_ns();
        CHECK(now >= seen);
        seen = now;
    };
    CHECK(run_display(d, 1000) == GXB_CLOCK_CORRECTED);
    CHECK(seen > 0);
}

void test_threads() {
    fresh();
    threaded = true;
    std::vector<std::thread> threads;
    std::atomic<uint64_t> newest{0};
    std::atomic<int> wrong{0};
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 100000; ++i) {
                uint64_t before = newest.load();
                uint64_t now = gxb_time_ns();
                if (now < before) ++wrong;  // someone had already seen a later time
                uint64_t old = newest.load();
                while (old < now && !newest.compare_exchange_weak(old, now)) {}
                if (t == 0 && i % 1000 == 0) set_speed(((95ull + i / 1000 % 10) << 32) / 100);
            }
        });
    }
    for (auto& thread : threads) thread.join();
    threaded = false;
    CHECK(wrong == 0);
}

// The test the card asks for. Speed of the CPU and of the timer, each 20% off either way, in both display modes.
void test_skew() {
    printf("      CPU  timer   mode   verdict    error of our clock     a cycle-counting clock\n");
    const uint32_t cpus[] = {80, 100, 120, 191}, timers[] = {80, 100, 120};
    for (uint32_t cpu : cpus) {
        for (uint32_t timer : timers) {
            for (uint32_t hz : {50u, 60u}) {
                Console& c = fresh();
                c.cpu_percent = cpu;
                c.timer_percent = timer;
                c.wraps_at_32_bits = cpu == 120;
                Display d;
                d.hz = hz;
                d.real_hz = hz == 50 ? 50.0 : 60000.0 / 1001;
                GxbSpeed speed;
                gxb_clock_start(log_line, &speed);
                const double shown = kStockKhz * cpu / timer;  // the timer isn't corrected yet
                CHECK(speed.cpu_khz > shown * 0.995 && speed.cpu_khz < shown * 1.005);
                uint64_t before = gxb_time_ns();
                int verdict = run_display(d, 600);
                CHECK(gxb_time_ns() > before);
                CHECK(verdict == (timer == 100 ? GXB_CLOCK_AGREES : GXB_CLOCK_CORRECTED));
                double ppm = error_ppm(8 * 3600 * kSecond);
                CHECK(ppm > -100 && ppm < 100);
                if (timer == 100) CHECK(ppm > -0.01 && ppm < 0.01);  // untouched, so exact
                // The game: 60 steps for each second of our clock. Ten real minutes have to be 36,000 of them.
                uint64_t start = gxb_time_ns(), steps = 0;
                for (uint64_t end = c.now + 600 * kSecond; c.now < end; c.now += 1000000) {
                    while ((gxb_time_ns() - start) * 60 >= (steps + 1) * kSecond) ++steps;
                }
                CHECK(steps >= 35995 && steps <= 36005);
                if (hz == 60) printf("  %6u%%  %4u%%  %2u Hz   %-9s  %+7.2f ppm in 8 h   %+6.1f%%\n", cpu, timer, hz,
                       verdict == GXB_CLOCK_AGREES ? "agrees" : "corrected", ppm, c.cycle_clock(100000) / 1000 - 100);
            }
        }
    }
}

// Off by less than an overclock would make it: the display's own tolerance, so nothing is changed.
void test_small() {
    for (double off : {0.986, 0.996, 1.004, 1.014}) {
        fresh();
        Display d;
        d.real_hz *= off;
        CHECK(run_display(d, 600) == GXB_CLOCK_AGREES);
        CHECK(speed_now() == 1ull << 32);
    }
    // Lost interrupts don't matter: the display's own count says how many there were.
    fresh();
    Display d;
    d.lose_one_in = 10;
    CHECK(run_display(d, 600) == GXB_CLOCK_AGREES);
    // Nor does a main thread that is busy for a minute before it asks.
    fresh().timer_percent = 120;
    Display slow;
    slow.poll_every = 3600;
    CHECK(run_display(slow, 3600 * 6) == GXB_CLOCK_CORRECTED);
    CHECK(error_ppm(3600 * kSecond) < 100 && error_ppm(3600 * kSecond) > -100);
}

void test_refusals() {
    const uint64_t normal = 1ull << 32;
    // The first window was wrong and the timer is fine: the correction makes it worse and is undone.
    Console& c = fresh();
    c.timer_percent = 120;
    Display d;
    int verdict = GXB_CLOCK_CHECKING;
    uint64_t last = 0;
    for (int i = 0; i < 400 && verdict == GXB_CLOCK_CHECKING; ++i) {
        verdict = run_display(d, 2);
        if (check.corrected && c.timer_percent == 120) c.set_timer(100);
        CHECK(gxb_time_ns() >= last);
        last = gxb_time_ns();
    }
    CHECK(verdict == GXB_CLOCK_UNDONE);
    CHECK(speed_now() == normal);
    CHECK(error_ppm(3600 * kSecond) < 0.1);
    CHECK(run_display(d, 600) == GXB_CLOCK_UNDONE);  // and that is final
    CHECK(log_text.find("undone") != std::string::npos);

    fresh();  // no blanks at all
    Display none;
    none.stop_after = 0;
    CHECK(run_display(none, 500) == GXB_CLOCK_CHECKING);
    CHECK(run_display(none, 200) == GXB_CLOCK_UNKNOWN);
    CHECK(speed_now() == normal);

    fresh();  // they stop on the way
    Display stops;
    stops.stop_after = 100;
    CHECK(run_display(stops, 1000) == GXB_CLOCK_UNKNOWN);

    fresh();  // far too uneven
    Display uneven;
    uneven.late_ns = 14000000;
    CHECK(run_display(uneven, 2000) == GXB_CLOCK_UNKNOWN);
    CHECK(speed_now() == normal);

    fresh().timer_percent = 300;  // nothing overclocks that far
    Display far;
    CHECK(run_display(far, 600) == GXB_CLOCK_UNKNOWN);
    CHECK(speed_now() == normal);

    fresh();
    CHECK(gxb_clock_check_display(75, log_line) == GXB_CLOCK_UNKNOWN);

    fresh().timer_percent = 120;  // the video mode changes in the middle of a window
    Display first, second;
    second.hz = 50;
    second.real_hz = 50;
    CHECK(run_display(first, 100) == GXB_CLOCK_CHECKING);
    second.count = first.count;
    CHECK(run_display(second, 600) == GXB_CLOCK_CORRECTED);
    double ppm = error_ppm(3600 * kSecond);
    CHECK(ppm > -100 && ppm < 100);
}

void test_start() {
    const struct {
        uint32_t bus, multiplier;
        double times;
        uint32_t bus_khz;
    } kinds[] = {
        {0x01230801, 0x04, 5.5, 133333},   // stock
        {0x0123A010, 0x04, 5.5, 166666},   // the bus 25% faster
        {0x01230801, 0x2F, 10.5, 133333},  // a CPU swapped for one with 10.5 times
        {0x01230801, 0x3F, 0, 133333},     // a multiplier nobody has listed
        {0x01230800, 0x04, 0, 0},          // nonsense
    };
    for (const auto& kind : kinds) {
        Console& c = fresh();
        c.bus_setting = kind.bus;
        c.multiplier_setting = kind.multiplier;
        c.cpu_percent = 150;
        GxbSpeed speed;
        gxb_clock_start(log_line, &speed);
        CHECK(speed.bus_khz == kind.bus_khz);
        const double set = kind.bus_khz * kind.times;
        CHECK(speed.cpu_set_khz > set - 100 && speed.cpu_set_khz < set + 100);
        CHECK(speed.cpu_khz > kStockKhz * 1.495 && speed.cpu_khz < kStockKhz * 1.505);
        CHECK((log_text.find("those differ") != std::string::npos) == (speed.cpu_set_khz != 0));
    }
    fresh();
    Display d;
    gxb_clock_test_skew(120);
    CHECK(run_display(d, 600) == GXB_CLOCK_CORRECTED);
    double ppm = error_ppm(3600 * kSecond);
    CHECK(ppm > -100 && ppm < 100);
}

}  // namespace

int main() {
    fresh();
    test_units();
    test_exact();
    test_never_back();
    test_interrupts();
    test_threads();
    test_skew();
    test_small();
    test_refusals();
    test_start();
    return finish_tests("clock");
}

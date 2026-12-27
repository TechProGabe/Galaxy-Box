// What the tests put in place of the console: a disk in memory that is slow, fails and counts, threads and events of this computer,
// and the log, crash and watchdog calls that the reader makes.
#pragma once

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/pack.h"
#include "gxb/watchdog.h"

#define CHECK(ok, ...)                                                       \
    do {                                                                     \
        if (!(ok)) {                                                         \
            printf("%s:%d: failed: %s. ", __FILE__, __LINE__, #ok);          \
            printf(__VA_ARGS__);                                             \
            printf("\nlog:\n%s", sim::log.c_str());                          \
            fflush(stdout);                                                  \
            _exit(1);                                                        \
        }                                                                    \
    } while (0)

using Bytes = std::vector<uint8_t>;

namespace sim {

// --- the disk ---
struct Part {
    Bytes data;
    bool there = true, opens = true;
    uint64_t written = 1000;
};
inline std::vector<Part> parts;
struct Bad {  // reads that touch these bytes of a part fail, `times` times; -1 is always
    uint32_t part, from, to;
    int times;
};
inline std::vector<Bad> bad;
inline double seek_us, us_per_mb;  // 0: no waiting
inline uint32_t needs_align;       // the disk refuses memory that isn't on this boundary
inline bool blind_cache, cache_clean;  // what the disk writes is hidden by old contents, unless the cache was written back before
inline std::atomic<uint32_t> reads;
inline std::atomic<int> reading, open_files;
inline uint32_t next_at, next_part;

// --- memory ---
inline std::atomic<uint32_t> memory, peak;
inline uint32_t memory_limit = 820 * 1024;  // `files` in port/ledger.toml
inline std::vector<std::pair<uint8_t*, uint32_t>> blocks;

// --- the rest ---
inline std::string log, mark;
inline std::mutex log_mutex;
inline uint32_t room_kb = 100000, progress;

inline void add_log(const char* format, va_list args) {
    char line[1024];
    vsnprintf(line, sizeof line, format, args);
    std::lock_guard<std::mutex> hold(log_mutex);
    log += line;
    log += '\n';
}

inline void reset() {
    bad.clear();
    seek_us = us_per_mb = 0;
    needs_align = 32;
    blind_cache = cache_clean = false;
    reads = progress = 0;
    peak = 0;
    memory_limit = 820 * 1024;
    log.clear();
    mark.clear();
    room_kb = 100000;
}

unsigned long long slow, late;  // each look at the clock comes `slow` ns later than it would

}  // namespace sim

unsigned long long gxb_time_ns() {
    return (sim::late += sim::slow) + static_cast<unsigned long long>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

extern "C" {
void gxb_log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    sim::add_log(format, args);
    va_end(args);
}
void gxb_log_fact(const char* format, ...) {
    va_list args;
    va_start(args, format);
    sim::add_log(format, args);
    va_end(args);
}
void gxb_fatal(const char* format, ...) {
    va_list args;
    va_start(args, format);
    printf("FATAL ");
    vprintf(format, args);
    printf("\n");
    fflush(stdout);
    _exit(42);
}
void gxb_crash_guard(void (*fn)(void*), void* arg, const char*) { fn(arg); }
void gxb_watchdog_progress(void) { ++sim::progress; }
void gxb_watchdog_loading(int) {}
void gxb_mem_cpu_wrote(const void*, uint32_t) {}

uint32_t gxb_mem_budget(const char*) { return sim::memory_limit; }
uint32_t gxb_mem_used(const char*) { return sim::memory; }
void* gxb_mem_take_pages(const char* id, const char*, uint32_t bytes, int) {
    uint32_t whole = (bytes + 4095) & ~4095u;
    CHECK(!strcmp(id, "files") && sim::memory + whole <= sim::memory_limit, "%u bytes over the budget", whole);
    void* block = nullptr;
    CHECK(posix_memalign(&block, 4096, bytes) == 0, "no memory");
    memset(block, 0xCD, bytes);
    sim::blocks.push_back({static_cast<uint8_t*>(block), bytes});
    sim::memory += whole;
    if (sim::memory > sim::peak) sim::peak = sim::memory.load();
    return block;
}
void gxb_mem_give(void* block) {
    if (!block) return;
    for (size_t i = 0; i < sim::blocks.size(); ++i) {
        if (sim::blocks[i].first != block) continue;
        sim::memory -= (sim::blocks[i].second + 4095) & ~4095u;
        sim::blocks.erase(sim::blocks.begin() + static_cast<long>(i));
        free(block);
        return;
    }
    CHECK(false, "a block that was never taken");
}
}

namespace gxb::pack {

struct Os {
    using File = uint32_t;
    struct Event {
        std::mutex mutex;
        std::condition_variable changed;
        bool on = false;
    };
    static inline std::mutex queue;
    static inline std::thread worker;

    static int open(uint32_t part, File& file, uint32_t& size, uint64_t& written) {
        if (part >= sim::parts.size() || !sim::parts[part].there) return 1;
        if (!sim::parts[part].opens) return 2;
        file = part;
        size = static_cast<uint32_t>(sim::parts[part].data.size());
        written = sim::parts[part].written;
        ++sim::open_files;
        return 0;
    }
    static void close(File) { --sim::open_files; }

    static bool read(File file, uint32_t at, void* to, uint32_t bytes) {
        CHECK(++sim::reading == 1, "two reads at a time");
        CHECK(at % 2048 == 0 && bytes % 2048 == 0 && bytes && reinterpret_cast<uintptr_t>(to) % 32 == 0, "at %u, %u bytes", at, bytes);
        CHECK(bytes <= 128 * 1024, "%u bytes", bytes);
        ++sim::reads;
        double us = sim::us_per_mb * bytes / 1e6 + (file == sim::next_part && at == sim::next_at ? 0 : sim::seek_us);
        if (us > 0) std::this_thread::sleep_for(std::chrono::nanoseconds(static_cast<int64_t>(us * 1000)));
        const Bytes& data = sim::parts[file].data;
        bool good = static_cast<uint64_t>(at) + bytes <= data.size();
        for (sim::Bad& b : sim::bad) {
            if (b.part != file || at >= b.to || at + bytes <= b.from || b.times == 0) continue;
            if (b.times > 0) --b.times;
            good = false;
        }
        good &= reinterpret_cast<uintptr_t>(to) % (sim::needs_align ? sim::needs_align : 32) == 0;
        // A failed read may have written something already.
        if (good && sim::blind_cache && !sim::cache_clean) {}
        else if (good) memcpy(to, data.data() + at, bytes);
        else memset(to, 0xEE, bytes / 2);
        sim::next_part = file;
        sim::next_at = at + bytes;
        sim::cache_clean = false;
        --sim::reading;
        return good;
    }

    static void fence() {}
    static void write_back() { sim::cache_clean = true; }

    static void lock() { queue.lock(); }
    static void unlock() { queue.unlock(); }
    static void init(Event& event) { event.on = false; }
    static void set(Event& event) {
        std::lock_guard<std::mutex> hold(event.mutex);
        event.on = true;
        event.changed.notify_one();
    }
    static void wait(Event& event) {
        std::unique_lock<std::mutex> hold(event.mutex);
        event.changed.wait(hold, [&] { return event.on; });
        event.on = false;
    }
    static bool start(void (*body)(void*)) {
        worker = std::thread(body, nullptr);
        return true;
    }
    static void join() { worker.join(); }
    static void pause(uint32_t ms) { std::this_thread::sleep_for(std::chrono::microseconds(ms)); }  // a thousandth

    static bool mark(char (&mark)[40], bool write) {
        if (write) sim::mark.assign(mark, sizeof mark);
        else if (sim::mark.size() == sizeof mark) memcpy(mark, sim::mark.data(), sizeof mark);
        return sim::mark.size() == sizeof mark;
    }
    static void unmark() { sim::mark.clear(); }
    static unsigned room_kb() { return sim::room_kb; }
};

}  // namespace gxb::pack

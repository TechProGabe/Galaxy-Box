// SPDX-License-Identifier: GPL-3.0-only
//
// What script.cpp can't compare with the Wii's code: time. Alarms, sleeping, the calendar, interrupts from threads the game
// doesn't know, priority inheritance step by step. The clock starts shortly before its low half wraps.
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <thread>
#include <unistd.h>
#include <vector>

#include <revolution/os/OSAlarm.h>
#include <revolution/os/OSInterrupt.h>
#include <revolution/os/OSMessage.h>
#include <revolution/os/OSMutex.h>
#include <revolution/os/OSThread.h>

#include "gxb/clock.h"
#include "sdk/os/interrupt.h"

extern "C" {
void gxb_os_host_force(int on);
void OSInitCond(OSCond*);
void OSWaitCond(OSCond*, OSMutex*);
void OSSignalCond(OSCond*);
BOOL OSTryLockMutex(OSMutex*);
void wii_calendar(OSTime, OSCalendarTime*);  // from Petari's OSTime.c

void gxb_mem_note(const char*, const char*, uint32_t) {}
void gxb_crash_guard(void (*fn)(void*), void* arg, const char*) { fn(arg); }
void gxb_fatal(const char* format, ...) {
    va_list args;
    va_start(args, format);
    fputs("fatal: ", stderr);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    _exit(3);
}

unsigned long long gxb_time_ns(void) {
    // The low half wraps every 2^32 ticks, about 70.7 seconds. This is 0.3 seconds before the 100th time.
    static const auto start = std::chrono::steady_clock::now();
    const unsigned long long base = gxb_os_ticks_to_ns(100ull << 32) - 300000000ull;
    return base + static_cast<unsigned long long>((std::chrono::steady_clock::now() - start) / std::chrono::nanoseconds(1));
}
}

namespace {

int failed;
#define CHECK(ok) ((ok) ? void() : (++failed, printf("FAIL line %d: %s\n", __LINE__, #ok), void()))

constexpr s64 kMs = 60750;
s64 system_now() { return __OSGetSystemTime(); }

// A thread for one test.
struct Worker {
    OSThread thread{};
    void* (*fn)(void*);
    Worker(int priority, void* (*run)(void*), void* arg, u16 attr = 0) : fn(run) {
        OSCreateThread(&thread, run, arg, nullptr, 0x4000, priority, attr);
    }
    void go() { OSResumeThread(&thread); }
    void* join() {
        void* value = nullptr;
        CHECK(OSJoinThread(&thread, &value));
        return value;
    }
};

// --- alarms ------------------------------------------------------------------------------------------------------------

struct Fired {
    int id;
    s64 at;
    s64 next;  // when a periodic alarm fires again
};
std::vector<Fired> fired;
OSThread* main_thread;

struct Alarm : OSAlarm {
    int id;
    s64 due;
};

void on_alarm(OSAlarm* alarm, OSContext* context) {
    CHECK(!OSDisableInterrupts());  // already off
    CHECK(context != nullptr);
    fired.push_back({static_cast<Alarm*>(alarm)->id, system_now(), alarm->fire});
}

void one_shots() {
    static Alarm alarms[40];
    fired.clear();
    unsigned random = 12345;
    BOOL on = OSDisableInterrupts();
    s64 now = system_now();
    for (int i = 0; i < 40; ++i) {
        random = random * 1103515245 + 12345;
        s64 in = (random >> 16) % 600;  // up to 0.6 s, over the wrap
        OSCreateAlarm(&alarms[i]);
        alarms[i].id = i;
        alarms[i].due = now + in * kMs;
        OSSetAlarm(&alarms[i], in * kMs, on_alarm);
    }
    for (int i = 0; i < 40; i += 4) OSCancelAlarm(&alarms[i]);
    OSRestoreInterrupts(on);
    OSTick before = OSGetTick();
    OSSleepTicks(700 * kMs);
    CHECK((now >> 32) + 1 == (system_now() >> 32));  // it did wrap
    CHECK(static_cast<unsigned>(OSGetTick() - before) >= 700u * kMs);
    CHECK(fired.size() == 30);
    s64 last = 0;
    for (const Fired& one : fired) {
        CHECK(one.id % 4 != 0);
        CHECK(alarms[one.id].due >= last);
        CHECK(one.at >= alarms[one.id].due);
        last = alarms[one.id].due;
    }
}

void periodic() {
    static Alarm alarm;
    fired.clear();
    OSCreateAlarm(&alarm);
    alarm.id = 1;
    s64 start = system_now() + 3 * kMs;
    OSSetPeriodicAlarm(&alarm, OSGetTime() + 3 * kMs, 5 * kMs, on_alarm);
    OSSleepTicks(203 * kMs);
    OSCancelAlarm(&alarm);
    size_t count = fired.size();
    CHECK(count >= 5 && count <= 42);  // 41, fewer on a busy computer: late ones are skipped
    // Not by the time a handler runs: it can be late by more than a beat. The alarm says which beat it waits for.
    s64 due = start;
    CHECK(alarm.start >= start);
    for (const Fired& one : fired) {
        CHECK(one.at >= due);                               // not early
        CHECK(one.next > due);                              // each beat once
        CHECK((one.next - alarm.start) % (5 * kMs) == 0);   // and on the beat
        due = one.next;
    }
    OSSleepTicks(20 * kMs);
    CHECK(fired.size() == count);
    OSCancelAlarm(&alarm);  // twice does nothing

    // A start in the past doesn't make up for what was missed.
    fired.clear();
    OSSetPeriodicAlarm(&alarm, OSGetTime() - 1000 * kMs, 300 * kMs, on_alarm);
    OSSleepTicks(20 * kMs);
    CHECK(fired.size() <= 1);
    OSCancelAlarm(&alarm);
}

// A handler wakes a more important thread. It runs once the handler is done and before the interrupted one goes on.
OSThreadQueue wake_queue;
std::atomic<int> order;
int seen_in_handler, seen_in_thread;

void* wait_once(void*) {
    OSSleepThread(&wake_queue);
    seen_in_thread = ++order;
    return nullptr;
}

void wake_handler(OSAlarm*, OSContext*) {
    CHECK(OSGetCurrentThread() == main_thread);
    OSWakeupThread(&wake_queue);
    seen_in_handler = ++order;
}

void preempts() {
    order = 0;
    OSInitThreadQueue(&wake_queue);
    Worker worker(3, wait_once, nullptr);
    worker.go();
    OSAlarm alarm;
    OSCreateAlarm(&alarm);
    OSSetAlarm(&alarm, 2 * kMs, wake_handler);
    while (order.load() < 2) OSGetTick();
    CHECK(seen_in_handler == 1 && seen_in_thread == 2);
    worker.join();
}

int sleep_order[3];
void* sleeper(void* arg) {
    long ms = reinterpret_cast<long>(arg);
    s64 start = system_now();
    OSSleepTicks(ms * kMs);
    CHECK(system_now() - start >= ms * kMs);
    sleep_order[order++] = static_cast<int>(ms);
    return nullptr;
}

void sleeps() {
    order = 0;
    Worker a(10, sleeper, reinterpret_cast<void*>(60l)), b(12, sleeper, reinterpret_cast<void*>(5l)),
        c(20, sleeper, reinterpret_cast<void*>(30l));
    a.go(), b.go(), c.go();
    a.join(), b.join(), c.join();
    CHECK(sleep_order[0] == 5 && sleep_order[1] == 30 && sleep_order[2] == 60);
    OSSleepTicks(0);
    OSSleepTicks(-5);
}

// --- mutexes -----------------------------------------------------------------------------------------------------------

OSMutex first, second;
std::vector<int> taken;

void* takes_second_then_first(void*) {
    OSLockMutex(&second);
    OSLockMutex(&first);
    taken.push_back(20);
    OSUnlockMutex(&first);
    OSUnlockMutex(&second);
    return nullptr;
}
void* takes_second(void* arg) {
    OSLockMutex(&second);
    taken.push_back(static_cast<int>(reinterpret_cast<long>(arg)));
    OSUnlockMutex(&second);
    return nullptr;
}

void inheritance() {
    OSInitMutex(&first);
    OSInitMutex(&second);
    taken.clear();
    OSLockMutex(&first);
    OSLockMutex(&first);
    Worker middle(12, takes_second_then_first, nullptr), low(14, takes_second, reinterpret_cast<void*>(14l)),
        high(4, takes_second, reinterpret_cast<void*>(4l)), same(4, takes_second, reinterpret_cast<void*>(5l));
    middle.go();
    CHECK(main_thread->priority == 12 && main_thread->base == 16);
    low.go();   // waits for `second`, less important than its owner
    CHECK(middle.thread.priority == 12);
    high.go();  // through `second` to its owner, and through `first` to this thread
    CHECK(middle.thread.priority == 4 && main_thread->priority == 4);
    same.go();
    OSUnlockMutex(&first);
    CHECK(main_thread->priority == 4 && taken.empty());  // still held once
    OSUnlockMutex(&first);
    CHECK(main_thread->priority == 16);
    CHECK((taken == std::vector<int>{20, 4, 5, 14}));
    middle.join(), low.join(), high.join(), same.join();
}

OSCond cond;
int stock;
void* consumer(void*) {
    OSLockMutex(&first);
    for (int i = 0; i < 50; ++i) {
        while (!stock) OSWaitCond(&cond, &first);
        --stock;
    }
    OSUnlockMutex(&first);
    return nullptr;
}
void conditions() {
    OSInitCond(&cond);
    Worker a(10, consumer, nullptr), b(18, consumer, nullptr);
    a.go(), b.go();
    for (int i = 0; i < 100; ++i) {
        OSLockMutex(&first);
        ++stock;
        OSSignalCond(&cond);
        OSUnlockMutex(&first);
        if (i % 3 == 0) OSYieldThread();
    }
    a.join(), b.join();
    CHECK(stock == 0);
}

// --- interrupts --------------------------------------------------------------------------------------------------------

OSMessageQueue inbox;
OSMessage inbox_room[8];
std::atomic<int> sent, line_runs;

void send_one(void*) {
    if (OSSendMessage(&inbox, reinterpret_cast<OSMessage>(1), OS_MESSAGE_NOBLOCK)) ++sent;
}
void* count_messages(void* arg) {
    OSThread* me = OSGetCurrentThread();
    for (long left = reinterpret_cast<long>(arg); left; --left) {
        OSReceiveMessage(&inbox, nullptr, OS_MESSAGE_BLOCK);
        CHECK(OSGetCurrentThread() == me);
    }
    return nullptr;
}

void foreign_threads() {
    OSInitMessageQueue(&inbox, inbox_room, 8);
    constexpr int kEach = 2000;
    sent = 0;
    Worker reader(6, count_messages, reinterpret_cast<void*>(3l * kEach));
    reader.go();
    std::vector<std::thread> others;
    for (int t = 0; t < 3; ++t) {
        others.emplace_back([t] {
            for (int i = 0; i < kEach;) {
                bool done;
                if (t == 0) {
                    int before = sent.load();
                    gxb_os_interrupt(send_one, nullptr);
                    done = sent.load() != before;
                } else {
                    done = OSSendMessage(&inbox, nullptr, OS_MESSAGE_NOBLOCK);  // one plain call is an interrupt too
                }
                if (done) ++i;
                else usleep(20);  // full: the reader needs the lock
            }
        });
    }
    OSMutex mutex;
    OSInitMutex(&mutex);
    // The game asks without a lock. Here thread sanitizer wants one.
    auto ended = [](OSThread* thread) {
        BOOL on = OSDisableInterrupts();
        BOOL is = OSIsThreadTerminated(thread);
        OSRestoreInterrupts(on);
        return is;
    };
    while (!ended(&reader.thread)) {
        OSLockMutex(&mutex);
        // Interrupted between any two instructions, even while it runs on next to the reader, a thread is always itself.
        CHECK(OSGetCurrentThread() == main_thread);
        OSUnlockMutex(&mutex);
        for (int i = 0; i < 20; ++i) CHECK(OSGetCurrentThread() == main_thread);
    }
    for (std::thread& other : others) other.join();
    reader.join();
}

void lines(int line) {
    line_runs = 0;
    gxb_os_line_raise(line);
    while (line_runs.load() == 0) OSGetTick();
    BOOL on = OSDisableInterrupts();
    int before = line_runs.load();
    for (int i = 0; i < 100; ++i) gxb_os_line_raise(line);
    usleep(2000);
    CHECK(line_runs.load() == before);  // not while interrupts are off
    OSRestoreInterrupts(on);
    while (line_runs.load() == before) OSGetTick();
    OSSleepTicks(2 * kMs);
    CHECK(line_runs.load() <= before + 2);
}

void* change_priority(void*) { return OSGetCurrentThread(); }
void* resumes_itself_then_waits(void* exits) {
    OSDisableScheduler();
    OSSuspendThread(OSGetCurrentThread());
    OSResumeThread(OSGetCurrentThread());
    OSEnableScheduler();
    if (!exits) OSSleepThread(&wake_queue);
    return nullptr;
}
void misc() {
    Worker worker(9, change_priority, nullptr);
    CHECK(OSIsThreadSuspended(&worker.thread) && !OSIsThreadTerminated(&worker.thread));
    worker.go();
    CHECK(OSIsThreadTerminated(&worker.thread) && worker.join() == &worker.thread);
    CHECK(!OSCreateThread(&worker.thread, change_priority, nullptr, nullptr, 0x4000, 32, 0));
    CHECK(!OSSetThreadPriority(main_thread, -1));
    CHECK(OSGetThreadPriority(main_thread) == 16);
    CHECK(OSDisableInterrupts() && !OSDisableInterrupts() && !OSRestoreInterrupts(FALSE) && !OSEnableInterrupts());
    CHECK(OSEnableInterrupts());
    OSInitThreadQueue(&wake_queue);
    for (long exits = 0; exits < 2; ++exits) {
        Worker odd(5, resumes_itself_then_waits, reinterpret_cast<void*>(exits));
        odd.go();
        CHECK(OSIsThreadTerminated(&odd.thread) == (exits == 1));
        OSYieldThread();
        CHECK((wake_queue.head == &odd.thread) == (exits == 0));
        OSWakeupThread(&wake_queue);
        odd.join();
    }
    for (int i = 0; i < 300; ++i) {  // slots and gates are used again
        Worker brief(i % 32, change_priority, nullptr, i % 2);
        if (i % 3 == 0) OSCancelThread(&brief.thread);
        else brief.go();
        if (i % 2 == 0) OSJoinThread(&brief.thread, nullptr);
        while (!OSIsThreadTerminated(&brief.thread)) OSSleepTicks(kMs / 10);
    }
}

// --- calendar ----------------------------------------------------------------------------------------------------------

void calendar() {
    auto same = [](OSTime ticks) {
        OSCalendarTime ours, wii;
        memset(&ours, 0, sizeof ours);
        memset(&wii, 0, sizeof wii);
        OSTicksToCalendarTime(ticks, &ours);
        wii_calendar(ticks, &wii);
        if (memcmp(&ours, &wii, sizeof ours)) {
            ++failed;
            printf("FAIL calendar at %lld\n", static_cast<long long>(ticks));
        }
    };
    const s64 day = 86400ll * 60750000;
    for (int i = -800; i < 40000; ++i) {
        same(i * day);
        same(i * day - 1);
        same(i * day + (i * 7919ll) % day + i);
    }
    unsigned long long random = 1;
    for (int i = 0; i < 200000; ++i) {
        random = random * 6364136223846793005ull + 1442695040888963407ull;
        same(static_cast<s64>(random >> 8) % (36500 * day));
    }
    OSCalendarTime date;
    OSTicksToCalendarTime(0, &date);
    CHECK(date.year == 2000 && date.mon == 0 && date.mday == 1 && date.wday == 6 && date.yday == 0);
    time_t now = time(nullptr);
    tm local = *localtime(&now);
    OSTicksToCalendarTime(OSGetTime(), &date);
    CHECK(date.year == local.tm_year + 1900 && date.mon == local.tm_mon && date.mday == local.tm_mday);
    CHECK(abs(date.hour * 3600 + date.min * 60 + date.sec - local.tm_hour * 3600 - local.tm_min * 60 - local.tm_sec) <= 2);
}

void waits_in_handler(OSAlarm*, OSContext*) { OSReceiveMessage(&inbox, nullptr, OS_MESSAGE_BLOCK); }

}  // namespace

int main(int argc, char** argv) {
    const char* mode = argc > 1 ? argv[1] : "normal";
    gxb_os_host_force(!strcmp(mode, "forced") ? 1 : !strcmp(mode, "loose") ? 2 : 0);
    int line = gxb_os_line_connect([](void*) { ++line_runs; }, nullptr);
    gxb_os_init();
    main_thread = OSGetCurrentThread();
    if (argc > 2) {  // must end in a named stop
        OSInitMessageQueue(&inbox, inbox_room, 8);
        OSAlarm alarm;
        OSCreateAlarm(&alarm);
        OSSetAlarm(&alarm, 0, waits_in_handler);
        for (;;) OSSleepTicks(kMs);
    }
    one_shots();  // first: the clock is about to wrap
    periodic();
    preempts();
    sleeps();
    inheritance();
    conditions();
    foreign_threads();
    lines(line);
    misc();
    calendar();
    printf("%s: %s\n", mode, failed ? "FAILED" : "ok");
    fflush(stdout);
    _exit(failed != 0);
}

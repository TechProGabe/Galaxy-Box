// SPDX-License-Identifier: GPL-3.0-only
//
// Alarms, sleeping for a time, and the thread that plays the Wii's interrupts (S04).
//
// Handlers run on the interrupt thread, which no game thread can hold up. While one runs, interrupts are off: no game
// thread runs, OSGetCurrentThread() is the one that was interrupted, and what the handler wakes starts when it returns.
#include "gxb/clock.h"
#include "sdk/os/sched.h"

namespace gxb::os {
namespace {

using namespace kernel;

struct {
    OSAlarm *head, *tail;
} alarms;  // the next one first

struct Line {
    void (*fn)(void*);
    void* arg;
};
constexpr int kLines = 8;
Line lines[kLines];
int line_count;
unsigned raised;  // a bit for each line

Gate gate;
bool gate_ready;
constexpr s64 kNever = 0x7FFFFFFFFFFFFFFFll;
s64 looks_at = kNever;  // when the interrupt thread will look next by itself

s64 now() { return static_cast<s64>(gxb_os_ticks()); }

void insert(OSAlarm* alarm, s64 fire, OSAlarmHandler handler) {
    alarm->handler = handler;
    alarm->fire = fire;
    OSAlarm* next = alarms.head;
    while (next && next->fire <= fire) next = next->next;
    OSAlarm* prev = next ? next->prev : alarms.tail;
    alarm->next = next;
    alarm->prev = prev;
    (next ? next->prev : alarms.tail) = alarm;
    (prev ? prev->next : alarms.head) = alarm;
    if (fire < looks_at) {
        looks_at = fire;
        gate_open(gate);
    }
}

void take_out(OSAlarm* alarm) {
    (alarm->next ? alarm->next->prev : alarms.tail) = alarm->prev;
    (alarm->prev ? alarm->prev->next : alarms.head) = alarm->next;
    alarm->handler = nullptr;
}

// The first moment after now on the grid of start and period. Late alarms skip beats instead of catching up.
s64 next_beat(const OSAlarm* alarm) {
    s64 time = now();
    if (alarm->start >= time) return alarm->start;
    return alarm->start + alarm->period * ((time - alarm->start) / alarm->period + 1);
}

void run_lines() {
    unsigned bits = __atomic_exchange_n(&raised, 0u, __ATOMIC_SEQ_CST);
    for (int i = 0; bits; ++i, bits >>= 1) {
        if (!(bits & 1)) continue;
        begin_interrupt();
        lines[i].fn(lines[i].arg);
        end_interrupt();
    }
}

// Runs the first alarm if it is due. Otherwise says when it will be.
bool run_alarm(s64* fire) {
    begin_interrupt();
    OSAlarm* alarm = alarms.head;
    *fire = looks_at = alarm ? alarm->fire : kNever;
    if (!alarm || alarm->fire > now()) {
        forget_interrupt();
        return false;
    }
    OSAlarmHandler handler = alarm->handler;
    take_out(alarm);
    if (alarm->period > 0) insert(alarm, next_beat(alarm), handler);
    static OSContext nobody;
    OSThread* thread = current_thread();
    handler(alarm, thread ? &thread->context : &nobody);
    end_interrupt();
    return true;
}

void wake_sleeper(OSAlarm* alarm, OSContext*) { OSResumeThread(static_cast<OSThread*>(alarm->userData)); }

}  // namespace

void interrupt_start() {
    gate_init(gate);
    put(&gate_ready, true);
}

void interrupt_loop() {
    for (;;) {
        s64 fire;
        do run_lines();
        while (run_alarm(&fire));
        s64 left = fire - now();
        if (fire == kNever) {
            gate_wait(gate);
        } else if (left > 0) {
            gate_wait_for(gate, gxb_os_ticks_to_ns(static_cast<u64>(left)));
        }
    }
}

}  // namespace gxb::os

using namespace gxb::os;

extern "C" {

int gxb_os_line_connect(void (*fn)(void*), void* arg) {
    if (line_count == kLines) gxb_fatal("more than %d interrupt lines", kLines);
    lines[line_count].fn = fn;
    lines[line_count].arg = arg;
    return line_count++;
}

GXB_INTEGER_ONLY void gxb_os_line_raise(int line) {
    __atomic_fetch_or(&raised, 1u << line, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&gate_ready, __ATOMIC_SEQ_CST)) kernel::gate_open(gate);  // the thread looks when it starts
}

void OSCreateAlarm(OSAlarm* alarm) {
    alarm->handler = nullptr;
    alarm->tag = 0;
}

void OSSetAlarmTag(OSAlarm* alarm, u32 tag) { alarm->tag = tag; }
void OSSetAlarmUserData(OSAlarm* alarm, void* data) { alarm->userData = data; }
void* OSGetAlarmUserData(const OSAlarm* alarm) { return alarm->userData; }

void OSSetAlarm(OSAlarm* alarm, OSTime ticks, OSAlarmHandler handler) {
    Masked off;
    if (alarm->handler) take_out(alarm);
    alarm->period = 0;
    insert(alarm, now() + ticks, handler);
}

void OSSetPeriodicAlarm(OSAlarm* alarm, OSTime start, OSTime period, OSAlarmHandler handler) {
    Masked off;
    if (alarm->handler) take_out(alarm);
    alarm->period = period;
    alarm->start = __OSTimeToSystemTime(start);
    insert(alarm, period > 0 ? next_beat(alarm) : 0, handler);
}

void OSCancelAlarm(OSAlarm* alarm) {
    Masked off;
    if (alarm->handler) take_out(alarm);
}

void OSSleepTicks(OSTime ticks) {
    Masked off;
    OSAlarm alarm;
    OSCreateAlarm(&alarm);
    alarm.userData = current_thread();
    OSSetAlarm(&alarm, ticks, wake_sleeper);
    OSSuspendThread(current_thread());
    OSCancelAlarm(&alarm);  // someone else may have resumed the thread
}

}  // extern "C"

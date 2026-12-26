// SPDX-License-Identifier: GPL-3.0-only
//
// kernel.h on the Xbox. Files in src/sdk/ don't see RXDK's headers, so the few functions needed are declared here as in
// xboxkrnl/api/ke.h and winbase.h of RXDK-SDK 0a46d407.
//
// Priorities: a game thread that may run has 8, the kernel's normal one, and so has every one at its gate. One that was
// interrupted has 7 until it is its turn again. The kernel always runs the highest, so it can't run next to the thread that
// took its place; but if that one waits inside the kernel for a lock the interrupted one holds, it gets the CPU, lets go,
// and nobody is stuck. (Suspending it instead would deadlock there.) The interrupt thread has 14, under S01's watchdog.
#ifndef GXB_HOST
#include "sdk/os/kernel.h"

#define STDCALL __attribute__((stdcall))
extern "C" {
void STDCALL KeInitializeEvent(void* event, int type, unsigned char state);
long STDCALL KeSetEvent(void* event, long boost, unsigned char wait);
long STDCALL KeWaitForSingleObject(void* object, int reason, char mode, unsigned char alertable, long long* timeout);
long STDCALL KeSetBasePriorityThread(void* thread, long increment);
unsigned long STDCALL KeSetDisableBoostThread(void* thread, unsigned long disable);
void STDCALL KeQuerySystemTime(long long* time);
void* STDCALL CreateThread(void* security, unsigned long stack, unsigned long(STDCALL* start)(void*), void* arg,
                           unsigned long flags, unsigned long* id);
int STDCALL CloseHandle(void* handle);
void STDCALL ExitThread(unsigned long code) __attribute__((noreturn));
int STDCALL FileTimeToLocalFileTime(const unsigned long* utc, unsigned long* local);
}

namespace gxb::os::kernel {
namespace {

enum { kSynchronizationEvent = 1, kUserRequest = 6, kKernelMode = 0 };
constexpr long kHeldBack = -1, kInterrupts = 6;  // from the title's normal priority, 8

struct Start {
    void (*entry)(void*);
    void* arg;
};

}  // namespace

void gate_init(Gate& gate) { KeInitializeEvent(&gate, kSynchronizationEvent, 0); }
void gate_open(Gate& gate) { KeSetEvent(&gate, 0, 0); }
void gate_wait(Gate& gate) { KeWaitForSingleObject(&gate, kUserRequest, kKernelMode, 0, nullptr); }

void gate_wait_for(Gate& gate, u64_t ns) {
    // At most a second at once: the kernel's timer doesn't know about corrections to our clock.
    if (ns > 1000000000u) ns = 1000000000u;
    long long timeout = -static_cast<long long>(static_cast<unsigned>(ns) / 100 + 1);  // negative: from now on, in 100 ns
    KeWaitForSingleObject(&gate, kUserRequest, kKernelMode, 0, &timeout);
}

bool thread_start(void (*entry)(void*), void* arg, unsigned stack_bytes) {
    static Start start;  // one at a time: the caller has interrupts off and waits here until the thread has read it
    static Gate seen;
    static bool ready;
    start.entry = entry;
    start.arg = arg;
    if (!ready) gate_init(seen);
    ready = true;
    unsigned long id;
    auto run = [](void*) STDCALL -> unsigned long {
        Start mine = start;
        gate_open(seen);
        mine.entry(mine.arg);
        return 0;
    };
    // CreateThread, not the kernel's own call: Direct3D and file functions need what XAPI sets up for a thread.
    void* thread = CreateThread(nullptr, stack_bytes, run, nullptr, 0, &id);  // GXB_NOT_A_POOL: the caller names the line
    if (!thread) return false;
    CloseHandle(thread);
    gate_wait(seen);
    return true;
}

void thread_prepare(bool interrupts) {
    KeSetDisableBoostThread(self(), 1);
    if (interrupts) KeSetBasePriorityThread(self(), kInterrupts);
}

void thread_end() { ExitThread(0); }

bool can_stop() { return true; }
void thread_stop(KernelThread thread) { KeSetBasePriorityThread(thread, kHeldBack); }
void thread_continue(KernelThread thread) { KeSetBasePriorityThread(thread, 0); }

void stack_limits(char** low, char** high) {
    // The first fields of the thread's information block: exception list, stack base, stack limit.
    __asm__("movl %%fs:4, %0" : "=r"(*high));
    __asm__("movl %%fs:8, %0" : "=r"(*low));
}

u64_t local_time_ns() {
    long long utc, local;
    KeQuerySystemTime(&utc);
    if (!FileTimeToLocalFileTime(reinterpret_cast<unsigned long*>(&utc), reinterpret_cast<unsigned long*>(&local))) local = utc;
    const long long k2000 = 125911584000000000ll;  // 1 January 2000 in 100 ns since 1601
    return local > k2000 ? static_cast<u64_t>(local - k2000) * 100 : 0;
}

}  // namespace gxb::os::kernel
#endif

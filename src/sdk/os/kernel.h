// SPDX-License-Identifier: GPL-3.0-only
//
// The thin layer under the game's threads: what they need from the Xbox's kernel, and from Linux or macOS in tests.
// kernel_xbox.cpp and kernel_posix.cpp. No other headers: it stands next to Petari's as well as real ones.
#pragma once

#include "gxb/crash.h"

namespace gxb::os {

typedef unsigned long long u64_t;  // Petari has a u64 of its own

typedef void* KernelThread;  // an identity, never null. On the Xbox it is the KTHREAD

// Opens for one thread, then closes again. Opening an open gate changes nothing on the Xbox; elsewhere it may let one more
// through, so whoever waits looks again at what it waits for.
struct alignas(8) Gate {
#ifdef GXB_HOST
    int token;
    void* handle;
    unsigned char space[48];
#else
    unsigned char space[16];
#endif
};

namespace kernel {

#ifdef GXB_HOST
KernelThread self();
#ifdef GXB_OS_SHAKE
void seam();  // for tests: now and then the CPU goes to another thread right here, before a shared word is read or written
#else
inline void seam() {}
#endif
inline bool take(KernelThread* word, KernelThread me) {
    seam();
    KernelThread none = nullptr;
    return __atomic_compare_exchange_n(word, &none, me, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
template <class T> inline void put(T* word, T value) { seam(); __atomic_store_n(word, value, __ATOMIC_SEQ_CST); }
template <class T> inline T get(const T* word) { seam(); return __atomic_load_n(word, __ATOMIC_SEQ_CST); }
inline void add(int* word, int by) { seam(); __atomic_fetch_add(word, by, __ATOMIC_SEQ_CST); }
#else
// One CPU: an instruction can't be interrupted halfway, so none of these needs the slow bus lock. Interrupts see every
// store in program order; volatile keeps the compiler from changing that.
inline KernelThread self() {
    KernelThread thread;
    __asm__("movl %%fs:0x28, %0" : "=r"(thread));  // KPCR.PrcbData.CurrentThread, what KeGetCurrentThread reads
    return thread;
}
inline bool take(KernelThread* word, KernelThread me) {
    KernelThread before = nullptr;
    __asm__ volatile("cmpxchgl %2, %1" : "+a"(before), "+m"(*word) : "r"(me) : "memory", "cc");
    return before == nullptr;
}
template <class T> inline void put(T* word, T value) {
    __asm__ volatile("" : : : "memory");
    *const_cast<volatile T*>(word) = value;
    __asm__ volatile("" : : : "memory");
}
template <class T> inline T get(const T* word) { return *const_cast<const volatile T*>(word); }
inline void add(int* word, int by) { __asm__ volatile("addl %1, %0" : "+m"(*word) : "ri"(by) : "memory", "cc"); }
#endif

void gate_init(Gate& gate);
void gate_open(Gate& gate);
void gate_wait(Gate& gate);
void gate_wait_for(Gate& gate, u64_t ns);  // may come back early

// Starts entry(arg) on a stack of its own. False when there is no memory for it.
bool thread_start(void (*entry)(void*), void* arg, unsigned stack_bytes);
void thread_prepare(bool interrupts);      // first thing on every thread: the CPU's modes, and its place in the kernel
[[noreturn]] void thread_end();

// Takes the CPU from a thread in the middle of its work, and gives it back. False from can_stop(): this system can't, so
// the scheduler has to wait for the thread's next OS call.
bool can_stop();
void thread_stop(KernelThread thread);
void thread_continue(KernelThread thread);

void stack_limits(char** low, char** high);  // of the calling thread
u64_t local_time_ns();                       // the console's clock with its time zone, since 1 January 2000

}  // namespace kernel
}  // namespace gxb::os

// SPDX-License-Identifier: GPL-3.0-only
//
// kernel.h on Linux and macOS, for tests and the host build.
//
// These systems run threads on several CPUs at once and don't promise that a less important one stands still, so there are
// three ways to take the CPU away:
//   normal   it isn't taken; the scheduler waits for the thread's next OS call. Works with thread sanitizer
//   forced   a signal holds the thread wherever it is, like the Xbox. gxb_os_host_force(1), tests only: a thread held
//            inside malloc keeps malloc's lock
//   loose    it is only told: it runs on, next to the thread that took its place, until its next OS call. That is the worst
//            the Xbox can do, when the new thread waits inside the kernel. gxb_os_host_force(2)
//
// In the host build this file gets the game's flags and no Linux headers, so what it needs is declared by hand. Nothing
// here has a struct with 64-bit members.
#ifdef GXB_HOST
#include "sdk/os/kernel.h"

#ifdef __APPLE__
#include <mach/mach.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#else
extern "C" {
typedef unsigned long pthread_t;
pthread_t pthread_self();
int pthread_create(pthread_t*, const void* attributes, void* (*)(void*), void*);
int pthread_attr_init(void*);
int pthread_attr_setstacksize(void*, __SIZE_TYPE__);
int pthread_attr_setdetachstate(void*, int);
void pthread_exit(void*) __attribute__((noreturn));
int pthread_kill(pthread_t, int);
int sem_init(void*, int, unsigned);
int sem_post(void*);
int sem_wait(void*);
int sem_trywait(void*);
int usleep(unsigned);
void (*signal(int, void (*)(int)))(int);
long time(long*);
struct tm* localtime(const long*);
}
struct tm { int sec, min, hour, mday, mon, year, wday, yday, isdst; long gmtoff; const char* zone; };
#endif

namespace gxb::os::kernel {
namespace {

int forced;
constexpr int kLoose = 2;
#ifdef __APPLE__
constexpr int kHold = SIGUSR1;
#else
constexpr int kHold = 10;  // SIGUSR1
#endif

struct Held {
    KernelThread thread;
    Gate go, stands;
};
Held held[64];
__thread Held* mine;

#ifdef __APPLE__
semaphore_t port(Gate& gate) { return static_cast<semaphore_t>(reinterpret_cast<__UINTPTR_TYPE__>(gate.handle)); }
#endif

void hold(int) {
    if (!mine) return;
    gate_open(mine->stands);
    gate_wait(mine->go);
}

struct Start {
    void (*entry)(void*);
    void* arg;
};

}  // namespace

#ifdef GXB_OS_SHAKE
void seam() {
    static __thread unsigned random;
    if (!random) random = static_cast<unsigned>(reinterpret_cast<__UINTPTR_TYPE__>(&random) >> 4) | 1;
    random ^= random << 13, random ^= random >> 17, random ^= random << 5;
    if (random % 16 == 0) usleep(random >> 8 & 63);
}
#endif

KernelThread self() { return reinterpret_cast<KernelThread>(pthread_self()); }

// `token` tells thread sanitizer what a semaphore means: everything before opening happened before passing.
void gate_init(Gate& gate) {
#ifdef __APPLE__
    semaphore_t created;
    semaphore_create(mach_task_self(), &created, SYNC_POLICY_FIFO, 0);
    gate.handle = reinterpret_cast<void*>(static_cast<__UINTPTR_TYPE__>(created));
#else
    sem_init(gate.space, 0, 0);
#endif
    __atomic_store_n(&gate.token, 0, __ATOMIC_SEQ_CST);
}

void gate_open(Gate& gate) {
    __atomic_fetch_add(&gate.token, 1, __ATOMIC_SEQ_CST);
#ifdef __APPLE__
    semaphore_signal(port(gate));
#else
    sem_post(gate.space);
#endif
}

void gate_wait(Gate& gate) {
#ifdef __APPLE__
    while (semaphore_wait(port(gate)) != KERN_SUCCESS) {}
#else
    while (sem_wait(gate.space)) {}
#endif
    __atomic_fetch_add(&gate.token, 0, __ATOMIC_SEQ_CST);
}

void gate_wait_for(Gate& gate, u64_t ns) {
#ifdef __APPLE__
    if (ns > 1000000000u) ns = 1000000000u;
    mach_timespec_t time = {static_cast<unsigned>(ns / 1000000000u), static_cast<int>(ns % 1000000000u)};
    semaphore_timedwait(port(gate), time);
#else
    // sem_timedwait needs a struct whose shape depends on the C library's build. Steps of a tenth of a millisecond do.
    for (u64_t waited = 0; waited < ns && waited < 1000000000u; waited += 100000) {
        if (!sem_trywait(gate.space)) break;
        u64_t left = ns - waited;
        usleep(left < 100000 ? static_cast<unsigned>(left / 1000) + 1 : 100);
    }
#endif
    __atomic_fetch_add(&gate.token, 0, __ATOMIC_SEQ_CST);
}

bool thread_start(void (*entry)(void*), void* arg, unsigned stack_bytes) {
    static Start start;  // as on the Xbox
    static Gate seen;
    static bool ready;
    start.entry = entry;
    start.arg = arg;
    if (!ready) gate_init(seen);
    ready = true;
    auto run = [](void*) -> void* {
        Start my_start = start;
        gate_open(seen);
        my_start.entry(my_start.arg);
        return nullptr;
    };
    alignas(8) unsigned char attributes[128];
    pthread_t thread;
#ifdef __APPLE__
    auto* attr = reinterpret_cast<pthread_attr_t*>(attributes);
    pthread_attr_init(attr);
    pthread_attr_setdetachstate(attr, PTHREAD_CREATE_DETACHED);
#else
    void* attr = attributes;
    pthread_attr_init(attr);
    pthread_attr_setdetachstate(attr, 1);
#endif
    // Sanitizers and 64-bit code need more than the console.
    pthread_attr_setstacksize(attr, stack_bytes < 512 * 1024 ? 512 * 1024 : stack_bytes);
#ifdef __APPLE__
    int failed = pthread_create(&thread, attr, run, nullptr);
#else
    int failed = pthread_create(&thread, attributes, run, nullptr);
#endif
    if (failed) return false;
    gate_wait(seen);
    return true;
}

void thread_prepare(bool) {
    if (__atomic_load_n(&forced, __ATOMIC_SEQ_CST) != 1) return;
    for (Held& entry : held) {
        if (!take(&entry.thread, self())) continue;
        gate_init(entry.go);
        gate_init(entry.stands);
        mine = &entry;
        return;
    }
    gxb_fatal("more than 64 threads in the test");
}

void thread_end() {
    if (mine) {
        Held* entry = mine;
        mine = nullptr;
        put(&entry->thread, static_cast<KernelThread>(nullptr));
    }
    pthread_exit(nullptr);
}

bool can_stop() { return __atomic_load_n(&forced, __ATOMIC_SEQ_CST) != 0; }

void thread_stop(KernelThread thread) {
    if (forced == kLoose) return;
    for (Held& entry : held) {
        if (get(&entry.thread) != thread) continue;
        pthread_kill(reinterpret_cast<pthread_t>(thread), kHold);
        gate_wait(entry.stands);
        return;
    }
    gxb_fatal("thread_stop: an unknown thread");
}

void thread_continue(KernelThread thread) {
    if (forced == kLoose) return;
    for (Held& entry : held) {
        if (get(&entry.thread) == thread) return gate_open(entry.go);
    }
}

void stack_limits(char** low, char** high) { *low = *high = nullptr; }

u64_t local_time_ns() {
    long now = static_cast<long>(time(nullptr));
#ifdef __APPLE__
    long offset = localtime(&now)->tm_gmtoff;
#else
    long offset = localtime(&now)->gmtoff;
#endif
    return static_cast<u64_t>(static_cast<long long>(now) + offset - 946684800) * 1000000000u;
}

}  // namespace gxb::os::kernel

extern "C" void gxb_os_host_force(int on) {
    signal(gxb::os::kernel::kHold, gxb::os::kernel::hold);
    __atomic_store_n(&gxb::os::kernel::forced, on, __ATOMIC_SEQ_CST);
}
#endif

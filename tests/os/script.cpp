// SPDX-License-Identifier: GPL-3.0-only
//
// Ten threads doing random things with threads, mutexes and queues, and random interrupts between them. Built twice: with
// our src/sdk/os/ (ours.cpp) and with the Wii's own scheduler (wii.cpp). What a thread does next depends only on the seed
// and on how many steps were taken before, so both write the same file exactly if they always choose the same thread.
#include "script.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <revolution/os/OSInterrupt.h>
#include <revolution/os/OSMessage.h>
#include <revolution/os/OSMutex.h>
#include <revolution/os/OSThread.h>

extern "C" BOOL OSTryLockMutex(OSMutex*);

namespace {

constexpr int kThreads = 10, kMutexes = 4, kQueues = 3, kSleepers = 2;

OSThread made[kThreads];
OSThread* threads[kThreads];
OSMutex mutexes[kMutexes];
OSMessageQueue queues[kQueues];
OSMessage room[kQueues][4];
OSThreadQueue sleepers[kSleepers];
bool leaving[kThreads];
bool interrupted[kThreads];  // between two steps, where an interrupt may have stopped it
int held[kThreads][16], depth[kThreads];
unsigned long long seed;
long step, steps;
long shared;  // written between steps without a lock, for thread sanitizer: two threads at once would show
FILE* out;

struct Random {
    unsigned long long state;
    explicit Random(long at) : state(seed * 0x9E3779B97F4A7C15ull + static_cast<unsigned long long>(at) * 0xD1B54A32D192ED03ull) {}
    int operator()(int below) {
        state += 0x9E3779B97F4A7C15ull;
        unsigned long long z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return static_cast<int>((z ^ (z >> 31)) % static_cast<unsigned>(below));
    }
};

int index_of(const OSThread* thread) {
    for (int i = 0; i < kThreads; ++i) {
        if (threads[i] == thread) return i;
    }
    return -1;
}

void write_state(char kind, long number) {
    fprintf(out, "%c %ld by %d:", kind, number, index_of(OSGetCurrentThread()));
    for (OSThread* thread : threads) {
        fprintf(out, " %d/%ld/%ld/%ld", thread->state, static_cast<long>(thread->suspend), static_cast<long>(thread->priority),
                static_cast<long>(thread->base));
    }
    for (OSMutex& mutex : mutexes) fprintf(out, " m%d*%ld", index_of(mutex.thread), static_cast<long>(mutex.count));
    for (OSMessageQueue& queue : queues) fprintf(out, " q%ld+%ld", static_cast<long>(queue.firstIndex), static_cast<long>(queue.usedCount));
    fputc('\n', out);
}

[[noreturn]] void finish() {
    fclose(out);
    _exit(0);
}

void unlock_last(int id) {
    if (depth[id]) OSUnlockMutex(&mutexes[held[id][--depth[id]]]);
}

void* worker(void* arg);

void create(int id, Random& random) {
    if (made[id].state != 0 || threads[id] != &made[id]) return;
    depth[id] = 0;
    interrupted[id] = leaving[id] = false;
    static unsigned long stacks[kThreads][64];  // the Wii's code marks both ends
    OSCreateThread(&made[id], worker, reinterpret_cast<void*>(static_cast<long>(id)), stacks[id] + 64, sizeof stacks[id],
                   random(32), static_cast<u16>(random(2)));
    if (random(4)) OSResumeThread(&made[id]);
}

// What both a thread and an interrupt may do.
long poke(Random& random, long number) {
    OSThread* other = threads[random(kThreads)];
    bool alive = other->state != 0 && other->state != OS_THREAD_STATE_MORIBUND;
    OSMessageQueue* queue = &queues[random(kQueues)];
    OSMessage message = nullptr;
    switch (random(7)) {
    case 0: OSWakeupThread(&sleepers[random(kSleepers)]); return 0;
    case 1: return alive ? OSResumeThread(other) : -1;
    case 2: return alive ? OSSuspendThread(other) : -1;
    case 3: return alive ? OSSetThreadPriority(other, random(32)) : -1;
    case 4: return OSSendMessage(queue, reinterpret_cast<OSMessage>(number), OS_MESSAGE_NOBLOCK);
    case 5: return OSJamMessage(queue, reinterpret_cast<OSMessage>(-number), OS_MESSAGE_NOBLOCK);
    default: return OSReceiveMessage(queue, &message, OS_MESSAGE_NOBLOCK) ? reinterpret_cast<long>(message) : 0;
    }
}

long act(int id, Random& random, long number) {
    int other = random(kThreads);
    int above = depth[id] ? held[id][0] : -1;  // a fixed order of mutexes, or everything would stand still in the end
    for (int i = 0; i < depth[id]; ++i) above = held[id][i] > above ? held[id][i] : above;
    int mutex = random(kMutexes);
    OSMessageQueue* queue = &queues[random(kQueues)];
    OSMessage message = nullptr;
    OSThread* target = threads[other];
    switch (random(20)) {
    case 0: case 1: case 2:
        if (depth[id] == 16) return -1;
        if (mutex < above && mutexes[mutex].thread != threads[id]) return -1;
        OSLockMutex(&mutexes[mutex]);
        held[id][depth[id]++] = mutex;
        return mutex;
    case 3: case 4: case 5: unlock_last(id); return depth[id];
    case 6:
        if (depth[id] == 16 || !OSTryLockMutex(&mutexes[mutex])) return -1;
        held[id][depth[id]++] = mutex;
        return mutex;
    case 7: OSSleepThread(&sleepers[random(kSleepers)]); return 0;
    case 8: return OSSendMessage(queue, reinterpret_cast<OSMessage>(number), OS_MESSAGE_BLOCK);
    case 9: return OSJamMessage(queue, reinterpret_cast<OSMessage>(-number), OS_MESSAGE_BLOCK);
    case 10: case 11: OSReceiveMessage(queue, &message, OS_MESSAGE_BLOCK); return reinterpret_cast<long>(message);
    case 12: OSYieldThread(); return 0;
    case 13: create(other, random); return 0;
    case 14:
        if (id == 0 || random(4)) return -1;
        while (depth[id]) unlock_last(id);  // the Wii forgets who else waits if a thread ends with a mutex
        if (random(2)) OSExitThread(reinterpret_cast<void*>(number));
        leaving[id] = true;
        return 0;
    case 15: {
        if (other == 0 || other == id || interrupted[other] || random(3)) return -1;
        // The Wii frees one mutex after the other and may switch each time. If someone made the thread anew in between, the
        // rest would belong to nobody.
        bool several = depth[other] > 1;
        depth[other] = 0;
        if (several) OSDisableScheduler();
        OSCancelThread(target);
        if (several) {
            OSEnableScheduler();
            OSYieldThread();
        }
        return other;
    }
    case 16: {
        // Only upwards, so that two can't wait for each other, and not while others wait for a mutex.
        void* value = reinterpret_cast<void*>(7);
        if (other <= id || depth[id] || target->state == 0) return -1;
        BOOL joined = OSJoinThread(target, &value);
        return joined ? reinterpret_cast<long>(value) : -3;
    }
    case 17: if (other && !random(4) && target->state) OSDetachThread(target); return other;
    case 18: {
        OSDisableScheduler();
        for (int i = random(4); i >= 0; --i) poke(random, number + i);
        long before = OSEnableScheduler();
        // If it suspended and resumed itself it must switch now: waiting next would break the Wii's lists (test_os.cpp, misc).
        if (random(2) || threads[id]->state != OS_THREAD_STATE_RUNNING) OSYieldThread();
        return before;
    }
    default: return poke(random, number);
    }
}

void* worker(void* arg) {
    int id = static_cast<int>(reinterpret_cast<long>(arg));
    for (;;) {
        BOOL on = OSDisableInterrupts();
        interrupted[id] = false;
        if (step >= steps) finish();
        long number = ++step;
        Random random(number);
        write_state('S', number);
        long result = act(id, random, number);
        fprintf(out, "= %d %ld\n", id, result);
        if (OSGetCurrentThread() != threads[id]) {
            fprintf(out, "wrong thread\n");
            finish();
        }
        bool interrupt = random(3) == 0;
        interrupted[id] = interrupt;
        OSRestoreInterrupts(on);
        if (leaving[id]) return reinterpret_cast<void*>(number);
        shared += id;
        if (interrupt) script_interrupt(number);
    }
}

}  // namespace

void script_in_interrupt(long number) {
    Random random(-number);
    write_state('I', number);
    for (int i = random(3); i >= 0; --i) fprintf(out, "i %ld\n", poke(random, number));
}

void script_idle(long) {
    static long last, times;
    times = step == last ? times + 1 : 0;
    last = step;
    if (times > 20) {
        fprintf(out, "stuck\n");
        finish();
    }
    write_state('Z', step);
    for (OSThread* thread : threads) {
        if (thread->state == 0 || thread->state == OS_THREAD_STATE_MORIBUND) continue;
        while (OSIsThreadSuspended(thread)) OSResumeThread(thread);
    }
    for (OSThreadQueue& queue : sleepers) OSWakeupThread(&queue);
    for (OSMessageQueue& queue : queues) {
        if (queue.queueSend.head) OSReceiveMessage(&queue, nullptr, OS_MESSAGE_NOBLOCK);
        else if (queue.queueReceive.head) OSSendMessage(&queue, nullptr, OS_MESSAGE_NOBLOCK);
    }
}

bool script_ready() {
    for (OSThread* thread : threads) {
        if (thread->state == OS_THREAD_STATE_READY && !OSIsThreadSuspended(thread)) return true;
    }
    return false;
}

int script_main(int argc, char** argv) {
    if (argc < 4) return 2;
    seed = strtoull(argv[1], nullptr, 10);
    steps = atol(argv[2]);
    out = fopen(argv[3], "w");
    if (!out) return 2;
    threads[0] = OSGetCurrentThread();
    for (int i = 1; i < kThreads; ++i) threads[i] = &made[i];
    for (OSMutex& mutex : mutexes) OSInitMutex(&mutex);
    for (OSThreadQueue& queue : sleepers) OSInitThreadQueue(&queue);
    const int sizes[kQueues] = {1, 2, 4};
    for (int i = 0; i < kQueues; ++i) OSInitMessageQueue(&queues[i], room[i], sizes[i]);
    worker(nullptr);
    return 1;
}

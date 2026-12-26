// SPDX-License-Identifier: GPL-3.0-only
//
// A made-up Wii processor for Petari's OSThread.c, OSMutex.c and OSMessage.c: contexts are threads that run one at a
// time, and interrupts come when the script says so.
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>

#include <condition_variable>
#include <mutex>

#include "revolution/os.h"
#include "script.h"

namespace {

struct Machine {
    std::mutex mutex;
    std::condition_variable changed;
    bool go = false;
    void* (*start)(void*) = nullptr;
    OSContext* context = nullptr;

    void wake() {
        std::lock_guard<std::mutex> lock(mutex);
        go = true;
        changed.notify_one();
    }
    void wait() {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [this] { return go; });
        go = false;
    }
};

thread_local Machine* me;
BOOL on = TRUE;
OSContext* context;

void* body(void* arg) {
    me = static_cast<Machine*>(arg);
    me->wait();
    on = TRUE;
    OSExitThread(me->start(reinterpret_cast<void*>(me->context->gpr[3])));
    return nullptr;
}

void interrupt(void (*fn)(long), long arg) {
    BOOL before = OSDisableInterrupts();
    OSContext mine, *interrupted = context;
    OSDisableScheduler();
    OSSetCurrentContext(&mine);
    fn(arg);
    OSSetCurrentContext(interrupted);
    OSEnableScheduler();
    __OSReschedule();
    on = before;
}

}  // namespace

extern "C" {

OSErrorHandler __OSErrorTable[17];
u32 __OSFpscrEnableBits;
u8 _stack_addr[4096], _stack_end[4096];

BOOL OSDisableInterrupts(void) { BOOL before = on; on = FALSE; return before; }
BOOL OSRestoreInterrupts(BOOL level) { BOOL before = on; on = level; return before; }
BOOL OSEnableInterrupts(void) {
    BOOL before = on;
    on = TRUE;
    if (!OSGetCurrentThread()) {  // the scheduler's idle loop
        do interrupt(script_idle, 0);
        while (!script_ready());
    }
    return before;
}

u32 wii_cntlzw(u32 bits) { return static_cast<unsigned>(bits) ? __builtin_clz(static_cast<unsigned>(bits)) : 32; }
u32 OSGetStackPointer(void) { return 0; }
void OSClearContext(OSContext* cleared) { cleared->mode = cleared->state = 0; }
void OSSetCurrentContext(OSContext* now) { context = now; }
OSContext* OSGetCurrentContext(void) { return context; }
u32 OSSaveContext(OSContext*) { return 0; }

void OSInitContext(OSContext* made, u32 start, u32) {
    Machine* machine = new Machine;
    machine->start = reinterpret_cast<void* (*)(void*)>(start);
    machine->context = made;
    made->srr0 = reinterpret_cast<u32>(machine);
    OSClearContext(made);
    pthread_t thread;
    if (pthread_create(&thread, nullptr, body, machine)) abort();
    pthread_detach(thread);
}

// Where the Wii would jump, the other thread goes on and this one stands still until somebody loads its context.
void OSLoadContext(OSContext* next) {
    Machine *machine = reinterpret_cast<Machine*>(next->srr0), *mine = me;
    if (machine == mine) return;
    machine->wake();
    mine->wait();
}

void OSCreateAlarm(OSAlarm*) { abort(); }
void OSSetAlarm(OSAlarm*, OSTime, OSAlarmHandler) { abort(); }
void OSCancelAlarm(OSAlarm*) { abort(); }
void OSSetAlarmTag(OSAlarm*, u32) { abort(); }
void OSSetAlarmUserData(OSAlarm*, void*) { abort(); }
void* OSGetAlarmUserData(const OSAlarm*) { abort(); }

}  // extern "C"

void script_interrupt(long number) { interrupt(script_in_interrupt, number); }

int main(int argc, char** argv) {
    me = new Machine;
    __OSThreadInit();
    OSGetCurrentThread()->context.srr0 = reinterpret_cast<u32>(me);
    return script_main(argc, argv);
}

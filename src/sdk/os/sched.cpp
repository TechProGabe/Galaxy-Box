// SPDX-License-Identifier: GPL-3.0-only
//
// The Wii's thread scheduler on top of kernel threads (S04). Why it is built this way: docs/threads.md.
//
// Every game thread has a kernel thread, and all of them but one stand at their gate. Who runs is decided here, by the
// Wii's rules, never by the kernel. The lock that stands for "interrupts off" travels with the CPU: a thread that gives up
// the CPU hands it to the next one, which is why nothing can come in between.
#include "sdk/os/sched.h"

#ifdef __i386__
#define GXB_SETJMP __builtin_setjmp
#define GXB_LONGJMP __builtin_longjmp
typedef void* JumpBuffer[5];
#else
#include <setjmp.h>
#define GXB_SETJMP _setjmp
#define GXB_LONGJMP _longjmp
typedef jmp_buf JumpBuffer;
#endif

#include "gxb/clock.h"
#include "gxb/mem.h"

namespace gxb::os {
namespace {

using namespace kernel;

enum { kReady = OS_THREAD_STATE_READY, kRunning = OS_THREAD_STATE_RUNNING, kWaiting = OS_THREAD_STATE_WAITING,
       kEnded = OS_THREAD_STATE_MORIBUND, kDetached = 1 };

constexpr unsigned kThreads = 16;  // the game makes 11, with the main one
constexpr unsigned kFill = 0x5AFEC0DE;
constexpr unsigned kMarker = 64;  // bytes at the bottom of a stack that belong to gxb_crash_guard

struct StackSize;
struct Slot {
    OSThread* thread;       // null when free
    KernelThread kernel;    // null until it has run
    Gate gate;              // closed whenever the slot is free, so it is set up only once
    bool gate_ready;
    void* (*start)(void*);
    void* param;
    JumpBuffer* way_out;    // back to the bottom of the thread's stack
    void* result;
    bool taken;             // the kernel thread may still need this slot after `thread` has gone
    bool stopped;           // interrupted in the middle of its work, so it isn't at its gate
    bool held_back;         // thread_stop() was called, thread_continue() not yet
    bool cancelled;
    const char* id;
    StackSize* size;
    unsigned stack_bytes;
    char* stack_low;
};

Slot slots[kThreads + 1];  // the last is the interrupt thread, which is never scheduled
Slot& interrupt_slot = slots[kThreads];

KernelThread holder;       // who has interrupts off
const KernelThread kOnItsWay = &holder;  // the lock was given to a thread that hasn't woken up yet
int waiters;               // for the lock
Gate lock_gate;

KernelThread running;      // the kernel thread of `current`. Null while idle, during a switch, and when a switch is due
OSThread* current;
OSThreadQueue ready[32];
unsigned ready_bits;       // bit 31 - priority
bool look;                 // something changed that could mean a switch
bool switch_due;           // an interrupt wanted one and couldn't take the CPU away
s32 scheduler_off;
bool started;
enum { kNone, kForeign, kInterrupt } interrupt;

// --- stacks ------------------------------------------------------------------------------------------------------------

struct StackSize {
    const char* id;
    int priority;
    unsigned wii_bytes, bytes;
    int counted, alive;  // threads the memory report knows of, and threads there are
};
// The game says priority and size, which is enough to know which thread it is. Table with what each does: docs/threads.md.
StackSize stack_sizes[] = {
    {"system.stack_panic", 0, 0x4000, GXB_POOL("system.stack_panic", 16 * 1024), 0, 0},
    {"system.stack_worker", 1, 0x10000, GXB_POOL("system.stack_worker", 64 * 1024), 0, 0},  // two of them
    {"system.stack_audio", 2, 0x8000, GXB_POOL("system.stack_audio", 32 * 1024), 0, 0},
    {"system.stack_aram", 3, 0xC000, GXB_POOL("system.stack_aram", 16 * 1024), 0, 0},
    {"system.stack_audio_files", 5, 0x8000, GXB_POOL("system.stack_audio_files", 16 * 1024), 0, 0},
    {"system.stack_unpack", 7, 0x4000, GXB_POOL("system.stack_unpack", 16 * 1024), 0, 0},
    {"system.stack_aram_stream", 8, 0x4000, GXB_POOL("system.stack_aram_stream", 16 * 1024), 0, 0},
    {"system.stack_files", 13, 0x8000, GXB_POOL("system.stack_files", 32 * 1024), 0, 0},  // two: the disc's files and the saves
    {"system.stack_draw_sync", 15, 0x8000, GXB_POOL("system.stack_draw_sync", 16 * 1024), 0, 0},
};
constexpr unsigned kInterruptStack = GXB_POOL("system.stack_interrupt", 16 * 1024);

void fill_stack(Slot& slot) {
    char *low, *high;
    stack_limits(&low, &high);
    if (!low) return;
    slot.stack_low = low;
    slot.stack_bytes = static_cast<unsigned>(high - low);
    // Up to a little below this function's own frame.
    volatile unsigned* end = reinterpret_cast<unsigned*>(static_cast<char*>(__builtin_frame_address(0)) - 512);
    for (volatile unsigned* at = reinterpret_cast<unsigned*>(low + kMarker); at < end; ++at) *at = kFill;
}

void set_float_mode() {
#if defined(__i386__) || defined(__x86_64__)
    gxb_float_mode_set();
#endif
}

// --- the lock ----------------------------------------------------------------------------------------------------------

void wait_for_lock(KernelThread me) {
    add(&waiters, 1);
    while (!take(&holder, me)) gate_wait(lock_gate);
    add(&waiters, -1);
}

void enter_only() {
    KernelThread me = self();
    if (!take(&holder, me)) wait_for_lock(me);
}

void open_lock() {
    put(&holder, static_cast<KernelThread>(nullptr));
    if (get(&waiters)) gate_open(lock_gate);
}

// --- choosing ----------------------------------------------------------------------------------------------------------

Slot* slot_of(const OSThread* thread) {
    u32 index = thread->context.srr0;  // the context belongs to the PowerPC, so its fields are free
    return index < kThreads && slots[index].thread == thread ? &slots[index] : nullptr;
}

Slot* slot_of(KernelThread kernel) {
    for (unsigned i = 0; i < kThreads; ++i) {
        if (get(&slots[i].kernel) == kernel) return &slots[i];
    }
    return nullptr;
}

int best_priority() { return ready_bits ? __builtin_clz(ready_bits) : 32; }

void make_ready(OSThread* thread) {
    thread->queue = &ready[thread->priority];
    push_back(thread->queue, thread, &OSThread::link);
    ready_bits |= 0x80000000u >> thread->priority;
    look = true;
}

void make_unready(OSThread* thread) {
    remove(thread->queue, thread, &OSThread::link);
    if (!thread->queue->head) ready_bits &= ~(0x80000000u >> thread->priority);
    thread->queue = nullptr;
}

// Suspended and resumed with the scheduler off, the running thread is in the ready list while it goes on. If it then waits or
// ends, it has to leave the list first. The Wii forgets that, and its lists break.
void leave_ready_list(OSThread* thread) {
    if (thread->state == kReady && thread->suspend <= 0) make_unready(thread);
}

// Gives CPU and lock to the best ready thread. The caller isn't running any more by the Wii's rules, and must wait at its
// gate, end, or be an interrupt.
void hand_over() {
    look = false;
    OSThread* next = ready_bits ? ready[best_priority()].head : nullptr;
    put(&current, next);
    put(&running, static_cast<KernelThread>(nullptr));
    if (!next) return open_lock();  // idle until an interrupt wakes someone
    make_unready(next);
    next->state = kRunning;
    Slot* slot = slot_of(next);
    bool stopped = slot->stopped, held_back = slot->held_back;
    slot->stopped = slot->held_back = false;
    if (stopped) put(&running, slot->kernel);
    if (held_back) thread_continue(slot->kernel);
    if (stopped) {
        open_lock();  // it was interrupted with interrupts on, so it goes on without the lock
    } else {
        put(&holder, kOnItsWay);
        gate_open(slot->gate);
    }
}

// Not inline: the compiler doesn't allow the jump in the function it goes to.
[[noreturn]] __attribute__((noinline)) void go_to_bottom(Slot* slot) { GXB_LONGJMP(*slot->way_out, 1); }

// Comes back with CPU and lock.
void wait_at_gate(Slot* slot) {
    gate_wait(slot->gate);
    if (slot->cancelled) go_to_bottom(slot);
    KernelThread me = slot->kernel;
    put(&holder, me);
    put(&running, me);
}

void switch_away() {
    Slot* slot = slot_of(current);
    hand_over();
    wait_at_gate(slot);
}

void select(bool yield) {
    if (interrupt || scheduler_off > 0) return;  // an interrupt looks when it ends
    if (current->state == kRunning) {
        if (!yield && best_priority() >= current->priority) return;
        current->state = kReady;
        make_ready(current);
    }
    switch_away();
}

// --- threads that call without being the running one -------------------------------------------------------------------

void adopt_main(KernelThread me) {
    static OSThread main_thread;
    gate_init(lock_gate);
    thread_prepare(false);
    for (OSThreadQueue& queue : ready) OSInitThreadQueue(&queue);
    Slot& slot = slots[0];
    gate_init(slot.gate);
    slot.taken = true;
    slot.thread = &main_thread;
    slot.id = "system.stack_main";
    put(&slot.kernel, me);
    fill_stack(slot);
    main_thread.state = kRunning;
    main_thread.attr = kDetached;
    main_thread.priority = main_thread.base = 16;
    main_thread.value = reinterpret_cast<void*>(-1);
    main_thread.context.srr0 = 0;
    put(&current, &main_thread);
    put(&running, me);
    put(&started, true);
    set_date_base();
    interrupt_slot.id = "system.stack_interrupt";
    auto entry = [](void*) {
        auto body = [](void*) {
            set_float_mode();
            thread_prepare(true);
            fill_stack(interrupt_slot);
            interrupt_loop();
        };
        gxb_crash_guard(body, nullptr, "interrupts");
        thread_end();
    };
    interrupt_start();
    gxb_mem_note(interrupt_slot.id, "interrupts", kInterruptStack);
    if (!thread_start(entry, nullptr, kInterruptStack)) gxb_fatal("no memory for the interrupt thread's stack");
}

// The lock is taken, but the caller isn't `running`. Sorts out why.
void settle(KernelThread me) {
    if (!started) return adopt_main(me);
    Slot* slot = slot_of(me);
    if (!slot) {  // a thread of ours or of a library, not of the game: its call counts as an interrupt
        interrupt = kForeign;
        return;
    }
    if (switch_due && slot->thread == current) {
        switch_due = false;
        put(&running, me);
        select(false);
        return;
    }
    // Stopped by an interrupt, and the CPU was free because the running thread waits for something in the kernel. It got
    // this far and no further: from here it stands at its gate like everyone else.
    slot->stopped = false;
    open_lock();
    wait_at_gate(slot);
}

// --- a thread's life ---------------------------------------------------------------------------------------------------

void end_thread(OSThread* thread) {
    if (thread->attr & kDetached) {
        thread->state = 0;
    } else {
        thread->state = kEnded;
    }
    drop_all_mutexes(thread);
    wake_all(&thread->queueJoin);
}

void free_slot(Slot* slot) {
    if (slot->size) --slot->size->alive;
    put(&slot->kernel, static_cast<KernelThread>(nullptr));
    put(&slot->taken, false);
}

void run_thread(void* arg) {
    Slot* slot = static_cast<Slot*>(arg);
    set_float_mode();
    put(&slot->kernel, self());
    thread_prepare(false);
    fill_stack(*slot);
    JumpBuffer way_out;
    slot->way_out = &way_out;
    if (!GXB_SETJMP(way_out)) {
        wait_at_gate(slot);
        open_lock();
        slot->result = slot->start(slot->param);
        enter();
    }
    if (slot->cancelled) {  // OSCancelThread did the rest
        enter_only();
        free_slot(slot);
        open_lock();
        return;
    }
    OSThread* thread = slot->thread;
    leave_ready_list(thread);
    if (!(thread->attr & kDetached)) thread->value = slot->result;
    // Whoever is woken here runs only after hand_over(), so nobody frees the OSThread too early.
    slot->thread = nullptr;
    ++scheduler_off;
    end_thread(thread);
    --scheduler_off;
    free_slot(slot);
    hand_over();
}

void thread_entry(void* arg) {
    Slot* slot = static_cast<Slot*>(arg);
    gxb_crash_guard(run_thread, slot, slot->id);
    thread_end();  // the slot may already belong to another thread
}

}  // namespace

// --- for the other files -----------------------------------------------------------------------------------------------

OSContext* interrupt_context;

bool enter() {
    KernelThread me = self();
    if (get(&holder) == me) return false;
    if (!take(&holder, me)) wait_for_lock(me);
    if (get(&running) != me) settle(me);
    return true;
}

void open() {
    if (interrupt == kForeign) return end_interrupt();
    open_lock();
}

bool interrupts_off() { return get(&holder) == self(); }
bool in_interrupt() { return interrupts_off() && interrupt; }

void begin_interrupt() {
    enter_only();
    interrupt = kInterrupt;
    interrupt_context = nullptr;
}

void end_interrupt() {
    interrupt = kNone;
    if (look && scheduler_off <= 0) {
        if (!current) {
            if (ready_bits) return hand_over();
        } else if (current->state != kRunning || best_priority() < current->priority) {
            if (!can_stop()) {
                switch_due = true;
                put(&running, static_cast<KernelThread>(nullptr));
            } else {
                if (current->state == kRunning) {
                    current->state = kReady;
                    make_ready(current);
                }
                Slot* slot = slot_of(current);
                slot->stopped = slot->held_back = true;
                thread_stop(slot->kernel);
                return hand_over();
            }
        }
    }
    open_lock();
}

void forget_interrupt() {
    interrupt = kNone;
    open_lock();
}

// A game thread is found by its own kernel thread, never by `current`: the CPU can be taken away between a look at `running`
// and one at `current`, and an interrupted thread may run on while another is current (docs/threads.md). It would get that one.
OSThread* current_thread() {
    KernelThread me = self();
    if (!get(&started)) Masked adopt;
    Slot* slot = slot_of(me);
    if (!slot) return get(&current);  // an interrupt: whoever it interrupted
    if (get(&running) != me) Masked wait_for_turn;  // it was interrupted and shouldn't be running
    return slot->thread;
}

void reschedule() {
    if (look) select(false);
}

OSPriority inherited_priority(const OSThread* thread) {
    OSPriority best = thread->base;
    for (const OSMutex* mutex = thread->queueMutex.head; mutex; mutex = mutex->link.next) {
        const OSThread* first = mutex->queue.head;
        if (first && first->priority < best) best = first->priority;
    }
    return best;
}

namespace {

// Returns the thread that has to be looked at next: the owner of the mutex this one waits for.
OSThread* set_priority(OSThread* thread, OSPriority priority) {
    switch (thread->state) {
    case kReady:
        make_unready(thread);
        thread->priority = priority;
        make_ready(thread);
        break;
    case kWaiting:
        remove(thread->queue, thread, &OSThread::link);
        thread->priority = priority;
        push_by_priority(thread->queue, thread);
        if (thread->mutex) return thread->mutex->thread;
        break;
    case kRunning:
        look = true;
        thread->priority = priority;
        break;
    }
    return nullptr;
}

}  // namespace

void update_priority(OSThread* thread) {
    while (thread && thread->suspend <= 0) {
        OSPriority priority = inherited_priority(thread);
        if (thread->priority == priority) return;
        thread = set_priority(thread, priority);
    }
}

void promote(OSThread* owner, OSPriority priority) {
    while (owner && owner->suspend <= 0 && owner->priority > priority) owner = set_priority(owner, priority);
}

void sleep_on(OSThreadQueue* queue) {
    if (interrupt) gxb_fatal("an interrupt or alarm tried to wait. Only OS calls that don't wait are allowed there");
    OSThread* thread = current;
    leave_ready_list(thread);
    thread->state = kWaiting;
    thread->queue = queue;
    push_by_priority(queue, thread);
    look = true;
    reschedule();
}

void wake_all(OSThreadQueue* queue) {
    while (OSThread* thread = queue->head) {
        remove(queue, thread, &OSThread::link);
        thread->state = kReady;
        if (thread->suspend <= 0) make_ready(thread);
    }
    reschedule();
}

}  // namespace gxb::os

using namespace gxb::os;

extern "C" {

void gxb_os_init(void) { Masked start; }

void gxb_os_interrupt(void (*fn)(void*), void* arg) {
    if (!get(&started)) gxb_fatal("gxb_os_interrupt before gxb_os_init");
    if (interrupts_off() && interrupt) return fn(arg);
    if (slot_of(self())) {  // one of the game's own threads: it stands in for the interrupt
        Masked lock;
        ++scheduler_off;
        fn(arg);
        --scheduler_off;
        reschedule();
        return;
    }
    begin_interrupt();
    fn(arg);
    end_interrupt();
}

int gxb_os_stack(unsigned index, const char** id, unsigned* size, unsigned* peak) {
    for (unsigned i = 0; i <= kThreads; ++i) {
        const Slot& slot = slots[i];
        if (!slot.stack_low || !(slot.thread || i == kThreads) || index--) continue;
        const unsigned* at = reinterpret_cast<const unsigned*>(slot.stack_low + kMarker);
        const unsigned* end = reinterpret_cast<const unsigned*>(slot.stack_low + slot.stack_bytes);
        while (at < end && *at == kFill) ++at;
        *id = slot.id;
        *size = slot.stack_bytes;
        *peak = static_cast<unsigned>(end - at) * sizeof *at;
        return 0;
    }
    return -1;
}

// --- the SDK's functions -----------------------------------------------------------------------------------------------

BOOL OSDisableInterrupts(void) { return enter(); }

BOOL OSRestoreInterrupts(BOOL level) {
    bool off = interrupts_off();
    if (level && off) {
        if (interrupt != kInterrupt) open();  // inside an interrupt they stay off: nothing may run between its steps
    } else if (!level && !off) {
        enter();
    }
    return !off;
}

BOOL OSEnableInterrupts(void) { return OSRestoreInterrupts(TRUE); }

s32 OSDisableScheduler(void) {
    Masked lock;
    return scheduler_off++;
}

s32 OSEnableScheduler(void) {
    Masked lock;
    return scheduler_off--;
}

void OSInitThreadQueue(OSThreadQueue* queue) { queue->head = queue->tail = nullptr; }
OSThread* OSGetCurrentThread(void) { return current_thread(); }
BOOL OSIsThreadSuspended(OSThread* thread) { return thread->suspend > 0; }
BOOL OSIsThreadTerminated(OSThread* thread) { return thread->state == kEnded || thread->state == 0; }
OSPriority OSGetThreadPriority(OSThread* thread) { return thread->base; }

void OSYieldThread(void) {
    Masked lock;
    select(true);
}

// `stack` isn't used: the kernel gives every thread its own, with an unmapped page below it. Patches keep the game from
// allocating one.
BOOL OSCreateThread(OSThread* thread, void* (*func)(void*), void* param, void* stack, u32 stackSize, OSPriority priority,
                    u16 attr) {
    if (priority < 0 || priority > 31) return FALSE;
    Masked lock;
    Slot* slot = nullptr;
    for (Slot& other : slots) {
        if (&other == &interrupt_slot) gxb_fatal("more than %u threads", kThreads);
        if (get(&other.taken)) continue;
        slot = &other;
        break;
    }
    thread->state = kReady;
    thread->attr = attr & kDetached;
    thread->suspend = 1;
    thread->priority = thread->base = priority;
    thread->value = reinterpret_cast<void*>(-1);
    thread->mutex = nullptr;
    thread->queue = nullptr;
    thread->queueMutex.head = thread->queueMutex.tail = nullptr;
    OSInitThreadQueue(&thread->queueJoin);
    thread->stackBase = static_cast<u8*>(stack);
    thread->stackEnd = nullptr;
    thread->error = 0;
    thread->specific[0] = thread->specific[1] = nullptr;
    thread->context.srr0 = static_cast<u32>(slot - slots);

    slot->id = "a thread that isn't in stack_sizes[]";
    slot->size = nullptr;
    slot->stack_bytes = static_cast<unsigned>(stackSize);
    for (StackSize& known : stack_sizes) {
        if (known.priority != priority || known.wii_bytes != stackSize) continue;
        slot->size = &known;
        slot->id = known.id;
        slot->stack_bytes = known.bytes;
        if (++known.alive > known.counted) {
            ++known.counted;
            gxb_mem_note(known.id, "stack", known.bytes);
        }
        break;
    }
#ifndef GXB_HOST
    if (!slot->size) gxb_fatal("a thread with priority %ld and %lu bytes of stack has no line in the ledger", priority, stackSize);
#endif
    slot->thread = thread;
    slot->start = func;
    slot->param = param;
    slot->stopped = slot->held_back = slot->cancelled = false;
    slot->stack_low = nullptr;
    if (!slot->gate_ready) gate_init(slot->gate);
    slot->gate_ready = true;
    put(&slot->taken, true);
    if (!thread_start(thread_entry, slot, slot->stack_bytes)) {
        gxb_fatal("no memory for %s: a stack of %u bytes", slot->id, slot->stack_bytes);
    }
    return TRUE;
}

void OSExitThread(void* value) {
    enter();
    if (interrupt) gxb_fatal("OSExitThread in an interrupt");
    Slot* slot = slot_of(current);
    if (!slot->way_out) gxb_fatal("the game's main thread ended");
    slot->result = value;
    go_to_bottom(slot);
}

void OSCancelThread(OSThread* thread) {
    Masked lock;
    if (thread == current && !interrupt) OSExitThread(reinterpret_cast<void*>(-1));
    Slot* slot = slot_of(thread);
    if (!slot || thread->state == 0 || thread->state == kEnded) return;
    // It would go on for a moment with memory the caller is about to free. The game only cancels threads that wait.
    if (slot->stopped || thread == current) gxb_fatal("OSCancelThread: %s is in the middle of its work", slot->id);
    if (thread->state == kWaiting) {
        remove(thread->queue, thread, &OSThread::link);
        thread->queue = nullptr;
        if (thread->suspend <= 0 && thread->mutex) update_priority(thread->mutex->thread);
    } else if (thread->suspend <= 0) {
        make_unready(thread);
    }
    slot->thread = nullptr;
    slot->cancelled = true;
    gate_open(slot->gate);  // its kernel thread leaves by itself
    end_thread(thread);
}

BOOL OSJoinThread(OSThread* thread, void** value) {
    Masked lock;
    if (!(thread->attr & kDetached) && thread->state != kEnded && !thread->queueJoin.head) sleep_on(&thread->queueJoin);
    if (static_cast<volatile OSThread*>(thread)->state != kEnded) return FALSE;
    if (value) *value = thread->value;
    thread->state = 0;
    return TRUE;
}

void OSDetachThread(OSThread* thread) {
    Masked lock;
    thread->attr |= kDetached;
    if (thread->state == kEnded) thread->state = 0;
    wake_all(&thread->queueJoin);
}

s32 OSResumeThread(OSThread* thread) {
    Masked lock;
    s32 before = thread->suspend;
    thread->suspend = before > 0 ? before - 1 : 0;
    if (before != 1) return before;
    if (thread->state == kReady) {
        thread->priority = inherited_priority(thread);
        make_ready(thread);
    } else if (thread->state == kWaiting) {
        remove(thread->queue, thread, &OSThread::link);
        thread->priority = inherited_priority(thread);
        push_by_priority(thread->queue, thread);
        if (thread->mutex) update_priority(thread->mutex->thread);
    }
    reschedule();
    return before;
}

s32 OSSuspendThread(OSThread* thread) {
    Masked lock;
    s32 before = thread->suspend++;
    if (before != 0) return before;
    if (thread->state == kRunning) {
        look = true;
        thread->state = kReady;
    } else if (thread->state == kReady) {
        make_unready(thread);
    } else if (thread->state == kWaiting) {  // last in line, and nobody inherits from it
        remove(thread->queue, thread, &OSThread::link);
        thread->priority = 32;
        push_back(thread->queue, thread, &OSThread::link);
        if (thread->mutex) update_priority(thread->mutex->thread);
    }
    reschedule();
    return before;
}

void OSSleepThread(OSThreadQueue* queue) {
    Masked lock;
    sleep_on(queue);
}

void OSWakeupThread(OSThreadQueue* queue) {
    Masked lock;
    wake_all(queue);
}

BOOL OSSetThreadPriority(OSThread* thread, OSPriority priority) {
    if (priority < 0 || priority > 31) return FALSE;
    Masked lock;
    if (thread->base != priority) {
        thread->base = priority;
        update_priority(thread);
        reschedule();
    }
    return TRUE;
}

}  // extern "C"

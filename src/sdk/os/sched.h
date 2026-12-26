// SPDX-License-Identifier: GPL-3.0-only
//
// Shared by the files in this folder. How it works: docs/threads.md.
#pragma once

#include <revolution/os/OSAlarm.h>
#include <revolution/os/OSInterrupt.h>
#include <revolution/os/OSMessage.h>
#include <revolution/os/OSMutex.h>
#include <revolution/os/OSThread.h>

#include "sdk/os/interrupt.h"
#include "sdk/os/kernel.h"

namespace gxb::os {

// "Interrupts off" is one lock for the whole program. enter() is true if this call took it, so nesting costs a compare.
// The scheduler's state may only be touched while holding it.
bool enter();
void open();
inline void leave(bool took) {
    if (took) open();
}

class Masked {
public:
    Masked() : took_(enter()) {}
    ~Masked() { leave(took_); }

private:
    Masked(const Masked&);
    bool took_;
};

OSThread* current_thread();          // also right outside the lock
bool interrupts_off();
bool in_interrupt();
extern OSContext* interrupt_context;  // what the running interrupt set, or null
void begin_interrupt();              // on a thread that isn't the game's
void end_interrupt();
void forget_interrupt();             // instead of end_interrupt() when there was nothing to do

void reschedule();                   // switches if something better became ready
void sleep_on(OSThreadQueue* queue);
void wake_all(OSThreadQueue* queue);
void promote(OSThread* owner, OSPriority priority);
void update_priority(OSThread* thread);
OSPriority inherited_priority(const OSThread* thread);
void drop_all_mutexes(OSThread* thread);

void interrupt_start();              // alarm.cpp
[[noreturn]] void interrupt_loop();
void set_date_base();                // time.cpp

// The Wii's lists: a head and a tail, with the links inside the members.
template <class Queue, class Item, class Link>
void push_back(Queue* queue, Item* item, Link Item::* link) {
    Item* last = queue->tail;
    (item->*link).prev = last;
    (item->*link).next = nullptr;
    (last ? (last->*link).next : queue->head) = item;
    queue->tail = item;
}

template <class Queue, class Item, class Link>
void remove(Queue* queue, Item* item, Link Item::* link) {
    Item *next = (item->*link).next, *prev = (item->*link).prev;
    (next ? (next->*link).prev : queue->tail) = prev;
    (prev ? (prev->*link).next : queue->head) = next;
}

// Behind everyone of the same priority. A lower number is more important.
inline void push_by_priority(OSThreadQueue* queue, OSThread* thread) {
    OSThread* next = queue->head;
    while (next && next->priority <= thread->priority) next = next->link.next;
    if (!next) return push_back(queue, thread, &OSThread::link);
    OSThread* prev = next->link.prev;
    thread->link.next = next;
    thread->link.prev = prev;
    next->link.prev = thread;
    (prev ? prev->link.next : queue->head) = thread;
}

}  // namespace gxb::os

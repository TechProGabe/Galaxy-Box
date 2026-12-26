// SPDX-License-Identifier: GPL-3.0-only
//
// Mutexes, condition variables and message queues (S04), on the sleep queues of sched.cpp.
//
// As on the Wii, waking means waking everyone who waits. The most important one runs first and takes what there is; the
// others find nothing and go back to sleep, in order of priority and then of arrival.
#include "sdk/os/sched.h"

namespace gxb::os {
namespace {

bool try_lock(OSMutex* mutex, OSThread* me) {
    if (mutex->thread == me) {
        ++mutex->count;
        return true;
    }
    if (mutex->thread) return false;
    mutex->thread = me;
    ++mutex->count;
    push_back(&me->queueMutex, mutex, &OSMutex::link);
    return true;
}

// Whoever holds a mutex is at least as important as the first one waiting for it, down the whole chain.
void lock(OSMutex* mutex) {
    OSThread* me = current_thread();
    while (!try_lock(mutex, me)) {
        me->mutex = mutex;
        promote(mutex->thread, me->priority);
        sleep_on(&mutex->queue);
        me->mutex = nullptr;
    }
}

void release(OSMutex* mutex, OSThread* owner) {
    remove(&owner->queueMutex, mutex, &OSMutex::link);
    mutex->thread = nullptr;
}

// Waits until there is room. False if the caller doesn't want to wait.
bool wait_for_room(OSMessageQueue* queue, s32 flags) {
    while (queue->usedCount >= queue->msgCount) {
        if (!(flags & OS_MESSAGE_BLOCK)) return false;
        sleep_on(&queue->queueSend);
    }
    return true;
}

}  // namespace

void drop_all_mutexes(OSThread* thread) {
    while (OSMutex* mutex = thread->queueMutex.head) {
        release(mutex, thread);
        mutex->count = 0;
        wake_all(&mutex->queue);
    }
}

}  // namespace gxb::os

using namespace gxb::os;

extern "C" {

void OSInitMutex(OSMutex* mutex) {
    OSInitThreadQueue(&mutex->queue);
    mutex->thread = nullptr;
    mutex->count = 0;
}

void OSLockMutex(OSMutex* mutex) {
    Masked off;
    if (in_interrupt()) gxb_fatal("an interrupt or alarm tried to lock a mutex");  // it would lock as whatever it interrupted
    lock(mutex);
}

BOOL OSTryLockMutex(OSMutex* mutex) {
    Masked off;
    return try_lock(mutex, current_thread());
}

void OSUnlockMutex(OSMutex* mutex) {
    Masked off;
    OSThread* me = current_thread();
    if (mutex->thread != me || --mutex->count != 0) return;
    release(mutex, me);
    if (me->priority < me->base) me->priority = inherited_priority(me);
    wake_all(&mutex->queue);
}

// The game uses no condition variables, and Petari's headers don't declare these.
void OSInitCond(OSCond* cond) { OSInitThreadQueue(&cond->queue); }

void OSWaitCond(OSCond* cond, OSMutex* mutex) {
    Masked off;
    OSThread* me = current_thread();
    if (mutex->thread != me) return;
    s32 count = mutex->count;
    mutex->count = 0;
    release(mutex, me);
    if (me->priority < me->base) me->priority = inherited_priority(me);
    OSDisableScheduler();  // from giving up the mutex to sleeping is one step
    wake_all(&mutex->queue);
    OSEnableScheduler();
    sleep_on(&cond->queue);
    lock(mutex);
    mutex->count = count;
}

void OSSignalCond(OSCond* cond) { OSWakeupThread(&cond->queue); }

void OSInitMessageQueue(OSMessageQueue* queue, OSMessage* messages, s32 count) {
    OSInitThreadQueue(&queue->queueSend);
    OSInitThreadQueue(&queue->queueReceive);
    queue->msgArray = messages;
    queue->msgCount = count;
    queue->firstIndex = queue->usedCount = 0;
}

BOOL OSSendMessage(OSMessageQueue* queue, OSMessage message, s32 flags) {
    Masked off;
    if (!wait_for_room(queue, flags)) return FALSE;
    queue->msgArray[(queue->firstIndex + queue->usedCount) % queue->msgCount] = message;
    ++queue->usedCount;
    wake_all(&queue->queueReceive);
    return TRUE;
}

BOOL OSJamMessage(OSMessageQueue* queue, OSMessage message, s32 flags) {
    Masked off;
    if (!wait_for_room(queue, flags)) return FALSE;
    queue->firstIndex = (queue->firstIndex + queue->msgCount - 1) % queue->msgCount;
    queue->msgArray[queue->firstIndex] = message;
    ++queue->usedCount;
    wake_all(&queue->queueReceive);
    return TRUE;
}

BOOL OSReceiveMessage(OSMessageQueue* queue, OSMessage* message, s32 flags) {
    Masked off;
    while (queue->usedCount == 0) {
        if (!(flags & OS_MESSAGE_BLOCK)) return FALSE;
        sleep_on(&queue->queueReceive);
    }
    if (message) *message = queue->msgArray[queue->firstIndex];
    queue->firstIndex = (queue->firstIndex + 1) % queue->msgCount;
    --queue->usedCount;
    wake_all(&queue->queueSend);
    return TRUE;
}

}  // extern "C"

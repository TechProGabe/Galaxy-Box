// SPDX-License-Identifier: GPL-3.0-or-later
//
// Threads in made-up time: only one runs, until it sleeps or waits, and then the clock goes on to the next that has something to do. So
// the result is the same each time, and a minute takes a moment. The CPU's time costs nothing unless a thread says so with sleep().
#pragma once

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace sim {

struct Event {
    bool set = false;
};
struct Task {
    std::condition_variable wake;
    std::thread thread;
    double until = 0;
    Event* event = nullptr;
    int priority = 0;  // lower goes first
    unsigned long long turn = 0;
    bool over = false;
};

inline std::mutex baton;
inline std::vector<std::unique_ptr<Task>> tasks;
inline Task* running;
inline double now;  // ms
inline unsigned long long turns;

inline Task* next() {
    Task* best = nullptr;
    double when = 1e300;
    for (auto& t : tasks) {
        if (t->over) continue;
        if (t->event && !t->event->set) continue;
        const double at = t->event ? now : std::max(now, t->until);
        if (at < when || (at == when && (t->priority < best->priority || (t->priority == best->priority && t->turn < best->turn)))) best = t.get(), when = at;
    }
    if (!best) printf("sim: everybody waits\n"), fflush(stdout), _exit(1);
    now = when;
    return best;
}

inline void give_way(std::unique_lock<std::mutex>& hold, Task* self) {
    self->turn = ++turns;
    running = next();
    if (running == self) return;
    running->wake.notify_one();
    self->wake.wait(hold, [&] { return running == self; });
}

inline thread_local std::unique_lock<std::mutex>* held;
inline thread_local Task* me;

inline void sleep(double ms) {
    me->until = now + ms;
    give_way(*held, me);
}
inline void sleep_until(double at) { sleep(at > now ? at - now : 0); }
inline void wait(Event& event) {
    if (!event.set) {
        me->event = &event;
        give_way(*held, me);
        me->event = nullptr;
    }
    event.set = false;
}
inline void set(Event& event) { event.set = true; }  // the other goes on when this one lets go

inline Task* spawn(int priority, std::function<void()> body) {
    tasks.push_back(std::make_unique<Task>());
    Task* const t = tasks.back().get();
    t->priority = priority, t->until = now, t->turn = ++turns;
    t->thread = std::thread([t, body] {
        std::unique_lock<std::mutex> hold(baton);
        t->wake.wait(hold, [&] { return running == t; });
        held = &hold, me = t;
        body();
        t->over = true;
        for (auto& other : tasks) {
            if (!other->over) {
                running = next();
                running->wake.notify_one();
                break;
            }
        }
    });
    return t;
}

// The calling thread takes part as well.
inline void run(std::function<void()> body) {
    std::unique_lock<std::mutex> hold(baton);
    tasks.push_back(std::make_unique<Task>());
    held = &hold, me = running = tasks.back().get();
    me->priority = 17;
    body();
}

}  // namespace sim

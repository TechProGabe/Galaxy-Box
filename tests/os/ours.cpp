// SPDX-License-Identifier: GPL-3.0-only
//
// Runs script.cpp on src/sdk/os/. Interrupts come from the interrupt thread or from a thread the scheduler doesn't know.
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <unistd.h>

#include <revolution/os/OSThread.h>

#include "script.h"
#include "sdk/os/interrupt.h"

extern "C" void gxb_os_host_force(int on);

namespace {

std::atomic<long> wanted, tickets, handled;
int line;

void on_line(void*) {
    script_in_interrupt(wanted.load());
    handled.store(tickets.load());
}

void idle(void*) {
    if (!OSGetCurrentThread()) script_idle(0);
}

}  // namespace

extern "C" {

unsigned long long gxb_time_ns(void) {
    return static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count());
}

void gxb_mem_note(const char*, const char*, uint32_t) {}
void gxb_crash_guard(void (*fn)(void*), void* arg, const char*) { fn(arg); }

void gxb_fatal(const char* format, ...) {
    va_list args;
    va_start(args, format);
    fputs("fatal: ", stderr);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    _exit(3);
}

}  // extern "C"

void script_interrupt(long number) {
    long ticket = ++tickets;
    wanted.store(number);
    gxb_os_line_raise(line);
    // No OS call, no library: the CPU has to be taken away here. Others may have had interrupts before this goes on.
    while (handled.load() < ticket) {}
}

int main(int argc, char** argv) {
    if (argc > 4 && !strcmp(argv[4], "forced")) gxb_os_host_force(1);
    if (argc > 4 && !strcmp(argv[4], "loose")) gxb_os_host_force(2);
    line = gxb_os_line_connect(on_line, nullptr);
    gxb_os_init();
    std::thread([] {
        for (;;) {
            if (!OSGetCurrentThread()) gxb_os_interrupt(idle, nullptr);
            usleep(20);
        }
    }).detach();
    return script_main(argc, argv);
}

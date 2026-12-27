// Between src/hw/log.cpp, crash.cpp and watchdog.cpp only. Nobody else includes this.
#pragma once

#include <stdint.h>
#include <string.h>

#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

#include "gxb/clock.h"
#include "gxb/crash_core.h"
#include "gxb/log_core.h"

namespace gxb::hw {

#define GXB_DATA_DIR "E:\\UDATA\\" GXB_TITLE_ID_TEXT

// --- log.cpp ---
// Writes the buffer to boot.log. `urgent`: whoever is writing may be dead or never get the CPU, so don't wait long for a turn.
void log_write(bool urgent);
bool log_behind();                              // lines are waiting
bool log_starved();                             // and the log's own thread hasn't had the CPU for seconds
bool log_on_e();                                // boot.log is on E:, where the black box may go too
uint32_t log_tail(char* out, uint32_t room);
uint32_t log_ms();                              // the time that lines show
// One line of a report: on the disk when this returns.
__attribute__((format(printf, 1, 2))) void say(const char* format, ...);
// Makes `name` in our folder: the facts, then the end of the log with the report in it.
void log_copy(const char* name);
bool write_at(HANDLE file, const void* data, uint32_t length, uint32_t at);
void sleep_ms(uint32_t ms);
// For the threads that write with the lowest priority: nobody gets the CPU before they are done. In the middle of a write they hold
// locks of the kernel's file system. A game thread that spins and never waits, as Direct3D's do for a chip that is stuck, would keep them
// from ever letting go, and then the watchdog could write nothing either. The waits for the disk itself give the CPU to the game as always.
class Undisturbed {
public:
    Undisturbed() : before_(KeSetBasePriorityThread(KeGetCurrentThread(), 7)) {}  // 15, the watchdog's: the highest there is
    ~Undisturbed() { KeSetBasePriorityThread(KeGetCurrentThread(), before_); }
    Undisturbed(const Undisturbed&) = delete;
    Undisturbed& operator=(const Undisturbed&) = delete;

private:
    LONG before_;
};

// --- crash.cpp ---
extern volatile LONG crashed;                   // 1 from the first crash on
void say_build();                               // what sym.py needs to find the right map
void say_memory();
void say_crash();
void say_threads();                             // for a hang
uint32_t crash_headline(char* out, uint32_t room);
void check_stacks();                            // logs a thread whose stack has been used up
void check_divisions();                         // logs the places where the game divided by 0
void stop_other_threads();
const char* thread_name(PKTHREAD thread);
void build_line(char* out, uint32_t room);      // what say_build() says
// Threads inside of gxb_crash_guard, by number. *thread is null for a free number. False: no more numbers
bool known_thread(uint32_t number, PKTHREAD* thread, const char** name);
bool return_address(uint32_t address);          // in the program's code, right after a call

// --- chip_error.cpp ---
bool check_chip();                              // logs what the graphics chip has refused since the last call. True: something new
bool chip_stopped();                            // it can't go on, and nothing will be drawn any more
void chip_reported();                           // that is on the disk, and the other threads stand
void say_chip();                                // for the reports

// --- watchdog.cpp ---
// From the crashed thread. False if there is no watchdog to do the report; the caller then does it itself. Also at a raised IRQL.
bool wake_watchdog();
void report_crash();

}  // namespace gxb::hw

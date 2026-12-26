// What happens when the program can't go on. Works from C and C++, with built-in types only. src/hw/crash.cpp.
//
// A crash report goes to boot.log and crash.log; tools/sym.py turns its addresses into names.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Runs fn(arg) so that a crash inside it is reported. **Every thread needs this around its whole body**, main included:
// RXDK's own top-level handler doesn't exist in its library, so without it a crash is a silent freeze.
// `name` shows in reports and must stay valid. The lowest 64 bytes of the thread's stack are filled to notice an overflow.
void gxb_crash_guard(void (*fn)(void*), void* arg, const char* name);

// "Running out is a crash with a name": stops the program with a report whose first line is this text.
__attribute__((noreturn, format(printf, 1, 2))) void gxb_fatal(const char* format, ...);

// Only in a build with -DGXB_CRASH_TEST=1. Crashes or hangs on purpose; the list is in docs/testing.md.
void gxb_crash_test(int kind);

#ifdef __cplusplus
}
#endif

// Shared by the two test programs: checks that count, and a log that keeps its text.
#pragma once

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>

#define GXB_DEBUG 1

inline int checks_failed, checks_done;
#define CHECK(test)                                                                             \
    do {                                                                                        \
        ++checks_done;                                                                          \
        if (!(test) && ++checks_failed <= 20) printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #test); \
    } while (0)

inline std::string log_text;
__attribute__((format(printf, 1, 2))) inline void log_line(const char* format, ...) {
    char line[512];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    log_text += line;
    log_text += '\n';
}

inline int finish_tests(const char* name) {
    if (checks_failed) printf("last log:\n%s", log_text.c_str());
    printf("%s: %d checks, %d failed\n", name, checks_done, checks_failed);
    return checks_failed ? 1 : 0;
}

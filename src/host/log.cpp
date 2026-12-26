#include "host/host.h"

#include <stdarg.h>

#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/log_core.h"
#include "gxb/watchdog.h"
#include "gxb_build_id.h"
#include "host/linux.h"

uint64_t gxb_time_ns() { return linux_time_ns(); }

namespace gxb::host {
namespace {

int log_file = -1;
uint64_t log_start;

// A line is written at once: a program that dies here loses nothing, and there are no frames to hold up.
void add(const char* format, va_list args) {
    char line[core::kLine];
    uint32_t used = core::make_line(line, static_cast<uint32_t>((gxb_time_ns() - log_start) / 1000000u), format, args);
    if (log_file >= 0) linux_write(log_file, line, used);
    line[used - 2] = '\n';
    linux_write(1, line, used - 1);
}

}  // namespace

void log_open() {
    log_start = gxb_time_ns();
    char path[1024], old[1024];
    const char* const folders[] = {"E:\\", "E:\\UDATA", ("E:\\UDATA\\" GXB_TITLE_ID_TEXT)};
    for (const char* folder : folders) {
        if (file_path(folder, path, sizeof path)) linux_make_folder(path);
    }
    if (file_path("E:\\UDATA\\" GXB_TITLE_ID_TEXT "\\boot.log", path, sizeof path) &&
        file_path("E:\\UDATA\\" GXB_TITLE_ID_TEXT "\\boot_prev.log", old, sizeof old)) {
        linux_rename(path, old);
        log_file = linux_open(path, 1);
    }
    log_line("Galaxy-Box %s, title %s", GXB_BUILD_ID, GXB_TITLE_ID_TEXT);
    int now[5];
    linux_local_date(now);
    log_line("host date %04d-%02d-%02d %02d:%02d", now[0], now[1], now[2], now[3], now[4]);
    if (log_file < 0) log_line("can't write boot.log below the root folder");
}

void log_line(const char* format, ...) {
    va_list args;
    va_start(args, format);
    add(format, args);
    va_end(args);
}

void quit(int code) {
    log_line("quit: %d", code);
    linux_exit(code);
}

}  // namespace gxb::host

// The shared interface. Linux shows a crash by itself, --asan with names, and whoever starts the program ends a hang, so
// there is no crash report, watchdog or black box here.
using namespace gxb::host;

extern "C" {

int gxb_log_open(void) {
    log_open();
    return log_file >= 0;
}
void gxb_log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    add(format, args);
    va_end(args);
}
void gxb_log_fact(const char* format, ...) {
    va_list args;
    va_start(args, format);
    add(format, args);
    va_end(args);
}
void gxb_log_start_writer(void) {}
void gxb_log_flush(void) {}
void gxb_log_once(unsigned char* seen, const char* text) {
    if (!__atomic_exchange_n(seen, 1, __ATOMIC_RELAXED)) gxb_log("%s", text);
}

void gxb_crash_guard(void (*fn)(void*), void* arg, const char*) { fn(arg); }
void gxb_fatal(const char* format, ...) {
    va_list args;
    va_start(args, format);
    add(format, args);
    va_end(args);
    quit(kFailed);
}

void gxb_watchdog_start(void) {}
void gxb_watchdog_frame(void) {}
void gxb_watchdog_progress(void) {}
void gxb_watchdog_loading(int) {}
void gxb_watchdog_reset_buttons(int (*)(void)) {}
void gxb_watchdog_triggers(int) {}
void gxb_watchdog_stop(void) {}

}

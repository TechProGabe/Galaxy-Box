#include "host/host.h"

#include <stdarg.h>
#include <stdio.h>

#include "gxb_build_id.h"
#include "host/linux.h"

uint64_t gxb_time_ns() { return linux_time_ns(); }

namespace gxb::host {
namespace {

int log_file = -1;
uint64_t log_start;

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
    char line[256];
    uint32_t ms = static_cast<uint32_t>((gxb_time_ns() - log_start) / 1000000u);
    int used = snprintf(line, sizeof line, "%6u.%03u ", ms / 1000, ms % 1000);
    va_list args;
    va_start(args, format);
    int text = vsnprintf(line + used, sizeof line - static_cast<unsigned>(used) - 2, format, args);
    va_end(args);
    int room = static_cast<int>(sizeof line) - used - 3;
    used += text < 0 ? 0 : text > room ? room : text;
    line[used] = '\n';
    linux_write(1, line, static_cast<uint32_t>(used) + 1);
    if (log_file < 0) return;
    line[used] = '\r';
    line[used + 1] = '\n';
    linux_write(log_file, line, static_cast<uint32_t>(used) + 2);
}

void quit(int code) {
    log_line("quit: %d", code);
    linux_exit(code);
}

}  // namespace gxb::host

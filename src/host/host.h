// What the host build offers in place of src/hw/: log, clock, files from a folder, and memory pools with the budgets of
// port/ledger.toml. When a card gives one of these a shared interface in include/gxb/ (S01 log, S02 clock, S03 memory,
// S05 files), the function here becomes the body of that one.
#pragma once

#include <stdint.h>

#include "gxb/clock.h"  // gxb_time_ns() is in log.cpp. Linux's clock needs no checking, so the boot functions aren't here

namespace gxb::host {

enum ExitCode : int {
    kOk = 0,
    kFailed = 1,
    kUsage = 2,
    kNoFile = 3,
    kOutOfMemory = 70,  // a pool or a stack is over its budget; the last log line names it
};

// --- log.cpp ---
// Lines look like the console's boot.log. They go to standard output, and to E:\UDATA\<title id>\boot.log below the root.
void log_open();
__attribute__((format(printf, 1, 2))) void log_line(const char* format, ...);
[[noreturn]] void quit(int code);

// --- files.cpp ---
// Xbox paths are looked up below one folder: D:\pack\a.bin is <root>/D/pack/a.bin. Capitals don't matter.
void files_open(const char* root);
bool file_path(const char* xbox_path, char* out, uint32_t out_size);  // false if it can't be below the root
int file_open(const char* xbox_path);                                 // -1 when there is no such file
uint32_t file_size(int file);
int32_t file_read(int file, void* to, uint32_t at, uint32_t bytes);   // bytes read, fewer at the end; -1 on an error
void file_close(int file);

// --- pools.cpp ---
// `id` is a line of port/ledger.toml. Going over its budget, or its parent's, logs which one and ends the program with
// kOutOfMemory. Blocks are filled with 0xCD, so reading memory nobody has set goes wrong the same way every time.
void* pool_take(const char* id, uint32_t bytes);  // 4 KB aligned and counted in whole 4 KB pages, as on the console
void pool_give(void* block);
uint32_t pool_used(const char* id);
uint32_t pool_budget(const char* id);

}  // namespace gxb::host

// The only way from the host build to Linux itself.
//
// Everything else here is compiled with the Xbox's data layout, where 64-bit numbers inside structs start at multiples
// of 8 and wchar_t has 16 bits. Linux's own structs (stat, timespec, dirent) then have the wrong shape. So linux.cpp alone
// is built with Linux's layout, and only plain numbers, strings and bytes cross this line: no structs with 64-bit
// members, no pointers to 64-bit numbers.
#pragma once

#include <stdint.h>

extern "C" {

uint64_t linux_time_ns();                                  // never goes back; starts anywhere
void linux_local_date(int out[5]);                         // year, month, day, hour, minute

int linux_open(const char* path, int write);               // -1 when it can't; write starts an empty file
int64_t linux_size(int file);                              // -1 for a folder or an error
int32_t linux_read(int file, void* to, uint32_t at, uint32_t bytes);   // bytes read, -1 on an error
int linux_write(int file, const void* from, uint32_t bytes);           // 0 when everything was written
void linux_close(int file);
int linux_exists(const char* path);
int linux_remove(const char* path);
uint64_t linux_written(int file);                          // when it was last written, in nanoseconds; 0 if unknown
uint32_t linux_room_kb(const char* folder);                // free for us on its disk, 0xFFFFFFFF if unknown
int linux_make_folder(const char* path);
int linux_rename(const char* from, const char* to);
// Finds `name` in `folder` without looking at capitals, as the Xbox's drives do. 0 when found; `out` gets the real name.
int linux_find(const char* folder, const char* name, char* out, uint32_t out_size);

// One lock, one more thread, and a flag to wait for: 0 until linux_flag_set, and 0 again once linux_flag_wait returns.
void linux_lock();
void linux_unlock();
int linux_thread_start(void (*run)(), uint32_t stack);     // 0 when it runs
void linux_thread_join();
void linux_flag_set(int* flag);
void linux_flag_wait(int* flag);
void linux_sleep_ms(uint32_t ms);

// Runs `run` on a new stack of exactly `bytes`. Using more ends the program with `message` and `exit_code`.
void linux_run_on_stack(void (*run)(), uint32_t bytes, const char* message, int exit_code);
[[noreturn]] void linux_exit(int code);                    // at once: no destructors, as on the console

}

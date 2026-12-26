// The game pack in the host build (S05): the console's reader (gxb/pack_core.h) over D/GALAXY.GXP below the root folder. Memory comes
// from the line `files`, as there.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/pack.h"
#include "host/host.h"
#include "host/linux.h"

namespace gxb::pack {

struct Os {
    using File = int;
    using Event = int;

    static inline void (*body)(void*);

    static int open(uint32_t part, File& file, uint32_t& size, uint64_t& written) {
        char name[16] = "D:\\GALAXY.GXP", path[1024];
        if (part) snprintf(name + 10, 4, "%03u", part % 1000);
        if (!host::file_path(name, path, sizeof path) || !linux_exists(path)) return 1;
        file = linux_open(path, 0);
        if (file < 0) return 2;
        int64_t length = linux_size(file);
        size = length < 0 || length > 0x7FFFFFFF ? 0xFFFFFFFFu : static_cast<uint32_t>(length);
        written = linux_written(file);
        return 0;
    }
    static bool read(File file, uint32_t at, void* to, uint32_t bytes) {
        return linux_read(file, to, at, bytes) == static_cast<int32_t>(bytes);
    }
    static void close(File file) { linux_close(file); }

    static void fence() {}
    static void write_back() {}

    static void lock() { linux_lock(); }
    static void unlock() { linux_unlock(); }
    static void init(Event& event) { event = 0; }
    static void set(Event& event) { linux_flag_set(&event); }
    static void wait(Event& event) { linux_flag_wait(&event); }

    static void entry() {
        gxb_float_mode_set();
        gxb_crash_guard(body, nullptr, "pack");
    }
    static bool start(void (*run)(void*)) {
        body = run;
        return linux_thread_start(entry, 256 * 1024) == 0;  // more than the console's 16 KB: Linux and its checks need some
    }
    static void join() { linux_thread_join(); }
    static void pause(uint32_t ms) { linux_sleep_ms(ms); }

    static bool mark_path(char (&path)[1024]) { return host::file_path("E:\\UDATA\\" GXB_TITLE_ID_TEXT "\\pack.ok", path, sizeof path); }
    static bool mark(char (&mark)[40], bool write) {
        char path[1024];
        if (!mark_path(path)) return false;
        int file = linux_open(path, write);
        if (file < 0) return false;
        bool good = write ? linux_write(file, mark, sizeof mark) == 0 : linux_read(file, mark, 0, sizeof mark) == sizeof mark;
        linux_close(file);
        return good;
    }
    static void unmark() {
        char path[1024];
        if (mark_path(path)) linux_remove(path);
    }
    static unsigned room_kb() {
        char path[1024];
        return host::file_path("E:\\", path, sizeof path) ? linux_room_kb(path) : 0xFFFFFFFFu;
    }
};

}  // namespace gxb::pack

#include "gxb/pack_core.h"

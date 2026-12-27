// boot.log (S01). The interface is gxb/log.h, the logic that needs no console is in gxb/log_core.h.
//
// Memory: 8,192 bytes of lines, 512 of facts, about 60 of state; a 16 KB stack for the writer (system.stack_log).
#include "gxb/log.h"

#include "gxb/crash.h"
#include "gxb/report.h"
#include "gxb_build_id.h"

// The map file has no build ID of its own, so this name puts it there. sym.py looks for it.
extern "C" __attribute__((used)) const char gxb_build_name[] __asm__("gxb_build_id=" GXB_BUILD_ID) = GXB_BUILD_ID;

namespace gxb::hw {
namespace {

core::Ring<8192> ring;
char facts[512];
uint32_t facts_used;
HANDLE log_file = INVALID_HANDLE_VALUE;
bool on_e;
uint64_t start_ns;
volatile bool writer_runs;
volatile LONG writing;  // whose turn it is to write
volatile uint32_t writer_turn;  // when its thread last looked

bool may_wait() {
    uint32_t flags;
    __asm__ volatile("pushfl\n\tpopl %0" : "=r"(flags));
    return (flags & 0x200) && KeGetCurrentIrql() == PASSIVE_LEVEL;
}

void add(const char* format, va_list args, bool fact) {
    char line[core::kLine];
    uint32_t length = core::make_line(line, log_ms(), format, args);
    ring.push(line, length);
    if (!fact) return;
    core::Lock lock;
    if (length > sizeof facts - facts_used) return;
    memcpy(facts + facts_used, line, length);
    facts_used += length;
}

void writer(void*) {
    core::Batch batch = {};
    for (;;) {
        sleep_ms(50);
        writer_turn = log_ms();
        if (crashed || !batch.due(ring.head - ring.written, sizeof ring.data / 2, log_ms())) continue;
        Undisturbed until_written;
        log_write(false);
    }
}

DWORD WINAPI writer_thread(void*) {
    gxb_float_mode_set();
    gxb_crash_guard(writer, nullptr, "log");
    return 0;
}

NTSTATUS mount_e() {
    char link[] = "\\??\\E:", device[] = "\\Device\\Harddisk0\\Partition1";
    OBJECT_STRING link_name, device_name;
    RtlInitAnsiString(&link_name, link);
    RtlInitAnsiString(&device_name, device);
    return IoCreateSymbolicLink(&link_name, &device_name);
}

struct LogFolder {
    static void path(uint32_t age, char (&out)[64]) {
        char name[16];
        core::log_name(age, name);
        strcpy(out, GXB_DATA_DIR "\\");
        strcat(out, name);
    }
    void remove(uint32_t age) const {
        char at[64];
        path(age, at);
        DeleteFileA(at);
    }
    // Only the name in the folder changes, so a power cut leaves the file under one of the two
    core::Moved move(uint32_t age) const {
        char from[64], to[64];
        path(age, from), path(age + 1, to);
        if (MoveFileA(from, to)) return core::Moved::kYes;
        return GetLastError() == ERROR_FILE_NOT_FOUND ? core::Moved::kNothingThere : core::Moved::kInTheWay;
    }
};

HANDLE create(const char* path) {
    return CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

}  // namespace

uint32_t log_ms() { return start_ns ? static_cast<uint32_t>((gxb_time_ns() - start_ns) / 1000000u) : 0; }
bool log_behind() { return ring.head != ring.written; }
bool log_starved() { return log_behind() && log_ms() - writer_turn > core::Batch::kStarvedMs; }
bool log_on_e() { return on_e; }
uint32_t log_tail(char* out, uint32_t room) { return ring.tail(out, room); }

void sleep_ms(uint32_t ms) {
    LARGE_INTEGER wait;
    wait.QuadPart = -10000ll * ms;
    KeDelayExecutionThread(KernelMode, FALSE, &wait);
}

// The kernel's own call: WriteFile keeps its error in thread-local storage, which a crashed thread may not have.
bool write_at(HANDLE file, const void* data, uint32_t length, uint32_t at) {
    IO_STATUS_BLOCK status;
    LARGE_INTEGER offset;
    offset.QuadPart = at;
    return NtWriteFile(file, nullptr, nullptr, nullptr, &status, const_cast<void*>(data), length, &offset) >= 0;
}

void log_write(bool urgent) {
    if (log_file == INVALID_HANDLE_VALUE || !may_wait()) return;
    // One writer at a time, or an old marker could land on a new line. A dead or starved one mustn't silence a report.
    bool mine = false;
    for (int i = 0; i < (urgent ? 500 : 2000) && !mine; ++i) {
        mine = !InterlockedExchange(&writing, 1);
        if (!mine) sleep_ms(1);
    }
    if (!mine && !urgent) return;
    core::drain(ring, [](const char* data, uint32_t length, uint32_t at) { return write_at(log_file, data, length, at); });
    IO_STATUS_BLOCK status;
    NtFlushBuffersFile(log_file, &status);
    InterlockedExchange(&writing, 0);
}

void say(const char* format, ...) {
    va_list args;
    va_start(args, format);
    add(format, args, false);
    va_end(args);
    log_write(true);
}

void log_copy(const char* name) {
    if (!on_e) return;
    char path[64];
    strcpy(path, GXB_DATA_DIR "\\");
    strcat(path, name);
    HANDLE file = create(path);
    if (file == INVALID_HANDLE_VALUE) return;
    write_at(file, facts, facts_used, 0);
    // Straight from the ring. Nothing else is logged at this point, except by threads that are still alive; at worst one
    // of their lines replaces the oldest one here.
    uint32_t head = ring.head, from = head > sizeof ring.data ? head - sizeof ring.data : 0, at = facts_used;
    while (from != head) {
        uint32_t begin = from % sizeof ring.data, length = sizeof ring.data - begin;
        if (length > head - from) length = head - from;
        write_at(file, ring.data + begin, length, at);
        at += length;
        from += length;
    }
    IO_STATUS_BLOCK status;
    NtFlushBuffersFile(file, &status);
    NtClose(file);
}

}  // namespace gxb::hw

using namespace gxb;
using namespace gxb::hw;

extern "C" {

int gxb_log_open(void) {
    start_ns = gxb_time_ns();
    NTSTATUS mounted = mount_e();
    CreateDirectoryA("E:\\UDATA", nullptr);
    CreateDirectoryA(GXB_DATA_DIR, nullptr);
    const uint64_t before = gxb_time_ns();
    core::shift_logs(LogFolder());
    const uint32_t moved_us = static_cast<uint32_t>((gxb_time_ns() - before) / 1000u);
    log_file = create(GXB_DATA_DIR "\\boot.log");
    DWORD error = GetLastError();
    on_e = log_file != INVALID_HANDLE_VALUE;
    if (!on_e) log_file = create("D:\\boot.log");
    gxb_log_fact("Galaxy-Box %s, title %s", gxb_build_name, GXB_TITLE_ID_TEXT);
    say_build();
    if (on_e) gxb_log("older logs moved on in %u us", moved_us);
    SYSTEMTIME now;
    GetLocalTime(&now);
    gxb_log("console date %04u-%02u-%02u %02u:%02u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute);
    if (!on_e) gxb_log("can't write to " GXB_DATA_DIR ": error %lu, mount %08lx", error, static_cast<ULONG>(mounted));
    return log_file != INVALID_HANDLE_VALUE;
}

void gxb_log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    add(format, args, false);
    va_end(args);
    if (!writer_runs) log_write(false);
}

void gxb_log_fact(const char* format, ...) {
    va_list args;
    va_start(args, format);
    add(format, args, true);
    va_end(args);
    if (!writer_runs) log_write(false);
}

void gxb_log_start_writer(void) {
    // GXB_POOL("system.stack_log", 16 * 1024)
    HANDLE thread = CreateThread(nullptr, 16 * 1024, writer_thread, nullptr, 0, nullptr);
    if (!thread) return gxb_log("no thread for the log: every line waits for the disk");
    SetThreadPriority(thread, THREAD_PRIORITY_LOWEST);
    CloseHandle(thread);
    writer_runs = true;
}

void gxb_log_flush(void) { log_write(false); }

void gxb_log_once(unsigned char* seen, const char* text) {
    {
        core::Lock lock;
        if (*seen) return;
        *seen = 1;
    }
    gxb_log("%s", text);
}

}

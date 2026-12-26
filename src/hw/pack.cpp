// The game pack on the console (S05). The interface is gxb/pack.h; everything that needs no console is in gxb/pack_core.h.
//
// Memory: the lines `files` and `system.stack_pack` of port/ledger.toml.
//
// GALAXY.GXP lies beside default.xbe, which XAPI makes D:. That is the same for a folder on the hard drive and for a disc.
#include <stdint.h>
#include <string.h>

#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/pack.h"

#define GXB_MARK_FILE "E:\\UDATA\\" GXB_TITLE_ID_TEXT "\\pack.ok"

namespace gxb::pack {

struct Os {
    using File = HANDLE;
    using Event = KEVENT;

    static inline CRITICAL_SECTION queue_lock;
    static inline bool queue_lock_ready;
    static inline HANDLE worker;
    static inline void (*body)(void*);

    static int open(uint32_t part, File& file, uint32_t& size, uint64_t& written) {
        char name[] = "D:\\GALAXY.GXP";
        if (part) {
            name[10] = static_cast<char>('0' + part / 100);
            name[11] = static_cast<char>('0' + part / 10 % 10);
            name[12] = static_cast<char>('0' + part % 10);
        }
        // Past the file cache: it is far smaller than a load, and would only copy everything once more.
        file = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_NO_BUFFERING,
                           nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return 1;
            gxb_log("[pack] can't open %s: error %lu", name, error);
            return 2;
        }
        FILE_NETWORK_OPEN_INFORMATION facts = {};
        IO_STATUS_BLOCK status;
        NTSTATUS result = NtQueryInformationFile(file, &status, &facts, sizeof facts, FileNetworkOpenInformation);
        if (result < 0) {
            gxb_log("[pack] no facts about %s: %08lx", name, static_cast<ULONG>(result));
            size = GetFileSize(file, nullptr);
            written = 0;
        } else {
            size = facts.EndOfFile.HighPart ? 0xFFFFFFFFu : facts.EndOfFile.LowPart;
            written = static_cast<uint64_t>(facts.LastWriteTime.QuadPart);
        }
        return 0;
    }

    static bool read(File file, uint32_t at, void* to, uint32_t bytes) {
        IO_STATUS_BLOCK status = {};
        LARGE_INTEGER offset;
        offset.QuadPart = at;
        NTSTATUS result = NtReadFile(file, nullptr, nullptr, nullptr, &status, to, bytes, &offset);
        if (result >= 0 && status.Information == bytes) return true;
        gxb_log("[pack] read of %lu bytes at %08lx into %p: %08lx, got %lu", static_cast<ULONG>(bytes), static_cast<ULONG>(at), to,
                static_cast<ULONG>(result), static_cast<ULONG>(status.Information));
        return false;
    }

    static void close(File file) { CloseHandle(file); }

    static void fence() { __asm__ volatile("sfence" : : : "memory"); }
    static void write_back() { __asm__ volatile("wbinvd" : : : "memory"); }

    static void lock() { EnterCriticalSection(&queue_lock); }
    static void unlock() { LeaveCriticalSection(&queue_lock); }

    static void init(Event& event) { KeInitializeEvent(&event, SynchronizationEvent, FALSE); }
    static void set(Event& event) { KeSetEvent(&event, 0, FALSE); }
    static void wait(Event& event) { KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, nullptr); }

    static DWORD WINAPI entry(void*) {
        gxb_float_mode_set();
        gxb_crash_guard(body, nullptr, "pack");
        return 0;
    }
    static bool start(void (*run)(void*)) {
        if (!queue_lock_ready) {
            InitializeCriticalSection(&queue_lock);
            gxb_mem_note("system.stack_pack", "pack reader", 16 * 1024);
        }
        queue_lock_ready = true;
        body = run;
        // GXB_POOL("system.stack_pack", 16 * 1024)
        worker = CreateThread(nullptr, 16 * 1024, entry, nullptr, 0, nullptr);
        if (!worker) return false;
        // It mostly sleeps while the disk works. When a piece has come in, the next one should be asked for at once.
        SetThreadPriority(worker, THREAD_PRIORITY_ABOVE_NORMAL);
        return true;
    }
    static void join() {
        WaitForSingleObject(worker, INFINITE);
        CloseHandle(worker);
    }
    static void pause(uint32_t ms) { Sleep(ms); }

    static bool mark(char (&mark)[40], bool write) {
        HANDLE file = CreateFileA(GXB_MARK_FILE, write ? GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  write ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        DWORD done = 0;
        BOOL good = write ? WriteFile(file, mark, sizeof mark, &done, nullptr) : ReadFile(file, mark, sizeof mark, &done, nullptr);
        CloseHandle(file);
        return good && done == sizeof mark;
    }
    static void unmark() { DeleteFileA(GXB_MARK_FILE); }

    static unsigned room_kb() {
        ULARGE_INTEGER mine, all, left;
        if (!GetDiskFreeSpaceExA("E:\\", &mine, &all, &left)) return 0xFFFFFFFFu;
        uint64_t kb = mine.QuadPart / 1024;
        return kb < 0xFFFFFFFEu ? static_cast<unsigned>(kb) : 0xFFFFFFFEu;
    }
};

}  // namespace gxb::pack

#include "gxb/pack_core.h"

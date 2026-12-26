// SPDX-License-Identifier: GPL-3.0-only
//
// disk.h on the console. Files in src/sdk/ don't see RXDK's headers, so what is needed is declared here as in winbase.h and
// xboxkrnl/api/nt.h of RXDK-SDK 0a46d407.
#ifndef GXB_HOST
#include "sdk/nand/disk.h"

#include "gxb/autopad.h"
#include "gxb/log.h"
#if GXB_DEVELOPER
#include "sdk/nand/disk_memory.h"
// While a script plays, nothing of the owner's saves is read or written. The drive in memory takes 64 KB for each file, out of what
// the ledger keeps free (up to 700 KB of 2 MB).
#define IF_SCRIPTED(call) if (gxb_autopad_on()) return in_memory::call
#else
#define IF_SCRIPTED(call)
#endif

#define STDCALL __attribute__((stdcall))
extern "C" {
void* STDCALL CreateFileA(const char* name, unsigned long access, unsigned long share, void* security, unsigned long how,
                          unsigned long flags, void* like);
int STDCALL ReadFile(void* file, void* to, unsigned long bytes, unsigned long* done, void* overlapped);
int STDCALL WriteFile(void* file, const void* from, unsigned long bytes, unsigned long* done, void* overlapped);
unsigned long STDCALL SetFilePointer(void* file, long low, long* high, unsigned long from);
int STDCALL SetEndOfFile(void* file);
unsigned long STDCALL GetFileSize(void* file, unsigned long* high);
int STDCALL FlushFileBuffers(void* file);
int STDCALL CloseHandle(void* handle);
int STDCALL CreateDirectoryA(const char* name, void* security);
int STDCALL DeleteFileA(const char* name);
int STDCALL MoveFileA(const char* from, const char* to);
int STDCALL SetFileAttributesA(const char* name, unsigned long attributes);
int STDCALL GetDiskFreeSpaceExA(const char* folder, unsigned long long* mine, unsigned long long* all, unsigned long long* left);
unsigned long STDCALL GetLastError(void);
void* STDCALL VirtualAlloc(void* at, unsigned long bytes, unsigned long how, unsigned long access);
int STDCALL VirtualFree(void* at, unsigned long bytes, unsigned long how);
}

namespace gxb::save {
namespace {

enum : unsigned long {
    kRead = 0x80000000, kWrite = 0x40000000, kShareRead = 1, kCreateAlways = 2, kOpenExisting = 3,
    kNormal = 0x80, kNoBuffering = 0x20000000,
    kFileNotFound = 2, kPathNotFound = 3, kAccessDenied = 5, kDiskFull = 112, kAlreadyExists = 183,
};
void* const kInvalid = reinterpret_cast<void*>(-1);

Disk failed(const char* what, const char* path) {
    const unsigned long error = GetLastError();
    if (error == kFileNotFound || error == kPathNotFound) return Disk::kMissing;
    gxb_log("[save] can't %s %s: error %lu", what, path, error);
    return error == kDiskFull ? Disk::kFull : Disk::kError;
}

void* open(const char* path, unsigned long access, unsigned long how, unsigned long flags) {
    void* file = CreateFileA(path, access, kShareRead, nullptr, how, flags, nullptr);
    // Someone marked it read-only. It is our file, and nothing else in this folder is touched.
    if (file == kInvalid && (access & kWrite) && GetLastError() == kAccessDenied && SetFileAttributesA(path, kNormal)) {
        gxb_log("[save] %s was read-only", path);
        file = CreateFileA(path, access, kShareRead, nullptr, how, flags, nullptr);
    }
    return file;
}

}  // namespace

#if GXB_DEVELOPER
// GXB_NOT_A_POOL: up to 700 KB of the 2 MB kept free, in developer builds only, while a script plays
unsigned char* in_memory::room(unsigned bytes) { return static_cast<unsigned char*>(VirtualAlloc(nullptr, bytes, 0x3000, 4)); }
void in_memory::give_back(unsigned char* memory) { VirtualFree(memory, 0, 0x8000); }
#endif

Disk disk_folder(const char* path) {
    IF_SCRIPTED(disk_folder(path));
    if (CreateDirectoryA(path, nullptr) || GetLastError() == kAlreadyExists) return Disk::kOk;
    return failed("make", path);
}

Disk disk_room(unsigned& bytes) {
    IF_SCRIPTED(disk_room(bytes));
    unsigned long long mine, all, left;
    if (!GetDiskFreeSpaceExA("E:\\", &mine, &all, &left)) return failed("ask for the room on", "E:");
    bytes = mine < 0xFFFFFFFFu ? static_cast<unsigned>(mine) : 0xFFFFFFFFu;
    return Disk::kOk;
}

Disk disk_make(const char* name, unsigned bytes) {
    IF_SCRIPTED(disk_make(name, bytes));
    char path[96];
    unsigned length = 0;
    for (; name[length] && length < sizeof path - 5; ++length) path[length] = name[length];
    for (const char* end = ".new"; *end; ++end) path[length++] = *end;
    path[length] = 0;

    void* file = open(path, kWrite, kCreateAlways, kNormal | kNoBuffering);
    if (file == kInvalid) return failed("make", path);
    alignas(kSector) const unsigned char zeros[4096] = {};
    Disk result = Disk::kOk;
    // The whole size first, so that a full drive is found before anything is written.
    if (SetFilePointer(file, static_cast<long>(bytes), nullptr, 0) != bytes || !SetEndOfFile(file)) result = failed("make room for", path);
    if (result == Disk::kOk) SetFilePointer(file, 0, nullptr, 0);
    for (unsigned at = 0; at < bytes && result == Disk::kOk; at += sizeof zeros) {
        unsigned long done = 0;
        if (!WriteFile(file, zeros, sizeof zeros, &done, nullptr) || done != sizeof zeros) result = failed("clear", path);
    }
    if (result == Disk::kOk && !FlushFileBuffers(file)) result = failed("flush", path);
    CloseHandle(file);
    if (result == Disk::kOk) {
        DeleteFileA(name);
        if (!MoveFileA(path, name)) result = failed("rename", path);
    }
    if (result != Disk::kOk) {
        DeleteFileA(path);
        return result;
    }
    file = open(name, kRead | kWrite, kOpenExisting, kNormal | kNoBuffering);
    if (file == kInvalid) return failed("open", name);
    if (!FlushFileBuffers(file)) result = failed("flush", name);
    CloseHandle(file);
    return result;
}

Disk disk_put(const char* path, const void* data, unsigned bytes) {
    IF_SCRIPTED(disk_put(path, data, bytes));
    void* file = open(path, kWrite, kCreateAlways, kNormal);
    if (file == kInvalid) return failed("make", path);
    unsigned long done = 0;
    Disk result = Disk::kOk;
    if (!WriteFile(file, data, bytes, &done, nullptr) || done != bytes || !FlushFileBuffers(file)) result = failed("write", path);
    CloseHandle(file);
    return result;
}

Disk disk_remove(const char* path) {
    IF_SCRIPTED(disk_remove(path));
    return DeleteFileA(path) ? Disk::kOk : failed("delete", path);
}

Disk disk_open(const char* path, bool write, File& file, unsigned& bytes) {
    IF_SCRIPTED(disk_open(path, write, file, bytes));
    file = open(path, write ? kRead | kWrite : kRead, kOpenExisting, kNormal | kNoBuffering);
    if (file == kInvalid) return failed("open", path);
    bytes = GetFileSize(file, nullptr);
    return Disk::kOk;
}

Disk disk_read(File file, unsigned at, void* to, unsigned bytes) {
    IF_SCRIPTED(disk_read(file, at, to, bytes));
    unsigned long done = 0;
    if (SetFilePointer(file, static_cast<long>(at), nullptr, 0) == at && ReadFile(file, to, bytes, &done, nullptr) && done == bytes) return Disk::kOk;
    gxb_log("[save] read of %u bytes at %u: error %lu, got %lu", bytes, at, GetLastError(), done);
    return Disk::kError;
}

Disk disk_write(File file, unsigned at, const void* from, unsigned bytes) {
    IF_SCRIPTED(disk_write(file, at, from, bytes));
    unsigned long done = 0;
    if (SetFilePointer(file, static_cast<long>(at), nullptr, 0) == at && WriteFile(file, from, bytes, &done, nullptr) && done == bytes) return Disk::kOk;
    gxb_log("[save] write of %u bytes at %u: error %lu, wrote %lu", bytes, at, GetLastError(), done);
    return Disk::kError;
}

Disk disk_flush(File file) {
    IF_SCRIPTED(disk_flush(file));
    if (FlushFileBuffers(file)) return Disk::kOk;
    gxb_log("[save] flush: error %lu", GetLastError());
    return Disk::kError;
}

void disk_close(File file) {
    IF_SCRIPTED(disk_close(file));
    CloseHandle(file);
}

}  // namespace gxb::save
#endif

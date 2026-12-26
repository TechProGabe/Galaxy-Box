// SPDX-License-Identifier: GPL-3.0-only
//
// disk.h as a drive in memory, empty at every start: for the host build, and for a console on which a script plays (gxb/autopad.h).
#pragma once

#include "sdk/nand/disk.h"

extern "C" {
int strcmp(const char*, const char*);
void* memcpy(void*, const void*, __SIZE_TYPE__);
}

namespace gxb::save::in_memory {

// Whoever includes this has them: zeroed memory, or null
unsigned char* room(unsigned bytes);
void give_back(unsigned char* memory);

struct Entry {
    char path[96];
    unsigned char* data;
    unsigned bytes;
};
inline Entry entries[16];  // the store makes eleven at most

inline Entry* find(const char* path) {
    for (Entry& entry : entries) {
        if (entry.data && !strcmp(entry.path, path)) return &entry;
    }
    return nullptr;
}

inline Disk disk_folder(const char*) { return Disk::kOk; }

inline Disk disk_room(unsigned& bytes) {
    bytes = 64 * 1024 * 1024;
    return Disk::kOk;
}

inline Disk disk_make(const char* path, unsigned bytes) {
    disk_remove(path);
    for (Entry& entry : entries) {
        if (entry.data) continue;
        unsigned length = 0;
        while (path[length]) ++length;
        if (length >= sizeof entry.path) return Disk::kError;
        memcpy(entry.path, path, length + 1);
        entry.data = static_cast<unsigned char*>(room(bytes ? bytes : 1));
        if (!entry.data) return Disk::kFull;
        entry.bytes = bytes;
        return Disk::kOk;
    }
    return Disk::kFull;
}

inline Disk disk_put(const char* path, const void* data, unsigned bytes) {
    const Disk result = disk_make(path, bytes);
    if (result == Disk::kOk) memcpy(find(path)->data, data, bytes);
    return result;
}

inline Disk disk_remove(const char* path) {
    Entry* entry = find(path);
    if (!entry) return Disk::kMissing;
    give_back(entry->data);
    entry->data = nullptr;
    return Disk::kOk;
}

inline Disk disk_open(const char* path, bool, File& file, unsigned& bytes) {
    Entry* entry = find(path);
    if (!entry) return Disk::kMissing;
    file = entry;
    bytes = entry->bytes;
    return Disk::kOk;
}

inline Disk disk_read(File file, unsigned at, void* to, unsigned bytes) {
    const Entry* entry = static_cast<Entry*>(file);
    if (at > entry->bytes || bytes > entry->bytes - at) return Disk::kError;
    memcpy(to, entry->data + at, bytes);
    return Disk::kOk;
}

inline Disk disk_write(File file, unsigned at, const void* from, unsigned bytes) {
    const Entry* entry = static_cast<Entry*>(file);
    if (at > entry->bytes || bytes > entry->bytes - at) return Disk::kError;
    memcpy(entry->data + at, from, bytes);
    return Disk::kOk;
}

inline Disk disk_flush(File) { return Disk::kOk; }
inline void disk_close(File) {}

}  // namespace gxb::save::in_memory

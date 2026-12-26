// SPDX-License-Identifier: GPL-3.0-only
//
// disk.h in the host build: a drive in memory, empty at every start, so that every run is the same.
#ifdef GXB_HOST
#include "sdk/nand/disk.h"

extern "C" {
void* calloc(__SIZE_TYPE__, __SIZE_TYPE__);
void free(void*);
int strcmp(const char*, const char*);
void* memcpy(void*, const void*, __SIZE_TYPE__);
}

namespace gxb::save {
namespace {

struct Entry {
    char path[96];
    unsigned char* data;
    unsigned bytes;
};
Entry entries[16];  // the store makes eleven at most

Entry* find(const char* path) {
    for (Entry& entry : entries) {
        if (entry.data && !strcmp(entry.path, path)) return &entry;
    }
    return nullptr;
}

}  // namespace

Disk disk_folder(const char*) { return Disk::kOk; }

Disk disk_room(unsigned& bytes) {
    bytes = 64 * 1024 * 1024;
    return Disk::kOk;
}

Disk disk_make(const char* path, unsigned bytes) {
    disk_remove(path);
    for (Entry& entry : entries) {
        if (entry.data) continue;
        unsigned length = 0;
        while (path[length]) ++length;
        if (length >= sizeof entry.path) return Disk::kError;
        memcpy(entry.path, path, length + 1);
        entry.data = static_cast<unsigned char*>(calloc(1, bytes ? bytes : 1));
        entry.bytes = bytes;
        return Disk::kOk;
    }
    return Disk::kFull;
}

Disk disk_put(const char* path, const void* data, unsigned bytes) {
    const Disk result = disk_make(path, bytes);
    if (result == Disk::kOk) memcpy(find(path)->data, data, bytes);
    return result;
}

Disk disk_remove(const char* path) {
    Entry* entry = find(path);
    if (!entry) return Disk::kMissing;
    free(entry->data);
    entry->data = nullptr;
    return Disk::kOk;
}

Disk disk_open(const char* path, bool, File& file, unsigned& bytes) {
    Entry* entry = find(path);
    if (!entry) return Disk::kMissing;
    file = entry;
    bytes = entry->bytes;
    return Disk::kOk;
}

Disk disk_read(File file, unsigned at, void* to, unsigned bytes) {
    const Entry* entry = static_cast<Entry*>(file);
    if (at > entry->bytes || bytes > entry->bytes - at) return Disk::kError;
    memcpy(to, entry->data + at, bytes);
    return Disk::kOk;
}

Disk disk_write(File file, unsigned at, const void* from, unsigned bytes) {
    const Entry* entry = static_cast<Entry*>(file);
    if (at > entry->bytes || bytes > entry->bytes - at) return Disk::kError;
    memcpy(entry->data + at, from, bytes);
    return Disk::kOk;
}

Disk disk_flush(File) { return Disk::kOk; }
void disk_close(File) {}

}  // namespace gxb::save
#endif

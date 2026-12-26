// SPDX-License-Identifier: GPL-3.0-only
//
// disk.h in the host build: a drive in memory, empty at every start, so that every run is the same.
#ifdef GXB_HOST
#include "sdk/nand/disk_memory.h"

extern "C" {
void* calloc(__SIZE_TYPE__, __SIZE_TYPE__);
void free(void*);
}

namespace gxb::save {

unsigned char* in_memory::room(unsigned bytes) { return static_cast<unsigned char*>(calloc(1, bytes)); }
void in_memory::give_back(unsigned char* memory) { free(memory); }

Disk disk_folder(const char* path) { return in_memory::disk_folder(path); }
Disk disk_room(unsigned& bytes) { return in_memory::disk_room(bytes); }
Disk disk_make(const char* path, unsigned bytes) { return in_memory::disk_make(path, bytes); }
Disk disk_put(const char* path, const void* data, unsigned bytes) { return in_memory::disk_put(path, data, bytes); }
Disk disk_remove(const char* path) { return in_memory::disk_remove(path); }
Disk disk_open(const char* path, bool write, File& file, unsigned& bytes) { return in_memory::disk_open(path, write, file, bytes); }
Disk disk_read(File file, unsigned at, void* to, unsigned bytes) { return in_memory::disk_read(file, at, to, bytes); }
Disk disk_write(File file, unsigned at, const void* from, unsigned bytes) { return in_memory::disk_write(file, at, from, bytes); }
Disk disk_flush(File file) { return in_memory::disk_flush(file); }
void disk_close(File file) { return in_memory::disk_close(file); }

}  // namespace gxb::save
#endif

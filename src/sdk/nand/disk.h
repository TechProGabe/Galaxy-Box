// SPDX-License-Identifier: GPL-3.0-only
//
// What the saves need from the drive. disk_xbox.cpp is the console, disk_host.cpp the host build, and tests/nand has a
// made-up FATX disk that loses power. Built-in types only: it stands next to Petari's headers.
//
// Every call waits for the drive. Only the save thread (nand.cpp) makes them.
#pragma once

namespace gxb::save {

enum class Disk { kOk, kMissing, kFull, kError };

constexpr unsigned kSector = 512;

typedef void* File;

// A folder, made if it isn't there. The one above it must exist.
Disk disk_folder(const char* path);

// The bytes free for us, up to 4 GB - 1.
Disk disk_room(unsigned& bytes);

// A new file of `bytes` zeros, a multiple of 4 KB, all of it on the drive when this returns. Replaces one with that name.
// It is made as `path`.new and gets its name last: FATX gives a new file whatever was on the drive there before, which can
// be a deleted save.
// Its place never changes afterwards, so writing into it touches neither the file table nor other files.
Disk disk_make(const char* path, unsigned bytes);

// A small file, written whole. Replaces one with that name.
Disk disk_put(const char* path, const void* data, unsigned bytes);

Disk disk_remove(const char* path);

// An existing file, past the system's file cache. Reads and writes are whole sectors, from and to memory that starts at a
// multiple of kSector.
Disk disk_open(const char* path, bool write, File& file, unsigned& bytes);
Disk disk_read(File file, unsigned at, void* to, unsigned bytes);
Disk disk_write(File file, unsigned at, const void* from, unsigned bytes);
Disk disk_flush(File file);  // everything written so far is on the drive, as far as the drive tells the truth
void disk_close(File file);

}  // namespace gxb::save

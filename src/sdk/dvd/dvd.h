// SPDX-License-Identifier: GPL-3.0-only
//
// Shared by dvd.cpp and load.cpp (card S06).
#pragma once

#include <revolution.h>

#include "gxb/pack.h"

namespace gxb::dvd {

struct File {
    u32 sector, size;
    bool archive;
};

// An entry number of DVDConvertPathToEntrynum. False: there is no such file.
bool file_of(s32 entry, File& file);

// Reads and waits, as DVDReadPrio does. `offset` is in bytes from the sector.
void read_now(u32 sector, u32 offset, void* to, u32 size);

}  // namespace gxb::dvd

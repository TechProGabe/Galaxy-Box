// SPDX-License-Identifier: GPL-3.0-only
//
// The drive of src/port/settings.cpp and src/port/shaders.cpp, on the made-up FATX of tests/nand/.
#pragma once
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "fatx.h"
#include "gxb/settings.h"

static std::string logged;
extern "C" void gxb_log(const char* format, ...) {
    char line[512];
    va_list list;
    va_start(list, format);
    vsnprintf(line, sizeof line, format, list);
    va_end(list);
    logged += line;
    logged += '\n';
}

#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::fprintf(stderr, "%s:%d: %s\n%s", __FILE__, __LINE__, #x, logged.size() > 3000 ? logged.c_str() + logged.size() - 3000 : logged.c_str()); \
            std::exit(1); \
        } \
    } while (0)

// --- the drive ---------------------------------------------------------------------------------------------------------

namespace gxb::settings_io {
namespace {
constexpr unsigned kSector = Drive::kSectorBytes;
[[maybe_unused]] const char* debug_file;  // what D:\\debugmode.txt has in it. D: is the game's own folder, not this drive
}

Io folder(const char* path) {
    Drive::Entry entry;
    unsigned sector, at;
    const int found = drive->find(path, entry, sector, at);
    if (found == 1) return Io::kOk;
    return found == 0 && drive->make_entry(path, 0x10, 0) == 1 ? Io::kOk : Io::kError;
}

Io read(const char* path, void* to, unsigned room, unsigned& bytes) {
    if (!std::strncmp(path, "D:", 2)) {
        if (!debug_file) return Io::kMissing;
        bytes = static_cast<unsigned>(std::strlen(debug_file));
        std::memcpy(to, debug_file, bytes < room ? bytes : room);
        return Io::kOk;
    }
    Drive::Entry entry;
    unsigned sector, at;
    const int found = drive->find(path, entry, sector, at);
    if (found != 1) return found ? Io::kError : Io::kMissing;
    const std::vector<unsigned> sectors = drive->sectors_of(path);
    bytes = entry.bytes;
    const unsigned wanted = bytes < room ? bytes : room;
    if (sectors.size() * kSector < wanted) return Io::kError;
    for (unsigned i = 0; i < wanted; i += kSector) {
        Drive::Sector data;
        if (!drive->get(sectors[i / kSector], data)) return Io::kError;
        std::memcpy(static_cast<char*>(to) + i, data.data(), wanted - i < kSector ? wanted - i : kSector);
    }
    return Io::kOk;
}

Io write(const char* path, const void* from, unsigned bytes) {
    Drive::Entry entry;
    unsigned sector, at;
    int found = drive->find(path, entry, sector, at);
    if (found < 0) return Io::kError;
    if (found == 0 && drive->make_entry(path, 0, bytes) != 1) return Io::kError;
    const std::vector<unsigned> sectors = drive->sectors_of(path);
    if (sectors.size() * kSector < bytes) return Io::kError;
    for (unsigned i = 0; i < bytes; i += kSector) {
        Drive::Sector data = {};
        std::memcpy(data.data(), static_cast<const char*>(from) + i, bytes - i < kSector ? bytes - i : kSector);
        if (!drive->put(sectors[i / kSector], data)) return Io::kError;
    }
    Drive::Sector folder_sector;
    if (drive->find(path, entry, sector, at) != 1 || !drive->get(sector, folder_sector)) return Io::kError;
    entry.bytes = bytes;
    ++entry.changed;
    std::memcpy(&folder_sector[at], &entry, sizeof entry);
    if (!drive->put(sector, folder_sector) || !drive->flush()) return Io::kError;
    std::vector<char> back(bytes + 1);
    unsigned size = 0;
    return read(path, back.data(), bytes, size) == Io::kOk && size == bytes && !std::memcmp(back.data(), from, bytes) ? Io::kOk : Io::kError;
}
}  // namespace gxb::settings_io

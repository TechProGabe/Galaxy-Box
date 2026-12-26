// SPDX-License-Identifier: GPL-3.0-only
//
// The save on the drive: three copies, of which one is the newest. docs/boot-safety.md, "Saves", has the rules and why.
// Built-in types only. Not safe for two threads: only the save thread uses it.
#pragma once

#include "sdk/nand/disk.h"

// The build gives src/sdk/ no title ID; tests/nand compares this one with CMakeLists.txt.
#ifndef GXB_TITLE_ID_TEXT
#define GXB_TITLE_ID_TEXT "47580001"
#endif
#define GXB_SAVE_TITLE "E:\\UDATA\\" GXB_TITLE_ID_TEXT
// XAPI's hash of kSaveName, which is how XFindFirstSaveGame and XDeleteSaveGame find a save. tests/nand checks it.
#define GXB_SAVE_FOLDER GXB_SAVE_TITLE "\\42E8D9C1B38C"

namespace gxb::save {

enum class Status {
    kOk,
    kNone,     // nobody has saved yet
    kDamaged,  // there was a save, and no copy of it is whole
    kFull,     // no room for the files. Only possible before the first save
    kDrive,    // the drive doesn't do what it is asked
    kNewer,    // written by a later version of this program, in a way this one can't read
};

constexpr unsigned kSlots = 3;
constexpr unsigned kPage = 4096;           // the header has one to itself, so a drive with 4 KB sectors can't tear both
constexpr unsigned kSlotBytes = 64 * 1024;  // four of FATX's clusters
constexpr unsigned kMostBytes = kSlotBytes - kPage;
constexpr unsigned kRoomBytes = 19 * 16 * 1024;  // three copies with a folder each, their folder, its name and picture, one spare

constexpr wchar_t kSaveName[] = L"Galaxy-Box";  // 16 bits a letter, as on the drive
static_assert(sizeof(wchar_t) == 2, "-fshort-wchar");

// The first sector of a slot, little-endian. All zeros: never used, or deleted. The first eight fields and `crc` stay where
// they are for good, so any version can tell which copy is the newest. The rest of the first page is for later cards: zeros
// from this version, which doesn't read them.
struct Header {
    unsigned magic;     // kMagic
    unsigned version;   // of the program's save format, kVersion
    unsigned needs;     // the oldest version that can read it
    unsigned state;     // kWriting or kWhole
    unsigned number;    // one more for every write; the highest is the newest
    unsigned bytes;     // the game's data, from kPage on
    unsigned data_crc;  // CRC-32
    unsigned seconds;   // when, since 1 January 2000
    unsigned zero[119];
    unsigned crc;       // of everything before it
};
static_assert(sizeof(Header) == kSector, "one sector");
constexpr unsigned kMagic = 0x56535847;  // "GXSV"
constexpr unsigned kVersion = 1;
enum : unsigned { kWriting = 0x47495257, kWhole = 0x4C4F4857 };  // "WRIG", "WHOL"

class Store {
public:
    // Looks at the copies and picks the newest whole one. Later calls answer from memory, until rescan().
    Status find();
    void rescan() { found_ = false; }

    unsigned bytes() const { return newest_ < 0 ? 0 : slots_[newest_].bytes; }  // of the newest whole copy

    // The newest copy has turned out to be damaged and an older one took its place, or will be read instead.
    bool fell_back() const { return fell_back_; }

    // Reads the newest copy and checks it. If it doesn't hold, the next older one.
    Status read(void* to, unsigned bytes);

    // Makes what is missing, all of it at once, so that later saves need no room and don't touch the file table.
    Status prepare();

    // Writes a new copy over the oldest and checks it. Returns kOk once it is the newest; until then the last one is.
    Status write(const void* from, unsigned bytes, unsigned seconds);

    // Marks every copy as deleted, the newest last.
    Status erase();

private:
    enum State { kMissing, kEmpty, kCut, kGood, kBad, kSilent, kLater };
    struct Slot {
        State state;
        unsigned number, bytes, crc;
    };

    void look_at(int slot);
    bool check(int slot, void* to);
    void choose();
    int target(int but_not) const;
    bool write_slot(int slot, const void* from, unsigned bytes, unsigned crc, unsigned number, unsigned seconds);
    Status verdict() const;

    Slot slots_[kSlots] = {};
    int newest_ = -1;
    unsigned highest_ = 0;    // number seen or used
    bool found_ = false, fell_back_ = false, made_ = false, drive_failed_ = false;
};

unsigned crc32(unsigned crc, const void* data, unsigned bytes);  // start with 0

}  // namespace gxb::save

// SPDX-License-Identifier: GPL-3.0-only
//
// The Wii's disc as the game sees it, on the player's pack (card S06): paths, entry numbers, reads with priorities, folders.
//
// A read is handed to the pack's thread (gxb/pack.h). When it ends, that thread runs `ended` as an interrupt, which calls the
// game back or wakes the thread that waits in OSSleepThread. Nothing here waits inside the kernel (docs/threads.md).
//
// The pack tries a failed read again and then stops the program with the file's name, so the game never sees a disc error.
//
// Memory, from the ledger line `files`: 8 bytes for each file that isn't in an archive, rounded up to a power of two (32 KB for 3,000
// files), and 8 KB for the names of folders. 600 bytes of statics.
#include <revolution.h>

#include <cstring>

#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/pack.h"
#include "gxb/watchdog.h"
#include "sdk/dvd/dvd.h"
#include "sdk/os/interrupt.h"

namespace {

using gxb::dvd::File;

constexpr u32 kSector = GXB_PACK_SECTOR;
constexpr u16 kKindArchive = 2;  // Kind::ARCHIVE in prep/core/src/pack/format.rs

// --- files ------------------------------------------------------------------------------------------------------------------

// A file gets its entry number the first time the game asks for it, and keeps it. The number is a place in this table, which is
// found by the file's first sector. An empty file has the sector of the file after it, hence kEmpty.
//
// SEAM S05: if gxb_pack_find gave the file's number in its own table, this one could go.
struct Slot {
    u32 sector;  // and the bits below; 0 in both: free
    u32 size;
};
constexpr u32 kUsed = 0x80000000, kArchive = 0x40000000, kEmpty = 0x20000000, kSectorBits = 0x1FFFFFFF;

Slot* slots;
u32 slot_mask;

s32 number_of(const GxbPackFile& file) {
    const u32 key = file.sector | kUsed | (file.kind == kKindArchive ? kArchive : 0) | (file.size ? 0 : kEmpty);
    u32 at = (file.sector * 0x9E3779B1u) >> 8 & slot_mask;
    const BOOL level = OSDisableInterrupts();
    while (slots[at].sector && slots[at].sector != key) at = (at + 1) & slot_mask;
    slots[at].sector = key;
    slots[at].size = file.size;
    OSRestoreInterrupts(level);
    return static_cast<s32>(at) + 1;  // 0 is the disc's root folder on the Wii
}

const Slot* slot_of(s32 entry) {
    if (!slots || entry < 1 || static_cast<u32>(entry - 1) > slot_mask) return nullptr;
    const Slot* slot = slots + (entry - 1);
    return slot->sector ? slot : nullptr;
}

// --- reads ------------------------------------------------------------------------------------------------------------------

// The pack takes several reads at once and does the most urgent one first. A game thread has one under way at a time, and few
// threads read, so eight are enough; if not, the others wait in `first` for their turn.
//
// In a DVDCommandBlock, which the game only hands around, `offset` is the file's first sector, `currTransferSize` the bytes from
// there on, and `command` the priority.
struct Request {
    GxbPackRead read;
    DVDCommandBlock* block;  // null: free
};
Request requests[8];
DVDCommandBlock* first;
OSThreadQueue waiting;  // threads in DVDReadPrio and DVDCancel

bool busy(const DVDCommandBlock* block) {
    const s32 state = *const_cast<const volatile s32*>(&block->state);
    return state == DVD_STATE_BUSY || state == DVD_STATE_WAITING;
}

void ended(void* p);

// On the pack's thread.
void read_ended(GxbPackRead* read) { gxb_os_interrupt(ended, read->user); }

// From here to `start` with interrupts off.
void hand_over(Request& request, DVDCommandBlock* block) {
    request.block = block;
    block->state = DVD_STATE_BUSY;
    GxbPackRead& read = request.read;
    read = GxbPackRead();
    read.sector = block->offset;
    read.offset = block->currTransferSize;
    read.to = block->addr;
    read.size = block->length;
    // The game reads music and sound with 1 and everything else with 2.
    read.priority = block->command < 2 ? GXB_PACK_STREAM : block->command == 2 ? GXB_PACK_LOAD : GXB_PACK_BACKGROUND;
    read.done = read_ended;
    read.user = &request;
    gxb_pack_read(&read);
}

void finish(DVDCommandBlock* block, s32 state) {
    block->state = state;
    block->transferredSize = state == DVD_STATE_END ? block->length : 0;
    if (block->callback) block->callback(state == DVD_STATE_END ? static_cast<s32>(block->length) : -3, block);
    OSWakeupThread(&waiting);
}

// An interrupt.
void ended(void* p) {
    Request& request = *static_cast<Request*>(p);
    DVDCommandBlock* block = request.block;
    const bool good = request.read.state == GXB_PACK_DONE;
    request.block = nullptr;
    if (first) {
        DVDCommandBlock* next = first;
        first = next->next;
        hand_over(request, next);
    }
    gxb_watchdog_progress();
    finish(block, good ? DVD_STATE_END : DVD_STATE_CANCELED);  // last: the callback may start a read with the same block
}

void start(DVDCommandBlock* block, u32 sector, u32 offset, void* to, u32 bytes, DVDCBCallback callback, s32 priority) {
    const BOOL level = OSDisableInterrupts();
    if (busy(block)) gxb_fatal("DVD: a second read with a block that is still in use, sector %lu", sector);
    block->next = nullptr;
    block->command = static_cast<u32>(priority);
    block->state = DVD_STATE_WAITING;
    block->offset = sector;
    block->currTransferSize = offset;
    block->addr = to;
    block->length = bytes;
    block->transferredSize = 0;
    block->callback = callback;
    Request* free = nullptr;
    for (Request& request : requests) {
        if (!request.block) free = &request;
    }
    if (free) {
        hand_over(*free, block);
    } else {
        DVDCommandBlock** at = &first;
        while (*at && (*at)->command <= block->command) at = &(*at)->next;
        block->next = *at;
        *at = block;
    }
    OSRestoreInterrupts(level);
}

s32 wait_for(DVDCommandBlock* block) {
    const BOOL level = OSDisableInterrupts();
    while (busy(block)) OSSleepThread(&waiting);
    OSRestoreInterrupts(level);
    return block->state == DVD_STATE_END ? static_cast<s32>(block->transferredSize) : -3;
}

// The file's callback has another type than the block's, as on the Wii.
void call_file(s32 result, DVDCommandBlock* block) {
    DVDFileInfo* info = reinterpret_cast<DVDFileInfo*>(block);
    if (info->callback) info->callback(result, info);
}

void start_file(DVDFileInfo* info, void* to, s32 length, s32 offset, DVDCallback callback, s32 priority) {
    // The game rounds the end of a file up to 32 bytes. The pack has zeros there.
    if (length < 0 || offset < 0 || static_cast<u64>(offset) + static_cast<u64>(length) >= static_cast<u64>(info->length) + 32) {
        gxb_fatal("DVD: a read of %ld bytes at %ld in a file of %lu", length, offset, info->length);
    }
    const u32 there = (info->length + kSector - 1) / kSector * kSector;
    u32 bytes = static_cast<u32>(length);
    if (offset + bytes > there) bytes = static_cast<u32>(offset) < there ? there - offset : 0;
    info->callback = callback;
    start(&info->cb, info->startAddr, static_cast<u32>(offset), to, bytes, call_file, priority);
}

// --- folders ----------------------------------------------------------------------------------------------------------------

// The game lists one folder, /StageData, twice at the start, and only wants to know which folders are in it. The pack's own index has
// no names, only their hashes, so this goes through the names at the end of the pack once and remembers the answer.
//
// The names are in lowercase, as everywhere in the pack.
constexpr u32 kListing = 8 * 1024;
char* listing;       // names of the folders in `listed`, sorted, each with its zero
u32 listing_bytes;
char listed[64];

// Where the names are. SEAM S05: gxb_pack_info doesn't say, only how many MiB of data come before the table of contents. The table's
// head says where it lies itself, so it is unmistakable.
void find_names(u32& sector, u32& offset, u32& bytes) {
    GxbPackInfo info;
    gxb_pack_info(&info);
    constexpr u32 kChunk = (1u << 20) / kSector;
    for (u32 at = info.data_mib ? (info.data_mib - 1) * kChunk + 1 : 0; at <= info.data_mib * kChunk; ++at) {
        u32 head[8];  // version, files, scenes, chunks, sectors of data, size of the names, disc
        gxb::dvd::read_now(at, 0, head, sizeof head);
        if (head[1] != info.files || head[3] != info.data_mib || head[4] != at || memcmp(head + 6, "RMGE01\0", 8) != 0) continue;
        const u32 table = 64 + 24 * head[1] + 16 * head[2] + 20 * head[3];
        sector = at + (table + kSector - 1) / kSector;
        offset = 0;
        bytes = head[5];
        return;
    }
    gxb_fatal("DVD: the pack's table of contents isn't where it should be");
}

void add_folder(const char* name) {
    const u32 bytes = strlen(name) + 1;
    char* at = listing;
    for (; at < listing + listing_bytes; at += strlen(at) + 1) {
        const int order = strcmp(at, name);
        if (order == 0) return;
        if (order > 0) break;
    }
    if (listing_bytes + bytes > kListing) gxb_fatal("DVD: more than %lu bytes of folder names in %s", kListing, listed);
    memmove(at + bytes, at, listing + listing_bytes - at);
    memcpy(at, name, bytes);
    listing_bytes += bytes;
}

void list_folders(const char* folder) {
    if (!listing) listing = static_cast<char*>(gxb_mem_take_pages("files", "folder names", GXB_POOL("files", kListing), GXB_MEM_CACHED));
    const u32 length = strlen(folder);
    memcpy(listed, folder, length + 1);
    listing_bytes = 0;
    u32 sector, offset, bytes;
    find_names(sector, offset, bytes);
    char piece[1024], path[256];
    u32 used = 0;
    for (; offset < bytes; offset += sizeof piece) {
        const u32 n = bytes - offset < sizeof piece ? bytes - offset : sizeof piece;
        gxb::dvd::read_now(sector, offset, piece, n);
        for (u32 i = 0; i < n; ++i) {
            if (used < sizeof path) path[used++] = piece[i];
            if (piece[i]) continue;
            path[sizeof path - 1] = '\0';
            used = 0;
            if (strncmp(path, folder, length) != 0 || path[length] != '/') continue;
            char* end = strchr(path + length + 1, '/');
            if (!end) continue;
            *end = '\0';
            GxbPackFile file;
            if (!gxb_pack_find(path, &file)) add_folder(path + length + 1);  // or it is an archive, and this a file in it
        }
    }
}

}  // namespace

namespace gxb::dvd {

bool file_of(s32 entry, File& file) {
    const Slot* slot = slot_of(entry);
    if (!slot) return false;
    file.sector = slot->sector & kSectorBits;
    file.size = slot->size;
    file.archive = (slot->sector & kArchive) != 0;
    return true;
}

void read_now(u32 sector, u32 offset, void* to, u32 size) {
    DVDCommandBlock block;
    block.state = DVD_STATE_END;
    start(&block, sector, offset, to, size, nullptr, 2);
    wait_for(&block);
}

}  // namespace gxb::dvd

extern "C" {

void DVDInit() {
    if (slots) return;
    if (!gxb_pack_is_open()) gxb_fatal("the game needs GALAXY.GXP");
    GxbPackInfo info;
    gxb_pack_info(&info);
    u32 count = 64;
    while (count < info.kept + info.kept / 8) count *= 2;
    slots = static_cast<Slot*>(gxb_mem_take_pages("files", "entry numbers", GXB_POOL("files", count * sizeof(Slot)), GXB_MEM_CACHED));
    for (u32 i = 0; i < count; ++i) slots[i] = Slot();
    slot_mask = count - 1;
    OSInitThreadQueue(&waiting);
    gxb_log("[dvd] %u files, %lu bytes for entry numbers", info.kept, count * static_cast<u32>(sizeof(Slot)));
}

s32 DVDConvertPathToEntrynum(const char* path) {
    GxbPackFile file;
    return gxb_pack_find(path, &file) ? number_of(file) : -1;
}

BOOL DVDFastOpen(s32 entry, DVDFileInfo* info) {
    const Slot* slot = slot_of(entry);
    if (!slot) return FALSE;
    info->startAddr = slot->sector & kSectorBits;
    info->length = slot->size;
    info->callback = nullptr;
    info->cb.state = DVD_STATE_END;
    return TRUE;
}

BOOL DVDOpen(const char* path, DVDFileInfo* info) { return DVDFastOpen(DVDConvertPathToEntrynum(path), info); }

BOOL DVDClose(DVDFileInfo* info) {
    DVDCancel(&info->cb);
    return TRUE;
}

BOOL DVDReadAsyncPrio(DVDFileInfo* info, void* to, s32 length, s32 offset, DVDCallback callback, s32 priority) {
    start_file(info, to, length, offset, callback, priority);
    return TRUE;
}

// Bytes, or -3 when another thread canceled it. The rounded length, as on the Wii, though nothing after the last sector was read.
s32 DVDReadPrio(DVDFileInfo* info, void* to, s32 length, s32 offset, s32 priority) {
    start_file(info, to, length, offset, nullptr, priority);
    return wait_for(&info->cb) < 0 ? -3 : length;
}

// Returns when the memory is the caller's again. A read that was just ending may still end well.
s32 DVDCancel(DVDCommandBlock* block) {
    const BOOL level = OSDisableInterrupts();
    while (busy(block)) {
        DVDCommandBlock** at = &first;
        while (*at && *at != block) at = &(*at)->next;
        Request* mine = nullptr;
        for (Request& request : requests) {
            if (request.block == block) mine = &request;
        }
        if (mine) {
            gxb_pack_cancel(&mine->read);
            OSSleepThread(&waiting);
        } else if (*at) {
            *at = block->next;
            finish(block, DVD_STATE_CANCELED);
        } else {
            block->state = DVD_STATE_END;  // a block that nobody ever opened, with whatever was in its memory
        }
    }
    OSRestoreInterrupts(level);
    return 0;
}

s32 DVDGetCommandBlockStatus(const DVDCommandBlock* block) { return *const_cast<const volatile s32*>(&block->state); }

s32 DVDGetDriveStatus() {
    for (const Request& request : requests) {
        if (request.block) return DVD_STATE_BUSY;
    }
    return DVD_STATE_END;
}

BOOL DVDOpenDir(const char* path, DVDDir* dir) {
    char folder[sizeof listed];
    while (*path == '/') ++path;
    u32 length = 0;
    for (; path[length]; ++length) {
        if (length + 1 == sizeof folder) return FALSE;
        folder[length] = static_cast<char>(path[length] >= 'A' && path[length] <= 'Z' ? path[length] + 32 : path[length]);
    }
    while (length && folder[length - 1] == '/') --length;
    folder[length] = '\0';
    if (!length) return FALSE;
    if (!listing || strcmp(folder, listed) != 0) list_folders(folder);
    dir->entryNum = 0;
    dir->location = 0;
    dir->next = listing_bytes;
    return listing_bytes != 0;
}

// Only folders. The files in them have to be asked for by name.
BOOL DVDReadDir(DVDDir* dir, DVDDirEntry* entry) {
    if (dir->location >= dir->next) return FALSE;
    entry->entryNum = 0;
    entry->isDir = TRUE;
    entry->name = listing + dir->location;
    dir->location += strlen(entry->name) + 1;
    return TRUE;
}

BOOL DVDCloseDir(DVDDir*) { return TRUE; }

// Nintendo's own archives (U8). Only the Korean version's ISBN screen has one, and it isn't built to run (nw4r's
// ArcResourceAccessor). The pack has none.
#define GXB_NO_ARC(result, name, arguments) \
    result name arguments { gxb_fatal(#name ": the pack has no U8 archives"); }
GXB_NO_ARC(BOOL, ARCInitHandle, (void*, ARCHandle*))
GXB_NO_ARC(s32, ARCConvertPathToEntrynum, (ARCHandle*, const char*))
GXB_NO_ARC(BOOL, ARCFastOpen, (ARCHandle*, s32, ARCFileInfo*))
GXB_NO_ARC(void*, ARCGetStartAddrInMem, (ARCFileInfo*))
GXB_NO_ARC(u32, ARCGetLength, (ARCFileInfo*))
GXB_NO_ARC(BOOL, ARCClose, (ARCFileInfo*))
GXB_NO_ARC(BOOL, ARCChangeDir, (ARCHandle*, const char*))
GXB_NO_ARC(BOOL, ARCOpenDir, (ARCHandle*, const char*, ARCDir*))
GXB_NO_ARC(BOOL, ARCReadDir, (ARCDir*, ARCDirEntry*))
GXB_NO_ARC(BOOL, ARCCloseDir, (ARCDir*))

}  // extern "C"

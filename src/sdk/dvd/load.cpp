// SPDX-License-Identifier: GPL-3.0-only
//
// Loads a file or an archive from the pack straight to where it stays (card S06). Called by the patches in FileRipper.cpp and
// JKRMemArchive.cpp; docs/prep-tool.md, "Archives", has the format.
//
// One block for each, from the heap the game chose: the list and the files for the CPU, then those for the GPU. The game's heaps are
// contiguous memory, which the GPU sees, so nothing has to go elsewhere, and the game frees everything at once when it frees the list.
//
// An archive is one read for each file, in the order of the pack. The next one is started on the pack's thread when one ends, so
// the game's thread sleeps until everything is there, and the disk never waits for it.
//
// What Yaz0 and Yay0 files were on the disc are plain reads here. Only the sequences in JaiSeq.arc are still Yaz0, and stay so in memory:
// gxbUnpackFile, which JKRArchive::readResource calls, unpacks the one that is going to play.
//
// Pictures that are in memory already aren't loaded again: shared.h.
//
// Memory: about 900 bytes of the calling thread's stack.
#include <Game/System/FileLoader.hpp>
#include <Game/Util/MemoryUtil.hpp>
#include <JSystem/JKernel/JKRArchive.hpp>
#include <JSystem/JKernel/JKRHeap.hpp>
#include <JSystem/JKernel/JKRSolidHeap.hpp>
#include <revolution.h>

#include <stddef.h>
#include <cstring>

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/pack.h"
#include "gxb/watchdog.h"
#include "sdk/dvd/archive.h"
#include "sdk/dvd/dvd.h"
#include "sdk/dvd/scene_files.h"
#include "sdk/dvd/shared.h"
#include "sdk/os/interrupt.h"

// The same list under the game's names.
#define GXB_SAME(theirs, ours, a, b) \
    static_assert(offsetof(JKRArchive::theirs, a) == offsetof(gxb::arc::ours, b) && sizeof(JKRArchive::theirs::a) == sizeof(gxb::arc::ours::b))
static_assert(sizeof(JKRArchive::RarcInfoBlock) == sizeof(gxb::arc::List) && sizeof(JKRArchive::SDIDirEntry) == sizeof(gxb::arc::Folder) &&
              sizeof(JKRArchive::SDIFileEntry) == sizeof(gxb::arc::Entry));
GXB_SAME(RarcInfoBlock, List, mMagic, magic);
GXB_SAME(RarcInfoBlock, List, mNrDirs, folder_count);
GXB_SAME(RarcInfoBlock, List, mNrFiles, entry_count);
GXB_SAME(RarcInfoBlock, List, mNrParts, part_count);
GXB_SAME(RarcInfoBlock, List, mRootName, root_name);
GXB_SAME(SDIDirEntry, Folder, mID, tag);
GXB_SAME(SDIDirEntry, Folder, mFirstFileIndex, first_entry);
GXB_SAME(SDIDirEntry, Folder, mNrFiles, entry_count);
GXB_SAME(SDIDirEntry, Folder, mWiiNrFiles, wii_count);
GXB_SAME(SDIFileEntry, Entry, mHash, name_hash);
GXB_SAME(SDIFileEntry, Entry, mNameOffset, name);
GXB_SAME(SDIFileEntry, Entry, mDataSize, size);
GXB_SAME(SDIFileEntry, Entry, mDirIndex, size);
GXB_SAME(SDIFileEntry, Entry, mFileData, data);
GXB_SAME(SDIFileEntry, Entry, mFileID, id);
GXB_SAME(SDIFileEntry, Entry, mFlag, attr);
#undef GXB_SAME

RequestFileInfo* gxbNextRequest();  // scene_files.cpp

// Null until gxbLoadProgramData, which FileRipper::setup calls as soon as there are heaps.
extern const u8 (*gxbStoryProgressTable)[1];
extern const u8 (*gxbPowerStarNumTable)[1];
extern const u8 (*gxbErrorMessageArchive)[1];

namespace {

using namespace gxb::arc;
using gxb::dvd::File;

constexpr u32 kPiece = 1024 * 1024;  // of a big file, so the watchdog hears of it and a cancel doesn't take long

// One file or archive on its way in. Lives on the stack of the thread that asked for it.
struct Load {
    GxbPackRead read;
    Load* next;            // in `loads`
    JKRHeap* heap;
    volatile bool cancel;
    bool ended;
    OSThreadQueue queue;   // the thread that asked
    Room room;
    Walk walk;
    Walk::File file;       // being read
    u32 done;              // bytes of it
    u32 files;
    unsigned long long bytes;
    const char* wrong;
    Pictures* mine;        // once an archive's list is there, if it has some: the reads stop, for borrow()
};
Load* loads;

uint32_t physical(const void* p) { return gxb_gpu_address(p); }

void read_ended(GxbPackRead* read);

void read_piece(Load& load) {
    GxbPackRead& read = load.read;
    read = GxbPackRead();
    const u32 left = load.file.size - load.done;
    read.sector = load.file.sector + (load.file.offset + load.done) / kSector;
    read.offset = (load.file.offset + load.done) % kSector;
    read.to = load.file.to + load.done;
    read.size = left < kPiece ? left : kPiece;
    read.priority = GXB_PACK_LOAD;
    read.done = read_ended;
    read.user = &load;
    gxb_pack_read(&read);
}

// Starts the next read. False: that was all, or something is wrong.
bool go_on(Load& load) {
    for (;;) {
        if (load.cancel) return false;
        if (load.done < load.file.size) {
            read_piece(load);
            return true;
        }
        ++load.files;
        load.bytes += load.file.size;
        if (load.file.list && !load.walk.enter(reinterpret_cast<List*>(load.file.to), load.file.size,
                                               load.file.sector + sectors_of(load.file.size))) {
            load.wrong = load.walk.wrong;
            return false;
        }
        load.done = 0;
        if (load.file.list && !load.mine && load.files == 1) {
            load.mine = pictures(reinterpret_cast<List*>(load.file.to), load.file.size);
            if (load.mine) {
                load.file = {};  // nothing is left of it; it is counted when the reads go on
                load.files = 0;
                return false;
            }
        }
        const Walk::Step step = load.walk.next(load.room, load.file);
        if (step == Walk::kEnd) return false;
        if (step == Walk::kBad) {
            load.wrong = load.walk.wrong;
            return false;
        }
    }
}

// An interrupt.
void wake(void* p) {
    Load& load = *static_cast<Load*>(p);
    load.ended = true;
    OSWakeupThread(&load.queue);
}

// On the pack's thread.
void read_ended(GxbPackRead* read) {
    Load& load = *static_cast<Load*>(read->user);
    gxb_watchdog_progress();
    if (read->state == GXB_PACK_DONE) load.done += read->size;
    else load.cancel = true;
    if (!go_on(load)) gxb_os_interrupt(wake, &load);  // from here on `load` may be gone
}

[[noreturn]] void damaged(const char* name, const char* wrong) { gxb_fatal("%s is damaged: %s. Copy the GALAXY files again", name, wrong); }

u8* take(const char* name, u32 bytes, u32 bytes_in_scene, int align, JKRHeap*& heap) {
    u8* block = gxb::dvd::take_for_scene(name, bytes, bytes_in_scene, align, heap);
    if (!block) {
        const u32 most = static_cast<u32>(heap->getMaxAllocatableSize(align < 0 ? -align : align));
        if (most < bytes) gxb_log("[load] %s needs %lu bytes, its heap has %lu", name, bytes, most);  // alloc() below names the heap and stops
        block = static_cast<u8*>(JKRHeap::alloc(bytes, align, heap));
        // One of the scene's two heaps may have left it to the other (beside.cpp), and borrowed pictures go by the heap that they are in
        if (block && gxb::dvd::life_of(heap) == gxb::dvd::kScene) heap = JKRHeap::findFromRoot(block);
    }
    if (!block) gxb_fatal("out of memory: %lu bytes for %s", bytes, name);
    if (!gxb_gpu_can_see(block)) gxb_fatal("%s went into memory that the GPU can't see: %p", name, block);
    return block;
}

// How much of an archive's pictures is there already. They are looked at before the memory is taken, a few at a time.
gxb::dvd::There look_at_pictures(const char* name, const List& head, const File& file, const JKRHeap* heap) {
    gxb::dvd::There there = {};
    const u32 end = names_end(head);
    if (end == file.size || gxb::dvd::life_of(heap) == gxb::dvd::kOther) return there;
    Picture some[20];
    for (u32 at = end + sizeof(Pictures); at < file.size;) {
        const u32 bytes = file.size - at < sizeof some ? file.size - at : sizeof some;
        gxb::dvd::read_now(file.sector + at / kSector, at % kSector, some, bytes);
        gxb::dvd::count_there(some, bytes / sizeof(Picture), heap, there);
        at += bytes;
    }
    // Later the whole list is checked. This much has to be right before
    if (there.for_files > head.gpu_size || there.for_scene > head.gpu_size) damaged(name, "its pictures are miscounted");
    return there;
}

// The disk needs nothing more from this load, and the CPU still does. Meanwhile the next file's first piece comes into the pack's buffer.
void read_next() {
    const RequestFileInfo* next = gxbNextRequest();
    GxbPackFile file;
    if (next && next->_0 != 2 && gxb_pack_find(next->mFileName, &file)) gxb_pack_soon(file.sector);
}

// `gpu`: the parts of a file that isn't in an archive, their addresses still sectors.
void* load_file(const char* name, const File& file, const GpuParts* parts, u8* to, JKRHeap* heap, bool from_front) {
    const uint64_t start = gxb_time_ns();
    GxbPackInfo before, after;
    gxb_pack_info(&before);
    if (!heap) heap = JKRHeap::sCurrentHeap;

    u32 cpu = round_up(file.size, kAlignCpu), gpu = 0;
    gxb::dvd::There there = {};
    if (file.archive) {
        List head = {};
        gxb::dvd::read_now(file.sector, 0, &head, file.size < sizeof head ? file.size : sizeof head);
        if (const char* wrong = check_head(head, file.size)) damaged(name, wrong);
        cpu += head.cpu_size;
        gpu = head.gpu_size;
        there = look_at_pictures(name, head, file, heap);
        if (to) gxb_fatal("%s is an archive and can't go into memory that the game chose", name);
    }
    for (int i = 0; parts && i < kPartKinds; ++i) {
        if (parts->size[i]) gpu += room_for(parts->size[i], kAlignGpu);
    }
    u32 bytes = gpu ? round_up(cpu, kAlignGpu) + gpu : cpu;
    const int align = gpu ? 128 : 32;
    u8* block = to ? to : take(name, bytes ? bytes - there.for_files : 32, bytes ? bytes - there.for_scene : 32, from_front ? align : -align, heap);
    const u32 saved = heap == MR::getSceneHeapGDDR3() ? there.for_scene : there.for_files;
    gpu -= saved, bytes -= saved;
    if (parts && to) gxb_fatal("%s has parts for the GPU and can't go into memory that the game chose", name);

    Load load = {};
    load.heap = heap;
    load.room = {block, block + cpu, block + bytes - gpu, block + bytes};
    load.file = {file.sector, file.size, block, file.archive};
    load.room.cpu += file.archive ? round_up(file.size, kAlignCpu) : cpu;
    u32 borrowed = 0, borrowed_bytes = 0;
    OSInitThreadQueue(&load.queue);
    gxb_watchdog_loading(1);
    BOOL level = OSDisableInterrupts();
    load.next = loads;
    loads = &load;
    if (go_on(load)) {
        while (!load.ended) OSSleepThread(&load.queue);
    }
    if (load.mine && !load.cancel) {
        borrowed = gxb::dvd::borrow(load.mine, heap, borrowed_bytes);
        if (borrowed_bytes < saved) gxb_fatal("%s: pictures of other archives went while it was loaded", name);
        load.ended = false;
        if (go_on(load)) {
            while (!load.ended) OSSleepThread(&load.queue);
        }
    }
    Load** at = &loads;
    while (*at != &load) at = &(*at)->next;
    *at = load.next;
    OSRestoreInterrupts(level);

    const char* wrong = load.wrong;
    if (!parts) read_next();
    if (!wrong && !load.cancel && file.archive) wrong = fill_archive(reinterpret_cast<List*>(block), file.size, physical);
    if (!wrong && !load.cancel && parts) {
        u8* part = block + bytes - gpu;
        GpuParts there = *parts;
        for (int i = 0; i < kPartKinds; ++i) {
            if (!parts->size[i]) continue;
            gxb::dvd::read_now(parts->at[i], 0, part, parts->size[i]);
            there.at[i] = physical(part);
            part += room_for(parts->size[i], kAlignGpu);
            load.bytes += parts->size[i];
        }
        read_next();
        wrong = fill_file(block, file.size, there);
    }
    gxb_watchdog_loading(0);
    if (wrong) damaged(name, wrong);
    if (load.cancel) {
        gxb_log("[load] %s: given up", name);
        gxb::dvd::forget(block, bytes);
        if (!to) JKRHeap::free(block, heap);
        return nullptr;
    }
    if (load.mine) gxb::dvd::lend(load.mine, heap);
    gxb_pack_info(&after);
    gxb_log("[load] %s: %llu bytes in %lu files, %u disk reads, %u ms", name, load.bytes, load.files, after.disk_reads - before.disk_reads,
            static_cast<unsigned>((gxb_time_ns() - start) / 1000000u));
    if (borrowed) gxb_log("[load] %s: %lu pictures were there already, %lu bytes", name, borrowed, borrowed_bytes);
    // One line about the disk for a stage or the start, when the last file is there, and none for a few files in between
    static u32 many;
    if (++many >= 20 && !gxbNextRequest()) many = 0, gxb_pack_report(name);
    return block;
}

const u8 (*program_data(const char* name, JKRHeap* heap))[1];

}  // namespace

// `to` null: takes memory from `heap`, or the current one, at its front or its end. Null: the load was cancelled, or the pack has no
// such file, which is logged.
void* gxbLoadFile(const char* path, u8* to, JKRHeap* heap, bool from_front) {
    GxbPackFile found;
    if (!gxb_pack_find(path, &found)) {
        gxb_log("[load] %s isn't in the pack", path);
        return nullptr;
    }
    File file;
    gxb::dvd::file_of(DVDConvertPathToEntrynum(path), file);
    GpuParts parts = {};
    bool any = false;
    if (!file.archive) {
        char name[272];
        const u32 length = strlen(path);
        for (int i = 0; i < kPartKinds && length + 10 <= sizeof name; ++i) {
            memcpy(name, path, length);
            name[length] = '/';
            strcpy(name + length + 1, kPartNames[i]);
            GxbPackFile part;
            if (!gxb_pack_find(name, &part) || !part.size) continue;
            parts.at[i] = part.sector;
            parts.size[i] = part.size;
            any = true;
        }
    }
    return load_file(path, file, any ? &parts : nullptr, to, heap, from_front);
}

// An archive by its entry number, for JKRArchive::mount.
void* gxbLoadArchive(s32 entry, JKRHeap* heap, bool from_front) {
    File file;
    if (!gxb::dvd::file_of(entry, file)) return nullptr;
    char name[24] = "archive ";
    char digits[12];
    int n = 0;
    for (s32 rest = entry; rest || !n; rest /= 10) digits[n++] = static_cast<char>('0' + rest % 10);
    for (int i = 0; i < n; ++i) name[8 + i] = digits[n - 1 - i];
    if (!file.archive) damaged(name, "it isn't an archive");
    return load_file(name, file, nullptr, nullptr, heap, from_front);
}

// A file that lies packed in an archive in memory, on the calling thread: for a sequence JAudio2's DVD thread. The bytes written, at most
// `room`, or 0 if it is damaged; JAudio2 then plays nothing.
u32 gxbUnpackFile(const void* packed, u32 size, void* to, u32 room) {
    const u32 written = gxb::arc::unpack(static_cast<const u8*>(packed), size, static_cast<u8*>(to), room);
    if (!written) gxb_log("[load] a packed file of %lu bytes at %p is damaged", static_cast<unsigned long>(size), packed);
    return written;
}

// Ends the loads that go into a heap, soon; gxbLoadFile then returns null. The scene they were for is about to go.
void gxbLoadCancel(const JKRHeap* heap) {
    const BOOL level = OSDisableInterrupts();
    for (Load* load = loads; load; load = load->next) {
        if (load->heap != heap) continue;
        load->cancel = true;  // first: a read may be ending right now, and then the next one isn't started
        gxb_pack_cancel(&load->read);
    }
    OSRestoreInterrupts(level);
}

// What the Wii's program had in itself (docs/model-format.md, "Program data").
void gxbLoadProgramData(JKRHeap* heap) {
    gxbStoryProgressTable = program_data("programdata/storyprogresstable.bcsv", heap);
    gxbPowerStarNumTable = program_data("programdata/powerstarnumtable.bcsv", heap);
    gxbErrorMessageArchive = program_data("programdata/errormessagearchive.arc", heap);
}

namespace {

const u8 (*program_data(const char* name, JKRHeap* heap))[1] {
    const void* data = gxbLoadFile(name, nullptr, heap, true);
    if (!data) gxb_fatal("%s is missing. Make the GALAXY files again", name);
    return static_cast<const u8(*)[1]>(data);
}

}  // namespace

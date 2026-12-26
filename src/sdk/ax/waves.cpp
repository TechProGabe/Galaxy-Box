// SPDX-License-Identifier: GPL-3.0-or-later
//
// The samples of a scene (A04). The Wii had 14 MB for them, and loaded files of samples whole: some for good, some for each scene.
// Here there are 2.7 MB. So the game keeps its own scheme, with addresses in a memory of 48 MB that doesn't exist: loading a file
// only says where in the pack the samples of a range of addresses are. The sample memory is a cache of single waves behind it.
//
// - When a file is added, its waves are read ahead, up to the size for which all files that the scene has together fit. While that is
//   all of them, everything is there before the scene begins, as on the Wii.
// - Any other wave is read when a note first asks for it. The note waits for it, about as long as the disk needs for a seek.
// - To make room, waves that no file of the scene has go first, then long ones that weren't used for a while. A wave that a voice still
//   plays never goes, whatever the game does with its file.
// - Waves stay when their file is dropped, until the room is needed: the next scene often has the same file.
//
// Everything but gxbWavesAdd(), Remove() and Busy() runs on the audio thread, and nothing interrupts that one except interrupts.
#include "gxb/game_audio.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/pack.h"
#include "sdk/ax/aram.h"
#include "sdk/ax/waves.h"

#include "JSystem/JAudio2/JASAiCtrl.hpp"
#include "JSystem/JAudio2/JASCriticalSection.hpp"
#include "JSystem/JAudio2/JASWaveArcLoader.hpp"
#include "JSystem/JAudio2/JASWaveInfo.hpp"
#include <revolution/dvd.h>

namespace {

constexpr u32 kRoomStart = GXB_ARAM_RESERVED, kRoomEnd = GXB_ARAM_STREAMS;
constexpr u32 kRoom = kRoomEnd - kRoomStart;
constexpr u32 kLine = 32;
constexpr u32 kPiece = 32 * 1024;       // one read
constexpr u32 kMostAtOnce = kPiece;     // several waves in one go: the next go is then right behind it on the disk, and no seek in between

// --- the files -------------------------------------------------------------------------------------------------------------------------

struct File {
    JASWaveArc* arc;  // null: free
    u32 base, bytes, sector;
    u32 next;         // the first wave that wasn't looked at yet, while `busy`
    u16 jobs;         // under way
    bool busy, told;
};
constexpr int kFiles = 64;  // the game has 48 banks, and up to 20 of them at once
File files[kFiles];
bool plan_is_old;
u32 longest_ahead;          // longer waves aren't read ahead
bool started_over;          // for this plan
u32 no_place;               // waves of the plan for which there was no stretch long enough, between those that voices still play

u32 wave_bytes(const JASWaveInfo& w) { return gxbAdpcmBytes(static_cast<u32>(w.mLoopFlags ? w.mSampleLoopEnd : w.mSampleCount)); }

// Offsets and lengths come from the pack.
bool inside(const File& file, u32 offset, u32 bytes) { return bytes && offset % 4 == 0 && offset < file.bytes && bytes <= file.bytes - offset; }

// --- the slots -------------------------------------------------------------------------------------------------------------------------
// One for each wave in memory, in a list by address and in another by what they hold.

constexpr u16 kNone = 0xFFFF;
constexpr int kSlots = 1536;
struct Slot {
    u32 sector, offset;  // the file, and the place in it
    u32 address, bytes;
    u32 used;            // the step in which it was last asked for, or in which reading it failed
    u16 before, after;   // by address
    u16 same_hash;       // also the list of free ones
    u16 users;
    u8 state;            // WaveState
    bool loading;        // also when its beginning is there already
    bool wanted;         // a file of the scene has it
};
Slot wave_slots[kSlots];
constexpr u32 kHash = 1024;
u16 by_hash[kHash];
u16 free_slot, first_slot = kNone, last_slot = kNone;
bool ready;

u32 step() { return JASDriver::getSubFrameCounter(); }
u32 hash(u32 sector, u32 offset) { return (sector * 0x9E3779B1u ^ offset * 0x85EBCA6Bu) >> 22; }
static_assert(kHash == 1u << (32 - 22));

void prepare() {
    ready = true;
    for (u16& at : by_hash) at = kNone;
    for (int i = 0; i < kSlots; ++i) wave_slots[i].same_hash = i + 1 < kSlots ? static_cast<u16>(i + 1) : kNone;
}

u16 find(u32 sector, u32 offset, u32 bytes) {
    for (u16 i = by_hash[hash(sector, offset)]; i != kNone; i = wave_slots[i].same_hash) {
        if (wave_slots[i].sector == sector && wave_slots[i].offset == offset && wave_slots[i].bytes >= bytes) return i;
    }
    return kNone;
}

void remove(u16 number) {
    Slot& slot = wave_slots[number];
    u16* at = &by_hash[hash(slot.sector, slot.offset)];
    while (*at != number) at = &wave_slots[*at].same_hash;
    *at = slot.same_hash;
    (slot.before == kNone ? first_slot : wave_slots[slot.before].after) = slot.after;
    (slot.after == kNone ? last_slot : wave_slots[slot.after].before) = slot.before;
    slot.same_hash = free_slot;
    free_slot = number;
}

// Behind `before` in memory. There is a free one.
u16 insert(u16 before, u32 address, u32 sector, u32 offset, u32 bytes) {
    const u16 number = free_slot;
    Slot& slot = wave_slots[number];
    free_slot = slot.same_hash;
    slot = {};
    slot.sector = sector, slot.offset = offset, slot.address = address, slot.bytes = bytes;
    slot.before = before;
    slot.after = before == kNone ? first_slot : wave_slots[before].after;
    (before == kNone ? first_slot : wave_slots[before].after) = number;
    (slot.after == kNone ? last_slot : wave_slots[slot.after].before) = number;
    u16& head = by_hash[hash(sector, offset)];
    slot.same_hash = head;
    head = number;
    slot.used = step();
    return number;
}

// --- making room ------------------------------------------------------------------------------------------------------------------------

// What it costs to lose a wave. 0: it must stay. For reading ahead only what no file of the scene has may go.
u32 worth(const Slot& slot, bool ahead) {
    if (slot.users || slot.loading) return 0;
    if (!slot.wanted) return slot.bytes;
    if (ahead) return 0;
    const u32 recent = step() - slot.used < 4000 ? 4 : 1;  // 10 s
    return slot.bytes * (slot.bytes > longest_ahead ? 8 : 64) * recent;
}

u32 up(u32 address) { return (address + kLine - 1) & ~(kLine - 1); }

// Finds the cheapest stretch of memory and empties it. `before` is then the slot in front of it. 0: there is none.
u32 make_room(u32 bytes, bool ahead, u16& before) {
    u32 best_cost = 0xFFFFFFFF, best_size = 0xFFFFFFFF, best = 0;
    u16 best_before = kNone;
    // `end` is the first slot that stays. Both ends only ever move up, so each slot is looked at twice.
    u16 start = kNone, end = first_slot;
    u32 cost = 0;
    for (;;) {
        const u32 from = up(start == kNone ? kRoomStart : wave_slots[start].address + wave_slots[start].bytes);
        const u32 to = end == kNone ? kRoomEnd : wave_slots[end].address & ~(kLine - 1);
        if (to >= from && to - from >= bytes) {
            if (cost < best_cost || (cost == best_cost && to - from < best_size)) best_cost = cost, best_size = to - from, best = from, best_before = start;
            // One less at the front.
            start = start == kNone ? first_slot : wave_slots[start].after;
            if (start == kNone) break;
            if (start == end) end = wave_slots[end].after, cost = 0;
            else cost -= worth(wave_slots[start], ahead);
            continue;
        }
        if (end == kNone) break;
        const u32 more = worth(wave_slots[end], ahead);
        if (!more || cost > 0xE0000000) {
            start = end, cost = 0;
            end = wave_slots[end].after;
        } else {
            cost += more;
            end = wave_slots[end].after;
        }
    }
    if (!best) return 0;
    before = best_before;
    for (;;) {
        const u16 next = before == kNone ? first_slot : wave_slots[before].after;
        if (next == kNone || wave_slots[next].address >= best + bytes) return best;
        remove(next);
    }
}

// So many slots, by dropping what nobody wants, or else what is worth least.
bool slots_left(u32 count, bool ahead) {
    u32 free = 0;
    for (u16 i = free_slot; i != kNone && free < count; i = wave_slots[i].same_hash) ++free;
    while (free < count) {
        u16 victim = kNone;
        u32 least = 0xFFFFFFFF;
        for (u16 i = first_slot; i != kNone; i = wave_slots[i].after) {
            const u32 cost = worth(wave_slots[i], ahead);
            if (cost && cost < least) least = cost, victim = i;
        }
        if (victim == kNone) return false;
        remove(victim);
        ++free;
    }
    return true;
}

// --- reading ------------------------------------------------------------------------------------------------------------------------------
// Through buffers of whole sectors, and from there past the CPU's cache into the sample memory. In pieces, so that a long wave needs no
// long buffer; its note can begin when the first piece is there, because the disk is many times faster than any note. All of them go
// before the game's loads: a scene has to wait for both anyway, and behind files of megabytes each piece would wait for seconds. The
// music isn't in danger, it only ever has three pieces in front of it.

constexpr u32 kSector = 2048;
constexpr int kJobs = 3, kJobsAhead = 2;  // one is always left for notes
alignas(512) u8 wave_buffers[kJobs][kPiece + kSector];
struct Job {
    GxbPackRead read;
    u16 first;           // its slots lie one behind the other, and so do their waves in the file
    u16 count;           // 0: free
    s16 file;            // that waits for it; -1: a note does
    u32 bytes, done;     // of all of them
    u32 piece;           // under way
} jobs[kJobs];

struct Numbers {
    u32 notes, late, missed, read_kb, broken;
    u32 worst;  // steps
} now;

Job* free_job(bool ahead) {
    int used = 0;
    Job* found = nullptr;
    for (Job& job : jobs) {
        if (job.count) ++used;
        else found = &job;
    }
    return ahead && used >= kJobsAhead ? nullptr : found;
}

void next_piece(Job& job) {
    const Slot& slot = wave_slots[job.first];
    const u32 from = slot.offset + job.done, skip = from % kSector;
    job.piece = job.bytes - job.done < kPiece ? job.bytes - job.done : kPiece;
    job.read = {};
    job.read.sector = slot.sector + from / kSector;
    job.read.to = wave_buffers[&job - jobs];
    job.read.size = (skip + job.piece + kSector - 1) & ~(kSector - 1);
    job.read.priority = GXB_PACK_STREAM;
    job.read.may_fail = 1;
    gxb_pack_read(&job.read);
}

void begin(Job& job, u16 first, u16 count, s16 file, u32 bytes) {
    job.first = first, job.count = count, job.file = file, job.bytes = bytes, job.done = 0;
    u16 number = first;
    for (u16 i = 0; i < count; ++i) {
        wave_slots[number].state = kWaveComing;
        wave_slots[number].loading = true;
        number = wave_slots[number].after;
    }
    // What a note could reach before it is read.
    if (count == 1 && bytes > kPiece) gxbAramClear(wave_slots[first].address + kPiece, bytes - kPiece);
    next_piece(job);
}

void finish(Job& job, bool good) {
    u16 number = job.first;
    for (u16 i = 0; i < job.count; ++i) {
        Slot& slot = wave_slots[number];
        slot.state = good ? kWaveThere : kWaveBroken;
        slot.loading = false;
        slot.used = step();
        number = slot.after;
    }
    if (!good && now.broken++ < 8) {
        gxb_log("audio: %u waves at sector %u can't be read. They are silent", job.count, job.read.sector);
    }
    if (job.file >= 0 && files[job.file].jobs) --files[job.file].jobs;
    job.count = 0;
}

void look_at_jobs() {
    for (Job& job : jobs) {
        if (!job.count) continue;
        const int state = __atomic_load_n(&job.read.state, __ATOMIC_ACQUIRE);
        if (state == GXB_PACK_WAITING) continue;
        if (state != GXB_PACK_DONE) {
            finish(job, false);
            continue;
        }
        const Slot& slot = wave_slots[job.first];
        gxbAramWrite(slot.address + job.done, wave_buffers[&job - jobs] + (slot.offset + job.done) % kSector, job.piece);
        job.done += job.piece;
        now.read_kb += job.read.size / 1024;
        if (job.done == job.bytes) {
            finish(job, true);
        } else {
            if (job.count == 1) wave_slots[job.first].state = kWaveThere;
            next_piece(job);
        }
    }
}

// --- a scene --------------------------------------------------------------------------------------------------------------------------------

// Up to which length the waves of all files fit together. If not all do, a quarter of the room stays for the others.
void make_plan() {
    plan_is_old = started_over = false;
    no_place = 0;
    // Also the files that were there before: a scene that doesn't fit can have pushed some of their waves out.
    for (File& file : files) file.next = 0, file.busy = file.arc != nullptr;
    constexpr int kSizes = 40;  // from 512 bytes on, four steps from one power of two to the next
    static u32 sum[kSizes];
    __builtin_memset(sum, 0, sizeof sum);
    const auto top = [](int i) { return (512u + 128u * static_cast<u32>(i & 3)) << (i >> 2); };
    u32 all = 0;
    for (const File& file : files) {
        const u32 count = file.arc ? file.arc->gxbWaveCount() : 0;
        u32 last = 0xFFFFFFFF;
        for (u32 i = 0; i < count; ++i) {
            const JASWaveInfo& wave = *file.arc->gxbWave(i);
            const u32 bytes = wave_bytes(wave);
            if (static_cast<u32>(wave.mAWStartOffs) == last) continue;  // two names for one wave
            last = static_cast<u32>(wave.mAWStartOffs);
            all += bytes;
            int size = 0;
            while (size + 1 < kSizes && bytes > top(size)) ++size;
            sum[size] += bytes;
        }
    }
    longest_ahead = 0xFFFFFFFF;
    if (all <= kRoom - kRoom / 32) return;  // a little is lost between them
    u32 total = 0;
    for (int i = 0; i < kSizes; ++i) {
        total += sum[i];
        if (total > kRoom / 4 * 3) {
            longest_ahead = i ? top(i - 1) : 0;
            return;
        }
    }
}

void start_over() {
    started_over = true;
    for (u16 i = first_slot; i != kNone;) {
        const u16 next = wave_slots[i].after;
        if (!wave_slots[i].users && !wave_slots[i].loading) remove(i);
        i = next;
    }
    for (File& file : files) file.next = 0, file.busy = file.arc != nullptr;
}

// Waves that follow each other in the file, that are to be there and aren't.
bool read_ahead(File& file) {
    const u32 count = file.arc->gxbWaveCount();
    const auto wants = [&](u32 i) {
        const JASWaveInfo& wave = *file.arc->gxbWave(i);
        const u32 bytes = wave_bytes(wave), offset = static_cast<u32>(wave.mAWStartOffs);
        return inside(file, offset, bytes) && bytes <= longest_ahead && bytes <= kRoom / 2 && find(file.sector, offset, bytes) == kNone;
    };
    for (; file.next < count; ++file.next) {
        if (wants(file.next)) break;
    }
    if (file.next == count) return false;
    Job* const job = free_job(true);
    if (!job) return true;

    const u32 start = static_cast<u32>(file.arc->gxbWave(file.next)->mAWStartOffs);
    u32 waves = 1, bytes = wave_bytes(*file.arc->gxbWave(file.next));
    while (file.next + waves < count && waves < 64) {
        const u32 i = file.next + waves;
        if (static_cast<u32>(file.arc->gxbWave(i)->mAWStartOffs) != start + bytes || !wants(i) || bytes + wave_bytes(*file.arc->gxbWave(i)) > kMostAtOnce) break;
        bytes += wave_bytes(*file.arc->gxbWave(i));
        ++waves;
    }
    u16 before = kNone;
    u32 address = 0;
    if (slots_left(waves, true)) {
        while (!(address = make_room(bytes, true, before)) && waves > 1) {
            waves = (waves + 1) / 2;
            bytes = 0;
            for (u32 i = 0; i < waves; ++i) bytes += wave_bytes(*file.arc->gxbWave(file.next + i));
        }
    }
    if (!address) {
        // Full, or in too many pieces, which waves of the last scene that stayed can lead to. Once, everything is laid out anew.
        if (started_over) ++file.next, ++no_place;  // this one comes when a note asks for it
        else start_over();
        return true;
    }
    u16 first = kNone;
    for (u32 i = 0; i < waves; ++i) {
        const JASWaveInfo& wave = *file.arc->gxbWave(file.next + i);
        const u32 offset = static_cast<u32>(wave.mAWStartOffs);
        before = insert(before, address + (offset - start), file.sector, offset, wave_bytes(wave));
        wave_slots[before].wanted = true;
        if (first == kNone) first = before;
    }
    file.next += waves;
    ++file.jobs;
    begin(*job, first, static_cast<u16>(waves), static_cast<s16>(&file - files), bytes);
    return true;
}

void tell_scene() {
    u32 count = 0, all = 0, there = 0, longest = 0;
    for (const File& file : files) {
        if (file.arc) ++count, all += file.bytes;
    }
    for (u16 i = first_slot; i != kNone; i = wave_slots[i].after) {
        if (!wave_slots[i].wanted) continue;
        there += wave_slots[i].bytes;
        if (wave_slots[i].bytes > longest) longest = wave_slots[i].bytes;
    }
    gxb_log("[audio] waves: %u files with %u KB, %u KB of them are there, room for %u KB. %s", count, all / 1024, there / 1024, kRoom / 1024,
            longest_ahead == 0xFFFFFFFF ? "All fit" : "The long ones come when they are played");
    if (no_place) gxb_log("[audio] waves: %u found no place yet, sounds of the last scene are in between. They come when they are played", no_place);
}

}  // namespace

void gxbWavesAdd(JASWaveArc* arc) {
    DVDFileInfo info;
    if (!DVDFastOpen(arc->mEntryNum, &info)) return;
    JASCriticalSection critical;
    if (!ready) prepare();
    for (File& file : files) {
        if (file.arc) continue;
        file = {};
        file.arc = arc;
        file.base = static_cast<u32>(reinterpret_cast<uintptr_t>(arc->getHeap()->getBase()));
        file.bytes = info.length, file.sector = info.startAddr;
        file.busy = true;
        for (u16 i = first_slot; i != kNone; i = wave_slots[i].after) wave_slots[i].wanted |= wave_slots[i].sector == file.sector;
        plan_is_old = true;
        return;
    }
    GXB_LOG_ONCE("audio: too many wave files at once");
}

void gxbWavesRemove(JASWaveArc* arc) {
    JASCriticalSection critical;
    for (File& file : files) {
        if (file.arc != arc) continue;
        for (Job& job : jobs) {
            if (job.count && job.file == &file - files) job.file = -1;  // what still comes in is kept as long as there is room
        }
        for (u16 i = first_slot; i != kNone; i = wave_slots[i].after) {
            if (wave_slots[i].sector == file.sector) wave_slots[i].wanted = false;
        }
        file = {};
        plan_is_old = true;
    }
}

bool gxbWavesBusy(const JASWaveArc* arc) {
    JASCriticalSection critical;
    for (const File& file : files) {
        if (file.arc == arc) return file.busy;
    }
    return false;
}

WaveKey gxbWaveFind(unsigned address, unsigned bytes) {
    for (const File& file : files) {
        if (!file.arc || address < file.base || address - file.base >= file.bytes) continue;
        const u32 offset = address - file.base;
        if (!inside(file, offset, bytes) || bytes > kRoom / 2) continue;
        // The game can begin a note up to 40 ms after it looked up the address, when it first has to end another. If the scene changed in
        // between, the address is somewhere in another file, and that would be noise.
        const u32 count = file.arc->gxbWaveCount();
        for (u32 i = 0; i < count; ++i) {
            const JASWaveInfo& wave = *file.arc->gxbWave(i);
            if (static_cast<u32>(wave.mAWStartOffs) == offset && wave_bytes(wave) == bytes) return {static_cast<unsigned>(file.sector), static_cast<unsigned>(offset), bytes};
        }
    }
    return {};
}

int gxbWaveTake(const WaveKey& wave) {
    if (!wave.bytes) return kWaveUnknown;
    const u32 sector = wave.sector, offset = wave.offset, bytes = wave.bytes;
    ++now.notes;
    u16 number = find(sector, offset, bytes);
    if (number != kNone) {
        Slot& slot = wave_slots[number];
        if (slot.state != kWaveBroken) {
            slot.used = step();
            ++slot.users;
            return number;
        }
        if (slot.users || step() - slot.used < 4000) return kWaveUnknown;  // tried again after 10 s, not for every note
        remove(number);
    }
    Job* const job = free_job(false);
    u16 before = kNone;
    if (!job || !slots_left(1, false)) return --now.notes, kWaveNoRoom;
    const u32 place = make_room(bytes, false, before);
    if (!place) return --now.notes, kWaveNoRoom;
    number = insert(before, place, sector, offset, bytes);
    for (const File& file : files) wave_slots[number].wanted |= file.arc && file.sector == sector;
    ++wave_slots[number].users;
    begin(*job, number, 1, -1, bytes);
    return number;
}
void gxbWaveShare(int slot) { ++wave_slots[slot].users; }
void gxbWaveLeave(int slot) { --wave_slots[slot].users; }
WaveState gxbWaveState(int slot) { return static_cast<WaveState>(wave_slots[slot].state); }
unsigned gxbWavePlace(int slot) { return wave_slots[slot].address; }

void gxbWaveWasLate(unsigned steps) {
    ++now.late;
    if (steps > now.worst) now.worst = steps;
}
void gxbWaveMissed() { ++now.missed; }

void gxbWavesWork() {
    if (!ready) return;
    look_at_jobs();
    bool busy = false;
    for (File& file : files) busy |= file.arc && file.busy;
    if (!busy && !plan_is_old) return;  // a stage can also have no files of its own
    if (plan_is_old) make_plan();
    busy = false;
    for (File& file : files) {
        if (!file.arc || !file.busy) continue;
        // Two pieces of 32 KB in a round is more than the disk can do.
        if (!read_ahead(file) && !file.jobs) file.busy = false;
        busy |= file.busy;
    }
    if (!busy) tell_scene();
}

void gxbWavesReport() {
    if (!now.notes) return;
    gxb_log("[audio] waves: notes=%u late=%u late_most_ms=%u missed=%u read_kb=%u broken=%u", now.notes, now.late, now.worst * 5 / 2, now.missed, now.read_kb,
            now.broken);
    now = {};
}

const GxbWaveStats& gxbWaveStats() {
    static GxbWaveStats out;
    out = {now.notes, now.late, now.missed, now.read_kb, now.broken, now.worst * 5 / 2, 0, 0, 0, no_place};
    for (u16 i = first_slot; i != kNone; i = wave_slots[i].after) out.there += wave_slots[i].bytes, out.used += wave_slots[i].users, ++out.waves;
    return out;
}

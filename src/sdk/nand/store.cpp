// SPDX-License-Identifier: GPL-3.0-only
#include "sdk/nand/store.h"

#include "gxb/log.h"

extern "C" {
int memcmp(const void*, const void*, __SIZE_TYPE__);
void* memcpy(void*, const void*, __SIZE_TYPE__);
}

namespace gxb::save {
namespace {

#define GXB_EACH(end) {GXB_SAVE_FOLDER "\\1" end, GXB_SAVE_FOLDER "\\2" end, GXB_SAVE_FOLDER "\\3" end, GXB_SAVE_FOLDER "\\4" end}
const char* const kFolders[kSlots] = GXB_EACH("");
const char* const kFiles[kSlots] = GXB_EACH("\\GameData.bin");
constexpr char kNameFile[] = GXB_SAVE_FOLDER "\\SaveMeta.xbx";
constexpr char kPictureFile[] = GXB_SAVE_FOLDER "\\SaveImage.xbx";
constexpr char kTitleFile[] = GXB_SAVE_TITLE "\\TitleMeta.xbx";

constexpr unsigned kTries = 3;  // a read that failed once may work the next time
constexpr unsigned kSlotRoom = kSlotBytes + 16 * 1024;

struct alignas(kSector) Page {
    unsigned char bytes[kPage];
};

unsigned sectors(unsigned bytes) { return (bytes + kSector - 1) / kSector * kSector; }

Status status_of(Disk result) { return result == Disk::kOk ? Status::kOk : result == Disk::kFull ? Status::kFull : Status::kDrive; }

unsigned header_crc(const Header& header) { return crc32(0, &header, sizeof header - sizeof header.crc); }

// True as well when the drive doesn't say: only a clear no counts as missing.
bool exists(const char* path) {
    File file;
    unsigned bytes = 0;
    const Disk opened = disk_open(path, false, file, bytes);
    if (opened == Disk::kOk) disk_close(file);
    return opened == Disk::kOk ? bytes != 0 : opened != Disk::kMissing;
}

bool read_page(File file, unsigned at, void* to, unsigned bytes) {
    for (unsigned i = 0; i < kTries; ++i) {
        if (disk_read(file, at, to, bytes) == Disk::kOk) return true;
    }
    return false;
}

Disk put_name(const char* path, const wchar_t* tag) {
    wchar_t text[40] = L"\xFEFF";
    unsigned length = 1;
    const wchar_t* const parts[] = {tag, kSaveName, L"\r\n"};
    for (const wchar_t* part : parts) {
        while (*part) text[length++] = *part++;
    }
    return disk_put(path, text, length * 2);
}

// A packed Direct3D resource, see save_image.py.
Disk put_picture() {
    static const unsigned blocks[512] = {
#include "sdk/nand/save_image.inc"
    };
    unsigned file[1024] = {0x30525058, sizeof file, 2048, 0x00040001, 0, 0, 0x06610C29, 0, 0xFFFFFFFF};
    memcpy(file + 512, blocks, sizeof blocks);
    return disk_put(kPictureFile, file, sizeof file);
}

}  // namespace

unsigned crc32(unsigned crc, const void* data, unsigned bytes) {
    static const unsigned table[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
                                       0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
    crc = ~crc;
    for (const unsigned char* at = static_cast<const unsigned char*>(data); bytes; --bytes) {
        crc ^= *at++;
        crc = crc >> 4 ^ table[crc & 15];
        crc = crc >> 4 ^ table[crc & 15];
    }
    return ~crc;
}

void Store::look_at(int index) {
    Slot& slot = slots_[index];
    slot = {kMissing, 0, 0, 0, 0};
    File file;
    unsigned size;
    const Disk opened = disk_open(kFiles[index], false, file, size);
    if (opened != Disk::kOk) {
        if (opened != Disk::kMissing) slot.state = kSilent;
        return;
    }
    alignas(kSector) Header header;
    const bool fits = size == kSlotBytes;
    const bool read = fits && read_page(file, 0, &header, sizeof header);
    disk_close(file);
    if (!fits) return;
    if (!read) {
        slot.state = kSilent;
        return;
    }
    unsigned any = 0;
    for (unsigned i = 0; i < sizeof header / 4; ++i) any |= reinterpret_cast<const unsigned*>(&header)[i];
    if (!any) {
        slot.state = kEmpty;
    } else if (header.magic != kMagic || header.crc != header_crc(header)) {
        slot.state = kBad;
    } else {
        slot = {kGood, header.number, header.bytes, header.data_crc, header.lost};
        if (header.needs > kVersion) slot.state = kLater;
        else if (header.state == kWriting) slot.state = kCut;
        else if (header.state != kWhole || header.bytes > kMostBytes) slot.state = kBad;
        else if (!header.bytes) slot.state = kGone;
        if (header.number > highest_) highest_ = header.number;
    }
}

// Reads the slot's data, to `to` if that is given.
bool Store::check(int index, void* to) {
    const Slot& slot = slots_[index];
    File file;
    unsigned size;
    if (disk_open(kFiles[index], false, file, size) != Disk::kOk) return false;
    bool good = false;
    for (unsigned i = 0; i < kTries && !good; ++i) {
        Page page;
        unsigned crc = 0, at = 0;
        while (at < slot.bytes) {
            const unsigned part = slot.bytes - at < kPage ? slot.bytes - at : kPage;
            if (!read_page(file, kPage + at, page.bytes, sectors(part))) break;
            crc = crc32(crc, page.bytes, part);
            if (to) memcpy(static_cast<unsigned char*>(to) + at, page.bytes, part);
            at += part;
        }
        good = at == slot.bytes && crc == slot.crc;
    }
    disk_close(file);
    return good;
}

unsigned Store::count(unsigned states) const {
    unsigned found = 0;
    for (const Slot& slot : slots_) found += states >> slot.state & 1;
    return found;
}

// The slots that hold something nobody can read.
unsigned Store::lost_now() const {
    unsigned lost = 0;
    for (unsigned i = 0; i < kSlots; ++i) {
        if (1u << slots_[i].state & (1u << kBad | 1u << kSilent | 1u << kFailed)) lost |= 1u << i;
    }
    return lost;
}

// The newest copy whose data holds. Marks the ones that don't.
void Store::choose() {
    for (;;) {
        int gone = newest_ = -1;
        for (int i = 0; i < static_cast<int>(kSlots); ++i) {
            if (slots_[i].state == kGood && (newest_ < 0 || slots_[i].number > slots_[newest_].number)) newest_ = i;
            if (slots_[i].state == kGone && (gone < 0 || slots_[i].number > slots_[gone].number)) gone = i;
        }
        if (gone >= 0 && newest_ >= 0 && slots_[gone].number > slots_[newest_].number) newest_ = -1;
        lost_ = newest_ >= 0 ? slots_[newest_].lost : gone >= 0 ? slots_[gone].lost : 0;
        if (newest_ < 0 || check(newest_, nullptr)) return;
        gxb_log("[save] copy %d, number %u, is damaged", newest_ + 1, slots_[newest_].number);
        slots_[newest_].state = kBad;
        fell_back_ = true;
    }
}

Status Store::verdict() const {
    for (const Slot& slot : slots_) {
        if (slot.state == kLater && (newest_ < 0 || slot.number > slots_[newest_].number)) return Status::kNewer;
    }
    if (newest_ >= 0) return Status::kOk;
    if (!(lost_now() & ~lost_)) return Status::kNone;
    return count(~(1u << kSilent | 1u << kMissing)) ? Status::kDamaged : Status::kDrive;
}

Status Store::find() {
    if (found_) return verdict();
    found_ = true;
    fell_back_ = false;
    highest_ = 0;
    made_ = exists(kNameFile);
    for (int i = 0; i < static_cast<int>(kSlots); ++i) look_at(i);
    if (!made_ && !highest_ && !count(1u << kBad)) {
        // The name is written last. Without it and without any save, the power went while the files were being made.
        for (Slot& slot : slots_) {
            if (slot.state == kSilent) slot.state = kMissing;
        }
    }
    choose();
    if (lost_now() & ~lost_) fell_back_ = true;
    static const char* const names[] = {"-", "empty", "unfinished", "whole", "deleted", "damaged", "unreadable", "unwritable", "too new"};
#define GXB_SLOT(i) names[slots_[i].state], slots_[i].number
    gxb_log("[save] copies: %s %u, %s %u, %s %u, %s %u. Newest whole one: %d", GXB_SLOT(0), GXB_SLOT(1), GXB_SLOT(2), GXB_SLOT(3), newest_ + 1);
    if (newest_ < 0) fell_back_ = false;
    const Status status = verdict();
    found_ = status == Status::kOk || status == Status::kNone;  // "Try again" looks again
    return status;
}

Status Store::read(void* to, unsigned bytes) {
    Status status = find();
    while (status == Status::kOk) {
        Slot& slot = slots_[newest_];
        if (slot.bytes != bytes) return Status::kDamaged;
        if (check(newest_, to)) return Status::kOk;
        slot.state = kBad;
        fell_back_ = true;
        choose();
        status = verdict();
    }
    return status;
}

Status Store::prepare() {
    find();
    const auto usable = [this] { return kSlots - count(1u << kMissing | 1u << kFailed | 1u << kLater); };
    const bool first = count(1u << kMissing | 1u << kEmpty | 1u << kFailed) == kSlots;
    const unsigned least = first ? kSlots : 2;
    if (usable() >= least && made_) return Status::kOk;
    unsigned room = 0;
    Disk result = disk_room(room);
    unsigned wanted = usable() < least ? (least - usable()) * kSlotRoom : 0;
    if (count(1u << kMissing) == kSlots) wanted = kRoomBytes;
    if (result == Disk::kOk && room < wanted) result = Disk::kFull;
    static const char* const folders[] = {"E:\\UDATA", GXB_SAVE_TITLE, GXB_SAVE_FOLDER};
    for (const char* folder : folders) {
        if (result == Disk::kOk) result = disk_folder(folder);
    }
    unsigned made = 0;
    if (result == Disk::kOk) {
        for (unsigned i = 0; i < kSlots && usable() < least && result != Disk::kFull; ++i) {
            if (slots_[i].state != kMissing) continue;
            result = disk_folder(kFolders[i]);
            if (result == Disk::kOk) result = disk_make(kFiles[i], kSlotBytes);
            if (result != Disk::kOk) {
                if (result != Disk::kFull) slots_[i].state = kFailed;  // the next place may work
                continue;
            }
            slots_[i].state = kEmpty;
            made |= 1u << i;
        }
        if (usable() >= 2 && result == Disk::kError) result = Disk::kOk;
    }
    if (result != Disk::kOk && first) {  // all or nothing: a full drive gets its room back
        for (unsigned i = 0; i < kSlots; ++i) {
            if (made & 1u << i) disk_remove(kFiles[i]);
            slots_[i].state = kMissing;
        }
    }
    if (result != Disk::kOk) {
        found_ = false;
        gxb_log("[save] can't make the files: %s, %u KB free", result == Disk::kFull ? "drive E is full" : "drive error", room / 1024);
        return usable() > (newest_ >= 0 ? 1u : 0u) ? Status::kOk : status_of(result);
    }
    // For the dashboard. A save works without them.
    if (!exists(kTitleFile)) put_name(kTitleFile, L"TitleName=");  // XAPI has usually made it at start
    if (!made_) {
        put_picture();
        made_ = put_name(kNameFile, L"Name=") == Disk::kOk;
    }
    return Status::kOk;
}

// The slot to write next: never the newest whole copy, and the older whole one only if there is nothing better.
int Store::target() const {
    const auto rank = [this](int slot) {
        switch (slots_[slot].state) {
        case kSilent: return 1;  // may work once it is written
        case kGood: return 2;
        case kFailed: return 3;
        default: return 0;
        }
    };
    int best = -1;
    for (int i = 0; i < static_cast<int>(kSlots); ++i) {
        if (i == newest_ || slots_[i].state == kMissing || slots_[i].state == kLater) continue;
        if (best < 0 || rank(i) < rank(best) || (rank(i) == rank(best) && slots_[i].number < slots_[best].number)) best = i;
    }
    return best;
}

bool Store::write_slot(int index, const void* from, const Slot& as, unsigned seconds) {
    const unsigned bytes = as.bytes;
    File file;
    unsigned size;
    if (disk_open(kFiles[index], true, file, size) != Disk::kOk) return false;
    const unsigned char* data = static_cast<const unsigned char*>(from);
    Page page;
    const auto put_header = [&](unsigned state) {
        Header header = {};
        header.magic = kMagic;
        header.version = header.needs = kVersion;
        header.state = state;
        header.number = as.number;
        header.bytes = bytes;
        header.data_crc = as.crc;
        header.lost = as.lost;
        header.seconds = seconds;
        header.crc = header_crc(header);
        memcpy(page.bytes, &header, sizeof header);
        return disk_write(file, 0, page.bytes, kSector) == Disk::kOk && disk_flush(file) == Disk::kOk &&
               read_page(file, 0, page.bytes, kSector) && !memcmp(page.bytes, &header, sizeof header);
    };
    // 1. Says that this copy is unfinished, so that a power cut can be told from damage.
    bool good = size == kSlotBytes && put_header(kWriting);
    // 2. The data, and all of it back again.
    for (unsigned at = 0; at < bytes && good; at += kPage) {
        const unsigned part = bytes - at < kPage ? bytes - at : kPage;
        for (unsigned i = part; i < kPage; ++i) page.bytes[i] = 0;
        memcpy(page.bytes, data + at, part);
        good = disk_write(file, kPage + at, page.bytes, sectors(part)) == Disk::kOk;
    }
    good = good && disk_flush(file) == Disk::kOk;
    for (unsigned at = 0; at < bytes && good; at += kPage) {
        const unsigned part = bytes - at < kPage ? bytes - at : kPage;
        good = read_page(file, kPage + at, page.bytes, sectors(part)) && !memcmp(page.bytes, data + at, part);
    }
    // 3. One sector makes it the newest copy.
    good = good && put_header(kWhole);
    disk_close(file);
    return good;
}

// Writes the next copy to the first slot that takes it. Without data, one that says "deleted".
bool Store::put(const void* from, unsigned bytes, unsigned seconds) {
    const unsigned crc = crc32(0, from, bytes);
    for (unsigned tries = 0; tries < kSlots; ++tries) {
        const int slot = target();
        if (slot < 0 || (slots_[slot].state == kFailed && tries >= 3)) break;
        const Slot next = {bytes ? kGood : kGone, ++highest_, bytes, crc, lost_now() & ~(1u << slot)};
        if (write_slot(slot, from, next, seconds)) {
            slots_[slot] = next;
            lost_ = next.lost;
            newest_ = bytes ? slot : -1;
            fell_back_ = false;
            return true;
        }
        gxb_log("[save] copy %d can't be written", slot + 1);
        slots_[slot].state = kFailed;
        slots_[slot].number = highest_;  // the last one to try again
    }
    return false;
}

Status Store::write(const void* from, unsigned bytes, unsigned seconds) {
    if (!bytes || bytes > kMostBytes) {
        gxb_log("[save] %u bytes: a copy holds %u", bytes, kMostBytes);
        return Status::kDrive;
    }
    Status status = find();
    if (status != Status::kOk && status != Status::kNone) return status;  // nothing is written over a save that can't be read
    status = prepare();
    if (status != Status::kOk) return status;
    if (put(from, bytes, seconds)) return Status::kOk;
    found_ = false;
    return Status::kDrive;
}

Status Store::erase() {
    find();
    alignas(kSector) const Header none = {};
    unsigned done = 0;
    for (unsigned n = 0; n < kSlots; ++n) {  // the oldest first: a cut here must not bring an older copy back
        int slot = -1;
        for (int i = 0; i < static_cast<int>(kSlots); ++i) {
            if (!(done & 1u << i) && (slot < 0 || slots_[i].number < slots_[slot].number)) slot = i;
        }
        done |= 1u << slot;
        if (slots_[slot].state == kMissing || slots_[slot].state == kEmpty) continue;
        File file;
        unsigned size;
        if (disk_open(kFiles[slot], true, file, size) != Disk::kOk) continue;
        disk_write(file, 0, &none, sizeof none);
        disk_flush(file);
        disk_close(file);
    }
    rescan();
    if (find() == Status::kNone) return Status::kOk;
    // Some can't be cleared. Another copy says that they don't count.
    newest_ = -1;
    prepare();
    return put(nullptr, 0, 0) ? Status::kOk : Status::kDrive;
}

}  // namespace gxb::save

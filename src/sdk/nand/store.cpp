// SPDX-License-Identifier: GPL-3.0-only
#include "sdk/nand/store.h"

#include "gxb/log.h"

extern "C" {
int memcmp(const void*, const void*, __SIZE_TYPE__);
void* memcpy(void*, const void*, __SIZE_TYPE__);
}

namespace gxb::save {
namespace {

const char* const kFolders[kSlots] = {GXB_SAVE_FOLDER "\\1", GXB_SAVE_FOLDER "\\2", GXB_SAVE_FOLDER "\\3"};
const char* const kFiles[kSlots] = {GXB_SAVE_FOLDER "\\1\\GameData.bin", GXB_SAVE_FOLDER "\\2\\GameData.bin", GXB_SAVE_FOLDER "\\3\\GameData.bin"};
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

bool exists(const char* path, unsigned least) {
    File file;
    unsigned bytes = 0;
    if (disk_open(path, false, file, bytes) != Disk::kOk) return false;
    disk_close(file);
    return bytes >= least;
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
    slot = {kMissing, 0, 0, 0};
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
        slot = {kGood, header.number, header.bytes, header.data_crc};
        if (header.needs > kVersion) slot.state = kLater;
        else if (header.state == kWriting) slot.state = kCut;
        else if (header.state != kWhole || !header.bytes || header.bytes > kMostBytes) slot.state = kBad;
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

// The newest copy whose data holds. Marks the ones that don't.
void Store::choose() {
    for (;;) {
        newest_ = -1;
        for (int i = 0; i < static_cast<int>(kSlots); ++i) {
            if (slots_[i].state == kGood && (newest_ < 0 || slots_[i].number > slots_[newest_].number)) newest_ = i;
        }
        if (newest_ < 0 || check(newest_, nullptr)) return;
        gxb_log("[save] copy %d, number %u, is damaged", newest_ + 1, slots_[newest_].number);
        slots_[newest_].state = kBad;
        fell_back_ = true;
    }
}

Status Store::verdict() const {
    unsigned bad = 0, silent = 0;
    for (const Slot& slot : slots_) {
        if (slot.state == kLater && (newest_ < 0 || slot.number > slots_[newest_].number)) return Status::kNewer;
        bad += slot.state == kBad;
        silent += slot.state == kSilent;
    }
    if (newest_ >= 0) return Status::kOk;
    return silent == kSlots ? Status::kDrive : bad + silent ? Status::kDamaged : Status::kNone;
}

Status Store::find() {
    if (found_) return verdict();
    found_ = true;
    fell_back_ = false;
    highest_ = 0;
    made_ = exists(kNameFile, 1);
    for (int i = 0; i < static_cast<int>(kSlots); ++i) {
        look_at(i);
        // The name is written after the copies have been cleared. Without it, they hold whatever was on the drive before.
        if (slots_[i].state == kBad && !made_) slots_[i].state = kMissing;
        if (slots_[i].state == kBad || slots_[i].state == kSilent) fell_back_ = true;
    }
    choose();
    static const char* const names[] = {"missing", "empty", "unfinished", "whole", "damaged", "unreadable", "from a later version"};
    gxb_log("[save] copies: %s %u, %s %u, %s %u. Newest whole one: %d", names[slots_[0].state], slots_[0].number, names[slots_[1].state],
            slots_[1].number, names[slots_[2].state], slots_[2].number, newest_ + 1);
    if (newest_ < 0) fell_back_ = false;
    return verdict();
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
    unsigned missing = 0, ready = 0;
    for (const Slot& slot : slots_) missing += slot.state == kMissing;
    if (!missing && made_) return Status::kOk;

    const bool first = missing == kSlots;
    unsigned room = 0;
    Disk result = disk_room(room);
    if (result == Disk::kOk && room < (first ? kRoomBytes : missing * kSlotRoom)) result = Disk::kFull;
    static const char* const folders[] = {"E:\\UDATA", GXB_SAVE_TITLE, GXB_SAVE_FOLDER};
    for (const char* folder : folders) {
        if (result == Disk::kOk) result = disk_folder(folder);
    }
    unsigned made = 0;
    for (unsigned i = 0; i < kSlots; ++i) {
        if (slots_[i].state == kMissing && result == Disk::kOk) {
            result = disk_folder(kFolders[i]);
            if (result == Disk::kOk) {
                result = disk_make(kFiles[i], kSlotBytes);
                made |= 1u << i;
            }
            if (result == Disk::kOk) slots_[i].state = kEmpty;
        }
        if (slots_[i].state != kMissing && static_cast<int>(i) != newest_) ++ready;
    }
    if (result != Disk::kOk && first) {  // all or nothing: a full drive gets its room back
        for (unsigned i = 0; i < kSlots; ++i) {
            if (made & 1u << i) disk_remove(kFiles[i]);
            slots_[i].state = kMissing;
        }
        ready = 0;
    }
    if (result != Disk::kOk) {
        gxb_log("[save] can't make the files: %s, %u KB free", result == Disk::kFull ? "drive E is full" : "drive error", room / 1024);
        return ready ? Status::kOk : status_of(result);
    }
    // For the dashboard. A save works without them. The name comes last, see find().
    if (!exists(kTitleFile, 1)) put_name(kTitleFile, L"TitleName=");  // XAPI has usually made it at start
    put_picture();
    made_ = put_name(kNameFile, L"Name=") == Disk::kOk;
    return Status::kOk;
}

// The slot to write next: never the newest whole copy, and the older whole one only if there is nothing else.
int Store::target(int tried) const {
    int best = -1;
    for (int i = 0; i < static_cast<int>(kSlots); ++i) {
        if (i == newest_ || (tried & 1 << i) || slots_[i].state == kMissing) continue;
        auto rank = [this](int slot) { return slots_[slot].state == kGood ? 2 : slots_[slot].state == kSilent ? 1 : 0; };
        if (best < 0 || rank(i) < rank(best) || (rank(i) == rank(best) && slots_[i].number < slots_[best].number)) best = i;
    }
    return best;
}

bool Store::write_slot(int index, const void* from, unsigned bytes, unsigned crc, unsigned number, unsigned seconds) {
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
        header.number = number;
        header.bytes = bytes;
        header.data_crc = crc;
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

Status Store::write(const void* from, unsigned bytes, unsigned seconds) {
    if (!bytes || bytes > kMostBytes) {
        gxb_log("[save] %u bytes: a copy holds %u", bytes, kMostBytes);
        return Status::kDrive;
    }
    Status status = find();
    if (status != Status::kOk && status != Status::kNone) return status;  // nothing is written over a save that can't be read
    status = prepare();
    if (status != Status::kOk) return status;
    const unsigned crc = crc32(0, from, bytes);
    int tried = 0;
    for (int slot; (slot = target(tried)) >= 0; tried |= 1 << slot) {
        const unsigned number = ++highest_;
        if (write_slot(slot, from, bytes, crc, number, seconds)) {
            slots_[slot] = {kGood, number, bytes, crc};
            newest_ = slot;
            fell_back_ = false;
            return Status::kOk;
        }
        gxb_log("[save] copy %d can't be written", slot + 1);
        slots_[slot].state = kSilent;
    }
    return Status::kDrive;
}

Status Store::erase() {
    find();
    Status status = Status::kOk;
    alignas(kSector) const Header none = {};
    int done = 0;
    for (unsigned n = 0; n < kSlots; ++n) {  // the oldest first: a cut here must not bring an older copy back
        int slot = -1;
        for (int i = 0; i < static_cast<int>(kSlots); ++i) {
            if (!(done & 1 << i) && (slot < 0 || slots_[i].number < slots_[slot].number)) slot = i;
        }
        done |= 1 << slot;
        if (slots_[slot].state == kMissing || slots_[slot].state == kEmpty) continue;
        File file;
        unsigned size;
        bool good = disk_open(kFiles[slot], true, file, size) == Disk::kOk;
        if (good) {
            good = disk_write(file, 0, &none, sizeof none) == Disk::kOk && disk_flush(file) == Disk::kOk;
            disk_close(file);
        }
        if (!good) status = Status::kDrive;
    }
    rescan();
    return status;
}

}  // namespace gxb::save

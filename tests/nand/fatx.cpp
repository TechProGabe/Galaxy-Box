// SPDX-License-Identifier: GPL-3.0-only
//
// The on-disk structures follow RXDK-Libs 1c4b97e1, libs/libxapi/support/fatx/fat.h: 4 KB of header, one file table with the
// first entry reserved, 64-byte folder entries that never cross a sector.
#include "fatx.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "sdk/nand/disk.h"

Drive* drive;

Drive::Drive(unsigned clusters, unsigned seed) : clusters_(clusters) {
    const unsigned table = (clusters + kReserved) * 2;
    data_ = 8 + (table + 4095) / 4096 * 8;
    platter_.resize(data_ + clusters * kClusterSectors);
    unreadable_.resize(platter_.size());
    std::mt19937 noise(seed);
    for (Sector& sector : platter_) {
        for (unsigned i = 0; i < kSectorBytes; i += 4) {
            const std::uint32_t word = static_cast<std::uint32_t>(noise());
            std::memcpy(&sector[i], &word, 4);
        }
    }
    for (unsigned i = 0; i < data_; ++i) platter_[i].fill(0);
    std::memcpy(platter_[0].data(), "FATX", 4);
    set_table(0, 0xFFF8);
    set_table(kRoot, 0xFFFF);
    Sector unused;
    unused.fill(0xFF);
    for (unsigned i = 0; i < kClusterSectors; ++i) put(cluster_sector(kRoot) + i, unused);
    flush();
    written.clear();
    steps = 0;
}

bool Drive::get(unsigned sector, Sector& out) {
    if (delay_us) std::this_thread::sleep_for(std::chrono::microseconds(delay_us));
    if (dead) return false;
    const auto bad = bad_reads.find(sector);
    if (bad != bad_reads.end() && bad->second > 0) {
        --bad->second;
        return false;
    }
    const auto cached = view_.find(sector);
    if (cached != view_.end()) {
        out = cached->second;
        return true;
    }
    if (unreadable_[sector]) return false;
    out = platter_[sector];
    return true;
}

bool Drive::put(unsigned sector, const Sector& data) {
    if (delay_us) std::this_thread::sleep_for(std::chrono::microseconds(delay_us));
    if (dead || refuse_writes || bad_writes.count(sector)) return false;
    if (before_step) before_step();
    cache_.push_back({sector, data});
    if (wrong_writes.count(sector)) cache_.back().data[77] ^= 1;
    view_[sector] = cache_.back().data;
    ++written[sector];
    if (steps++ == cut_at) throw PowerCut();  // this one was on its way
    return true;
}

bool Drive::flush() {
    if (dead) return false;
    if (before_step) before_step();
    if (steps++ == cut_at) throw PowerCut();
    if (flush_lies) return true;
    marked_ = cache_.size();
    mark();
    return true;
}

void Drive::mark() {
    for (std::size_t i = 0; i < marked_; ++i) {
        platter_[cache_[i].sector] = cache_[i].data;
        unreadable_[cache_[i].sector] = false;
    }
    cache_.erase(cache_.begin(), cache_.begin() + static_cast<long>(marked_));
    marked_ = cache_.size();
    view_.clear();
    for (const Write& write : cache_) view_[write.sector] = write.data;
}

void Drive::lose_power(After after, unsigned seed) {
    std::mt19937 random(seed);
    const std::map<unsigned, Sector> before = [&] {
        std::map<unsigned, Sector> old;
        for (const Write& write : cache_) old[write.sector] = platter_[write.sector];
        return old;
    }();
    auto arrives = [&](const Write& write) {
        platter_[write.sector] = write.data;
        unreadable_[write.sector] = false;
    };
    if (after == After::kAll) {
        for (const Write& write : cache_) arrives(write);
    } else if (after == After::kStart) {
        const std::size_t count = cache_.empty() ? 0 : random() % (cache_.size() + 1);
        for (std::size_t i = 0; i < count; ++i) arrives(cache_[i]);
    } else if (after != After::kNothing) {
        std::vector<Write> mixed = cache_;
        std::shuffle(mixed.begin(), mixed.end(), random);
        const unsigned share = random() % 5;  // from few to most
        for (const Write& write : mixed) {
            if (random() % 5 <= share) arrives(write);
        }
        if (after != After::kSome && !cache_.empty()) {
            // Mostly the one that was being written, or any of the last few.
            const std::size_t back = random() % 2 ? 0 : random() % std::min<std::size_t>(cache_.size(), 8);
            const Write& hit = cache_[cache_.size() - 1 - back];
            Sector& sector = platter_[hit.sector];
            if (after == After::kHalf) {
                const unsigned split = 1 + random() % (kSectorBytes - 1);
                sector = before.at(hit.sector);
                std::copy(hit.data.begin(), hit.data.begin() + split, sector.begin());
            } else if (after == After::kGarbage) {
                for (unsigned char& byte : sector) byte = static_cast<unsigned char>(random());
            } else {
                unreadable_[hit.sector] = true;
            }
        }
    }
    cache_.clear();
    view_.clear();
    marked_ = 0;
    cut_at = -1;
}

bool Drive::table(std::uint32_t cluster, std::uint16_t& value) {
    Sector sector;
    if (!get(8 + cluster * 2 / kSectorBytes, sector)) return false;
    std::memcpy(&value, &sector[cluster * 2 % kSectorBytes], 2);
    return true;
}

bool Drive::set_table(std::uint32_t cluster, std::uint16_t value) {
    Sector sector;
    const unsigned at = 8 + cluster * 2 / kSectorBytes;
    if (!get(at, sector)) return false;
    std::memcpy(&sector[cluster * 2 % kSectorBytes], &value, 2);
    return put(at, sector);
}

int Drive::take(std::uint32_t& cluster) {
    for (cluster = kReserved; cluster < clusters_ + kReserved; ++cluster) {
        std::uint16_t value;
        if (!table(cluster, value)) return -1;
        if (!value) return set_table(cluster, 0xFFFF) ? 1 : -1;
    }
    return 0;
}

bool Drive::chain(std::uint32_t first, std::vector<std::uint32_t>& clusters) {
    clusters.clear();
    for (std::uint32_t at = first;;) {
        if (at < kReserved || at >= clusters_ + kReserved || clusters.size() > clusters_) return false;
        clusters.push_back(at);
        std::uint16_t next;
        if (!table(at, next) || !next) return false;
        if (next == 0xFFFF) return true;
        at = next;
    }
}

int Drive::find(const std::string& path, Entry& entry, unsigned& sector, unsigned& at) {
    entry = {};
    entry.attributes = 0x10;
    entry.first = kRoot;
    sector = at = 0;
    std::size_t start = 3;  // after the drive letter
    while (start < path.size()) {
        const std::size_t end = std::min(path.find('\\', start), path.size());
        const std::string name = path.substr(start, end - start);
        start = end + 1;
        if (!(entry.attributes & 0x10)) return 0;
        std::vector<std::uint32_t> clusters;
        if (!chain(entry.first, clusters)) return -1;
        bool found = false, over = false;
        for (const std::uint32_t cluster : clusters) {
            for (unsigned i = 0; i < kClusterSectors && !found && !over; ++i) {
                Sector data;
                if (!get(cluster_sector(cluster) + i, data)) return -1;
                for (unsigned j = 0; j < kSectorBytes; j += sizeof(Entry)) {
                    Entry here;
                    std::memcpy(&here, &data[j], sizeof here);
                    if (here.length == 0 || here.length == 0xFF) {
                        over = true;
                        break;
                    }
                    if (here.length <= 42 && std::string(here.name, here.length) == name) {
                        entry = here;
                        sector = cluster_sector(cluster) + i;
                        at = j;
                        found = true;
                        break;
                    }
                }
            }
        }
        if (!found) return 0;
    }
    return 1;
}

int Drive::make_entry(const std::string& path, unsigned char attributes, unsigned bytes) {
    Entry entry, folder;
    unsigned sector, at, count = std::max(1u, (bytes + kClusterSectors * kSectorBytes - 1) / (kClusterSectors * kSectorBytes));
    const std::size_t slash = path.rfind('\\');
    if (find(path, entry, sector, at) == 1 && !remove(path)) return -1;
    if (find(path.substr(0, slash), folder, sector, at) != 1) return -1;
    std::vector<std::uint32_t> taken;
    for (unsigned i = 0; i < count; ++i) {
        std::uint32_t cluster;
        const int result = take(cluster);
        if (result != 1) {
            for (const std::uint32_t back : taken) set_table(back, 0);
            return result;
        }
        if (!taken.empty() && !set_table(taken.back(), static_cast<std::uint16_t>(cluster))) return -1;
        taken.push_back(cluster);
    }
    if (attributes & 0x10) {
        Sector unused;
        unused.fill(0xFF);
        for (unsigned i = 0; i < kClusterSectors; ++i) {
            if (!put(cluster_sector(taken[0]) + i, unused)) return -1;
        }
    }
    entry = {};
    entry.length = static_cast<unsigned char>(path.size() - slash - 1);
    entry.attributes = attributes;
    std::memset(entry.name, 0xFF, sizeof entry.name);
    std::memcpy(entry.name, &path[slash + 1], entry.length);
    entry.first = taken[0];
    entry.bytes = bytes;
    entry.made = entry.changed = entry.used = ++clock_;
    std::vector<std::uint32_t> clusters;
    if (!chain(folder.first, clusters)) return -1;
    for (unsigned i = 0; i < kClusterSectors; ++i) {
        Sector data;
        if (!get(cluster_sector(clusters[0]) + i, data)) return -1;
        for (unsigned j = 0; j < kSectorBytes; j += sizeof entry) {
            if (data[j] != 0 && data[j] != 0xFF && data[j] != 0xE5) continue;
            std::memcpy(&data[j], &entry, sizeof entry);
            return put(cluster_sector(clusters[0]) + i, data) ? 1 : -1;
        }
    }
    return 0;
}

bool Drive::remove(const std::string& path) {
    Entry entry;
    unsigned sector, at;
    if (find(path, entry, sector, at) != 1) return false;
    Sector data;
    if (!get(sector, data)) return false;
    data[at] = 0xE5;
    if (!put(sector, data)) return false;
    std::vector<std::uint32_t> clusters;
    chain(entry.first, clusters);
    for (const std::uint32_t cluster : clusters) set_table(cluster, 0);
    return true;
}

bool Drive::rename(const std::string& path, const std::string& to) {
    Entry entry;
    unsigned sector, at;
    Sector data;
    if (find(path, entry, sector, at) != 1 || !get(sector, data)) return false;
    const std::string name = to.substr(to.rfind('\\') + 1);
    entry.length = static_cast<unsigned char>(name.size());
    std::memset(entry.name, 0xFF, sizeof entry.name);
    std::memcpy(entry.name, name.data(), name.size());
    std::memcpy(&data[at], &entry, sizeof entry);
    return put(sector, data);
}

bool Drive::touch(const std::string& path) {
    Entry entry;
    unsigned sector, at;
    Sector data;
    if (find(path, entry, sector, at) != 1 || !get(sector, data)) return false;
    entry.changed = ++clock_;
    std::memcpy(&data[at], &entry, sizeof entry);
    return put(sector, data);
}

unsigned Drive::free_clusters() {
    unsigned count = 0;
    for (std::uint32_t cluster = kReserved; cluster < clusters_ + kReserved; ++cluster) {
        std::uint16_t value;
        count += table(cluster, value) && !value;
    }
    return count;
}

void Drive::fill_up(unsigned leave) {
    std::uint32_t cluster;
    for (unsigned count = free_clusters(); count > leave; --count) take(cluster);
    flush();
}

std::vector<unsigned> Drive::sectors_of(const std::string& path) {
    Entry entry;
    unsigned sector, at;
    std::vector<unsigned> all;
    std::vector<std::uint32_t> clusters;
    if (find(path, entry, sector, at) != 1 || !chain(entry.first, clusters)) return all;
    for (const std::uint32_t cluster : clusters) {
        for (unsigned i = 0; i < kClusterSectors; ++i) all.push_back(cluster_sector(cluster) + i);
    }
    return all;
}

unsigned Drive::entry_sector(const std::string& path) {
    Entry entry;
    unsigned sector, at;
    return find(path, entry, sector, at) == 1 ? sector : 0;
}

// --- disk.h --------------------------------------------------------------------------------------------------------------

namespace gxb::save {
namespace {

struct Open {
    std::string path;
    std::vector<unsigned> sectors;
    unsigned bytes;
    bool changed;
};

Disk result_of(int made) { return made == 1 ? Disk::kOk : made == 0 ? Disk::kFull : Disk::kError; }

}  // namespace

Disk disk_folder(const char* path) {
    Drive::Entry entry;
    unsigned sector, at;
    const int found = drive->find(path, entry, sector, at);
    return found == 1 ? Disk::kOk : found < 0 ? Disk::kError : result_of(drive->make_entry(path, 0x10, 0));
}

Disk disk_room(unsigned& bytes) {
    if (drive->dead) return Disk::kError;
    bytes = drive->free_clusters() * 16384;
    return Disk::kOk;
}

static Disk fill(const char* path, const void* data, unsigned bytes) {
    const Disk made = result_of(drive->make_entry(path, 0, bytes));
    if (made != Disk::kOk) return made;
    const std::vector<unsigned> sectors = drive->sectors_of(path);
    for (unsigned at = 0; at < bytes; at += kSector) {
        Drive::Sector sector = {};
        if (data) std::memcpy(sector.data(), static_cast<const char*>(data) + at, std::min(kSector, bytes - at));
        if (!drive->put(sectors[at / kSector], sector)) return Disk::kError;
    }
    return drive->touch(path) && drive->flush() ? Disk::kOk : Disk::kError;
}

Disk disk_make(const char* path, unsigned bytes) {
    const std::string first = std::string(path) + ".new";
    const Disk made = fill(first.c_str(), nullptr, bytes);
    if (made != Disk::kOk) {
        drive->remove(first);
        return made;
    }
    drive->remove(path);
    return drive->rename(first, path) && drive->flush() ? Disk::kOk : Disk::kError;
}
Disk disk_put(const char* path, const void* data, unsigned bytes) { return fill(path, data, bytes); }
Disk disk_remove(const char* path) { return drive->remove(path) ? Disk::kOk : Disk::kError; }

Disk disk_open(const char* path, bool, File& file, unsigned& bytes) {
    Drive::Entry entry;
    unsigned sector, at;
    const int found = drive->find(path, entry, sector, at);
    if (found != 1) return found ? Disk::kError : Disk::kMissing;
    std::vector<unsigned> sectors = drive->sectors_of(path);
    bytes = entry.bytes;
    if (sectors.size() * kSector < bytes) return Disk::kError;
    file = new Open{path, sectors, bytes, false};
    return Disk::kOk;
}

Disk disk_read(File file, unsigned at, void* to, unsigned bytes) {
    const Open& open = *static_cast<Open*>(file);
    if (at % kSector || bytes % kSector || at + bytes > open.bytes || reinterpret_cast<std::uintptr_t>(to) % kSector) std::abort();
    for (unsigned i = 0; i < bytes; i += kSector) {
        Drive::Sector sector;
        if (!drive->get(open.sectors[(at + i) / kSector], sector)) return Disk::kError;
        std::memcpy(static_cast<char*>(to) + i, sector.data(), kSector);
    }
    return Disk::kOk;
}

Disk disk_write(File file, unsigned at, const void* from, unsigned bytes) {
    Open& open = *static_cast<Open*>(file);
    if (at % kSector || bytes % kSector || at + bytes > open.bytes || reinterpret_cast<std::uintptr_t>(from) % kSector) std::abort();
    open.changed = true;
    for (unsigned i = 0; i < bytes; i += kSector) {
        Drive::Sector sector;
        std::memcpy(sector.data(), static_cast<const char*>(from) + i, kSector);
        if (!drive->put(open.sectors[(at + i) / kSector], sector)) return Disk::kError;
    }
    return Disk::kOk;
}

Disk disk_flush(File file) {
    Open& open = *static_cast<Open*>(file);
    if (open.changed && !drive->touch(open.path)) return Disk::kError;
    open.changed = false;
    return drive->flush() ? Disk::kOk : Disk::kError;
}

void disk_close(File file) {
    Open* open = static_cast<Open*>(file);
    delete open;
}

}  // namespace gxb::save

// SPDX-License-Identifier: GPL-3.0-only
//
// A made-up hard drive with a small FATX on it, behind src/sdk/nand/disk.h. It can lose power at any sector.
//
// Every change, to the file table, a folder or a file, is a write of whole sectors into the drive's cache. A flush brings them
// to the platter. When the power goes, what was in the cache since the last flush may be there or not, in any combination,
// and a sector may be half written or unreadable. That is more than a real drive does wrong, on purpose.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

struct PowerCut {};  // thrown out of the call that was running

enum class After {
    kNothing,   // the whole cache is lost
    kAll,       // everything arrived
    kStart,     // in order, up to some point
    kSome,      // any of it, and of a sector written twice any version
    kHalf,      // kSome, and one sector is half old, half new
    kGarbage,   // kSome, and one sector holds noise
    kUnreadable // kSome, and one sector can't be read until it is written again
};
constexpr int kAfters = 7;

class Drive {
public:
    static constexpr unsigned kSectorBytes = 512, kClusterSectors = 32, kReserved = 1;
    using Sector = std::array<unsigned char, kSectorBytes>;

    explicit Drive(unsigned clusters, unsigned seed = 1);  // formatted, with noise in the free space

    // --- what tests do to it
    long steps = 0;           // sectors written and flushes so far
    long cut_at = -1;         // the power goes instead of this step
    bool refuse_writes = false;
    bool dead = false;        // nothing answers
    bool flush_lies = false;  // a flush does nothing; only mark() brings older writes to the platter
    std::function<void()> before_step;
    int delay_us = 0;         // for each step and read
    std::map<unsigned, int> bad_reads;  // sector: how many reads fail
    std::map<unsigned, bool> bad_writes;
    std::map<unsigned, bool> wrong_writes;  // says yes and stores something else
    std::map<unsigned, int> written;    // by sector, since clear()

    void lose_power(After after, unsigned seed);  // and switch on again
    void mark();
    unsigned free_clusters();
    void fill_up(unsigned leave);                 // takes clusters until `leave` are free
    std::vector<unsigned> sectors_of(const std::string& path);  // of a file or folder
    unsigned entry_sector(const std::string& path);             // the one that holds its folder entry; 0 if there is none
    unsigned char* platter(unsigned sector) { return platter_[sector].data(); }  // after mark() or a flush

    // --- the file system
    struct Entry {
        unsigned char length, attributes;
        char name[42];
        std::uint32_t first, bytes, made, changed, used;
    };
    static_assert(sizeof(Entry) == 64);

    bool get(unsigned sector, Sector& out);
    bool put(unsigned sector, const Sector& data);
    bool flush();
    // 1 found, 0 not there, -1 can't be read. `sector` and `at` say where the entry is.
    int find(const std::string& path, Entry& entry, unsigned& sector, unsigned& at);
    int make_entry(const std::string& path, unsigned char attributes, unsigned bytes);  // 1 made, 0 full, -1 error
    bool chain(std::uint32_t first, std::vector<std::uint32_t>& clusters);
    bool remove(const std::string& path);
    bool rename(const std::string& path, const std::string& to);  // in the same folder
    bool touch(const std::string& path);  // a new date in its entry, as after every write

    unsigned cluster_sector(std::uint32_t cluster) const { return data_ + (cluster - kReserved) * kClusterSectors; }

private:
    bool table(std::uint32_t cluster, std::uint16_t& value);
    bool set_table(std::uint32_t cluster, std::uint16_t value);
    int take(std::uint32_t& cluster);

    struct Write { unsigned sector; Sector data; };
    std::vector<Sector> platter_;
    std::vector<bool> unreadable_;
    std::vector<Write> cache_;
    std::size_t marked_ = 0;
    std::map<unsigned, Sector> view_;  // the newest data of each sector in the cache
    unsigned clusters_, data_;
    std::uint32_t clock_ = 1;
    static constexpr std::uint32_t kRoot = 1;
};

extern Drive* drive;  // the one that disk.h talks to

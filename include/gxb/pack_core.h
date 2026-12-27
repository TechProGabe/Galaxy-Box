// The pack reader without its console parts (S05). The interface is gxb/pack.h, the format is in docs/prep-tool.md and, as code, in
// prep/core/src/pack/format.rs.
//
// Included by exactly one file of a program: src/hw/pack.cpp, src/host/pack.cpp or tests/pack/test_pack.cpp. Before that it defines
// gxb::pack::Os, the few things that differ (the list is at `Reader`).
//
// Memory, all of it from the line `files` and taken in one place, `take`: 136 KB of buffers, 16 bytes for each file that isn't in an archive, one handle a part, and 264 KB
// more while a full check runs. The reading thread has a 16 KB stack.
#pragma once

#include <stdint.h>
#include <string.h>

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/pack.h"
#include "gxb/watchdog.h"

namespace gxb::pack {

// --- format -------------------------------------------------------------------------------------------------------------

constexpr uint32_t kSector = GXB_PACK_SECTOR, kHeader = 4096, kVersion = 4, kDigest = 20;
constexpr uint32_t kChunkSectors = (1u << 20) / kSector, kMaxPartSectors = 1936 * kChunkSectors, kMaxParts = 1000;
constexpr uint32_t kMaxTable = 4u << 20, kMaxNames = 4u << 20;
constexpr uint8_t kFlagGpu = 1, kFlagInArchive = 2;

struct PartHeader {
    char magic[8];
    uint32_t version, part_index, part_count, part_sectors, data_sectors, table_size, names_size;
    uint8_t root[kDigest];
    char tool[16], disc[8];
};
struct TableHead {
    uint32_t version, files, scenes, chunks, data_sectors, names_size;
    char disc[8];
    uint8_t names_sha1[kDigest];
    uint32_t in_archives;
    uint8_t reserved[8];
};
struct TableFile {
    uint32_t hash_low, hash_high;  // one 64-bit number, but a struct with one has another shape on Linux
    uint32_t first_sector, stored_size, loaded_size;
    uint16_t kind;
    uint8_t flags, compression;
};
static_assert(sizeof(PartHeader) == 0x50 && sizeof(TableHead) == 64 && sizeof(TableFile) == 24);
constexpr uint32_t kScene = 16;

inline uint32_t sectors_of(uint32_t bytes) { return bytes / kSector + (bytes % kSector != 0); }

// --- SHA-1 --------------------------------------------------------------------------------------------------------------

class Sha1 {
  public:
    void add(const void* data, uint32_t bytes) {
        const uint8_t* at = static_cast<const uint8_t*>(data);
        uint32_t used = static_cast<uint32_t>(length_ % 64);
        length_ += bytes;
        if (used) {
            uint32_t n = 64 - used < bytes ? 64 - used : bytes;
            memcpy(rest_ + used, at, n);
            at += n;
            bytes -= n;
            if (used + n < 64) return;
            block(rest_);
        }
        for (; bytes >= 64; bytes -= 64, at += 64) block(at);
        memcpy(rest_, at, bytes);
    }

    void finish(uint8_t* digest) {
        uint64_t bits = length_ * 8;
        uint8_t end[72] = {0x80};
        uint32_t used = static_cast<uint32_t>(length_ % 64), zeros = (used < 56 ? 56 : 120) - used;
        for (int i = 0; i < 8; ++i) end[zeros + i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
        add(end, zeros + 8);
        for (uint32_t i = 0; i < kDigest; ++i) digest[i] = static_cast<uint8_t>(state_[i / 4] >> (24 - 8 * (i % 4)));
        *this = Sha1();
    }
    bool matches(const uint8_t* expected) {
        uint8_t digest[kDigest];
        finish(digest);
        return memcmp(digest, expected, kDigest) == 0;
    }

  private:
    static uint32_t turn(uint32_t x, int by) { return x << by | x >> (32 - by); }

    // Unrolled, five steps at a time so the five variables only change names: this is what a full check spends the CPU on.
    void block(const uint8_t* data) {
        uint32_t w[16], a = state_[0], b = state_[1], c = state_[2], d = state_[3], e = state_[4];
#define GXB_WORD(i)                                                                                                   \
    ((i) < 16 ? (memcpy(&w[(i) & 15], data + ((i) & 15) * 4, 4), w[(i) & 15] = __builtin_bswap32(w[(i) & 15]))         \
              : (w[(i) & 15] = turn(w[((i) + 13) & 15] ^ w[((i) + 8) & 15] ^ w[((i) + 2) & 15] ^ w[(i) & 15], 1)))
#define GXB_STEP(a, b, c, d, e, f, k, i) (e += turn(a, 5) + (f) + k + GXB_WORD(i), b = turn(b, 30))
#define GXB_CHOOSE(b, c, d) (d ^ (b & (c ^ d)))
#define GXB_PARITY(b, c, d) (b ^ c ^ d)
#define GXB_MAJOR(b, c, d) ((b & c) | (d & (b | c)))
#define GXB_FIVE(F, k, i)                        \
    GXB_STEP(a, b, c, d, e, F(b, c, d), k, i);     \
    GXB_STEP(e, a, b, c, d, F(a, b, c), k, i + 1); \
    GXB_STEP(d, e, a, b, c, F(e, a, b), k, i + 2); \
    GXB_STEP(c, d, e, a, b, F(d, e, a), k, i + 3); \
    GXB_STEP(b, c, d, e, a, F(c, d, e), k, i + 4);
#define GXB_TWENTY(F, k, i) GXB_FIVE(F, k, i) GXB_FIVE(F, k, i + 5) GXB_FIVE(F, k, i + 10) GXB_FIVE(F, k, i + 15)
        GXB_TWENTY(GXB_CHOOSE, 0x5A827999u, 0)
        GXB_TWENTY(GXB_PARITY, 0x6ED9EBA1u, 20)
        GXB_TWENTY(GXB_MAJOR, 0x8F1BBCDCu, 40)
        GXB_TWENTY(GXB_PARITY, 0xCA62C1D6u, 60)
#undef GXB_WORD
#undef GXB_STEP
#undef GXB_CHOOSE
#undef GXB_PARITY
#undef GXB_MAJOR
#undef GXB_FIVE
#undef GXB_TWENTY
        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
        state_[4] += e;
    }

    uint32_t state_[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    uint64_t length_ = 0;
    uint8_t rest_[64];
};

// --- the table in memory ------------------------------------------------------------------------------------------------

// 16 bytes a file instead of 24, in the order of the hash. 48 bits of the hash are kept; the prep tool refuses a pack in which
// that isn't enough to tell two files apart, and a path that isn't there matches by accident once in 10^10 tries.
struct Entry {
    uint32_t hash_high;
    uint16_t hash_middle;
    uint16_t kind;  // top bit: for the GPU
    uint32_t first_sector, size;
};
static_assert(sizeof(Entry) == 16);
constexpr uint16_t kEntryGpu = 0x8000;

inline uint64_t path_hash(const char* path) {
    while (*path == '/') ++path;
    uint64_t hash = 0xcbf29ce484222325u;
    for (; *path; ++path) {
        uint8_t c = static_cast<uint8_t>(*path);
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        hash = (hash ^ c) * 0x100000001b3u;
    }
    return hash;
}

// --- reader -------------------------------------------------------------------------------------------------------------

// Os has, all static:
//   File, Event                              Event is an auto-reset event. It may live on a stack
//   int open(part, File&, size&, written&)   0, 1 when there is no such file, 2 when the disk can't say
//   bool read(File, at, to, bytes)           whole sectors into memory on a 32-byte boundary; all of it or false
//   void close(File)
//   void fence()                             the CPU's own write-combining buffers go to memory
//   void write_back()                        all caches go to memory and are empty after that
//   void lock(), unlock()                    held for a few instructions
//   void init(Event&), set(Event&), wait(Event&)
//   bool start(void (*body)(void*)), void join()
//   void pause(ms)
//   bool mark(char (&)[40], bool write), void unmark()   the file that remembers a passed check
//   unsigned room_kb()                       free on E:
template <class Os>
class Reader {
  public:
    static constexpr uint32_t kStep = 128 * 1024;  // one disk read at most, so a stream never waits for more than this
    static constexpr uint32_t kEdge = 8 * 1024;    // for the ends of a stream's reads, and for looking up names
    static constexpr uint32_t kSmall = 16 * 1024;  // a file up to this is read together with those behind it
    static constexpr int kTries = 4;
    static constexpr uint32_t kNoSector = 0xFFFFFFFF;

    bool is_open() const { return running_; }

    int open(GxbPackProblem& problem) {
        problem = GxbPackProblem();
        if (running_) return GXB_PACK_OK;
        // Not `*this = Reader()`: that would put a second one on the stack.
        parts_ = 0;
        files_ = nullptr;
        table_ = nullptr;
        count_ = all_ = 0;
        disk_reads_ = retries_ = 0;
        disk_bytes_ = disk_ns_ = longest_ns_ = 0;
        told_reads_ = 0, told_bytes_ = told_ns_ = 0;
        cached_ = own_sectors_ = 0;
        soon_ = kNoSector;
        first_[0] = first_[1] = first_[2] = nullptr;
        cancels_ = 0;
        quit_ = false;
        straight_align_ = GXB_PACK_ALIGN;
        buffer_ = static_cast<uint8_t*>(take("pack buffers", kStep + kEdge));
        if (!buffer_) return problem.error = GXB_PACK_NO_MEMORY;
        edge_ = buffer_ + kStep;
        Os::init(work_);
        problem.error = open_parts(problem);
        if (!problem.error) problem.error = read_table(problem);
        cached_ = 0;
        if (!problem.error && !Os::start(thread)) problem.error = GXB_PACK_NO_MEMORY;
        if (problem.error) {
            release();
            return problem.error;
        }
        running_ = true;
        return GXB_PACK_OK;
    }

    void close() {
        if (!running_) return;
        Os::lock();
        quit_ = true;
        Os::unlock();
        Os::set(work_);
        Os::join();
        running_ = false;
        release();
    }

    void info(GxbPackInfo& out) const {
        out = GxbPackInfo();
        if (!running_) return;
        out.parts = parts_;
        out.files = all_;
        out.kept = count_;
        out.data_mib = (header_.data_sectors + kChunkSectors - 1) / kChunkSectors;
        out.table_bytes = count_ * static_cast<uint32_t>(sizeof(Entry));
        out.all_bytes = pages(kStep + kEdge) + pages(parts_ * static_cast<uint32_t>(sizeof(File))) + pages(out.table_bytes);
        out.disk_reads = disk_reads_;
        out.retries = retries_;
        out.disk_bytes = disk_bytes_;
        out.disk_ns = disk_ns_;
        memcpy(out.root, header_.root, kDigest);
        memcpy(out.tool, header_.tool, sizeof header_.tool);
    }

    void report(const char* what) {
        const uint32_t reads = disk_reads_ - told_reads_, ms = static_cast<uint32_t>((disk_ns_ - told_ns_) / 1000000u);
        const uint32_t kb = static_cast<uint32_t>((disk_bytes_ - told_bytes_) / 1024u);
        if (!reads) return;
        gxb_log("[disk] %s: %u KB in %u reads and %u ms, %u KB/s, %u.%u ms a read, the longest %u ms", what, kb, reads, ms, ms ? static_cast<uint32_t>(kb * 1000ull / ms) : 0,
                ms / reads, ms % reads * 10 / reads, static_cast<uint32_t>(longest_ns_ / 1000000u));
        told_reads_ = disk_reads_, told_ns_ = disk_ns_, told_bytes_ = disk_bytes_, longest_ns_ = 0;
    }

    bool find(const char* path, GxbPackFile& out) const {
        if (!running_) return false;
        const uint64_t hash = path_hash(path) >> 16;
        uint32_t low = 0, high = count_;
        while (low < high) {
            uint32_t middle = (low + high) / 2;
            if (hash_of(table_[middle]) < hash) low = middle + 1;
            else high = middle;
        }
        if (low == count_ || hash_of(table_[low]) != hash) return false;
        const Entry& e = table_[low];
        out.sector = e.first_sector;
        out.size = e.size;
        out.kind = e.kind & ~kEntryGpu;
        out.gpu = (e.kind & kEntryGpu) != 0;
        return true;
    }

    uint32_t sectors(uint32_t from) const {
        uint32_t next = running_ ? header_.data_sectors : from;
        for (uint32_t i = 0; running_ && i < count_; ++i) {
            const uint32_t at = table_[i].first_sector;
            if (at > from && at < next) next = at;
        }
        return next > from ? next - from : 0;
    }

    void read(GxbPackRead& r) {
        r.job = kRead;
        submit(r);
    }

    int wait(GxbPackRead& r) {
        if (r.done) gxb_fatal("pack: waiting for a read that has its own `done`");
        Event event;
        Os::lock();
        bool sleep = r.state == GXB_PACK_WAITING;
        if (sleep) {
            Os::init(event);
            r.waiter = &event;
        }
        Os::unlock();
        if (sleep) {
            Os::wait(event);
            Os::lock();  // the reading thread is done with `event` when it lets go of the lock
            Os::unlock();
        }
        return r.state;
    }

    void soon(uint32_t sector) {
        if (!running_ || sector >= header_.data_sectors) return;
        Os::lock();
        soon_ = sector;
        Os::unlock();
        Os::set(work_);
    }

    void cancel(GxbPackRead& r) {
        Os::lock();
        if (r.state == GXB_PACK_WAITING && !r.cancel) {
            r.cancel = 1;
            ++cancels_;
        }
        Os::unlock();
        Os::set(work_);
    }

    bool name_at(uint32_t sector, char* out, uint32_t size) {
        if (size) out[0] = '\0';
        if (!running_ || !size) return false;
        GxbPackRead r = {};
        r.sector = sector;
        r.to = out;
        r.size = size;
        r.priority = GXB_PACK_LOAD;
        r.may_fail = 1;
        r.job = kName;
        submit(r);
        return wait(r) == GXB_PACK_DONE;
    }

    int check(uint32_t first, uint32_t sectors, int (*progress)(unsigned, unsigned), GxbPackProblem& problem) {
        problem = GxbPackProblem();
        if (!running_) return problem.error = GXB_PACK_MISSING;
        problem.parts = parts_;
        memcpy(problem.tool, header_.tool, sizeof header_.tool);
        Check* work = static_cast<Check*>(take("pack check", sizeof(Check)));
        if (!work) return problem.error = GXB_PACK_NO_MEMORY;
        problem.error = check_with(*work, first, sectors, progress, problem);
        gxb_mem_give(work);
        if (problem.error == GXB_PACK_BAD_DATA || problem.error == GXB_PACK_DISK_ERROR) Os::unmark();
        return problem.error;
    }

    // What a passed check is remembered by: the contents, and the parts' sizes and times.
    bool was_checked() {
        char now[40], then[40] = {};
        if (!running_) return false;
        fill_mark(now);
        return Os::mark(then, false) && memcmp(now, then, sizeof now) == 0;
    }
    void mark_checked(bool passed) {
        if (!running_) return;
        char now[40];
        fill_mark(now);
        if (!passed) Os::unmark();
        else if (!Os::mark(now, true)) gxb_log("[pack] can't write down that the check passed, so the next start does it again");
    }

  private:
    using File = typename Os::File;
    using Event = typename Os::Event;
    enum Job { kRead, kName };

    // Two buffers, so the disk reads one while the CPU hashes the other.
    struct Check {
        uint8_t data[2][kStep];
        uint8_t hashes[kEdge];
    };

    // Null when the budget is too small for this pack, so that the player gets to read that. Running out of real memory stops the
    // program inside gxb_mem_take_pages, with S03's message.
    static void* take(const char* name, uint32_t bytes) {
        if (pages(bytes) > gxb_mem_budget("files") - gxb_mem_used("files")) {
            gxb_log("[pack] no room for %s: %u bytes, %u of %u used", name, bytes, gxb_mem_used("files"), gxb_mem_budget("files"));
            return nullptr;
        }
        return gxb_mem_take_pages("files", name, GXB_POOL("files", bytes), GXB_MEM_CACHED);
    }

    static uint32_t pages(uint32_t bytes) { return (bytes + 4095) & ~4095u; }
    static uint64_t hash_of(const Entry& e) { return static_cast<uint64_t>(e.hash_high) << 16 | e.hash_middle; }

    // --- places ---
    // The table and the names follow the data in the last part, so they are read as more sectors of the same stream.
    uint32_t table_sector() const { return header_.data_sectors; }
    uint32_t names_sector() const { return header_.data_sectors + sectors_of(header_.table_size); }
    uint32_t end_sector() const { return names_sector() + sectors_of(header_.names_size); }

    uint32_t part_of(uint32_t sector) const {
        uint32_t part = sector / header_.part_sectors;
        return part < parts_ ? part : parts_ - 1;
    }
    // Where the file or archive ends that has this sector. The table isn't in the pack's order, so the last answer is kept.
    uint32_t own_end(uint32_t sector) {
        if (sector - own_first_ >= own_sectors_) own_first_ = sector, own_sectors_ = sectors(sector);
        return own_sectors_ ? own_first_ + own_sectors_ : end_sector();
    }
    uint32_t part_end(uint32_t part) const { return part + 1 < parts_ ? (part + 1) * header_.part_sectors : end_sector(); }

    // The disk writes to memory by itself, past the CPU. Does the CPU's cache notice? Linux's driver for this very disk controller
    // (docs/prep-tool.md, "Reading it on the console") counts on it and does nothing but empty the write buffers, so that is what we do. But it
    // costs nothing to find out: try_cache() reads the first header over memory whose old contents are still in the cache. If the
    // CPU then sees the old contents, the whole cache is written back around every read from there on.
    bool transfer(File file, uint32_t at, void* to, uint32_t bytes) {
        Os::fence();
        if (cache_blind_) Os::write_back();
        const bool good = Os::read(file, at, to, bytes);
        if (cache_blind_) Os::write_back();
        return good;
    }
    void try_cache(File file) {
        cache_blind_ = false;
        for (uint32_t pass = 0; pass < 2; ++pass) {
            memset(buffer_, 0xA5, kHeader);
            if (!transfer(file, 0, buffer_, kHeader)) break;  // read_header deals with a bad disk
            uint32_t old = 0;
            for (uint32_t i = 0; i < kHeader; ++i) old += buffer_[i] == 0xA5;
            // A header is nearly all zeros. One line of 32 bytes that didn't arrive is enough.
            if (old < 32) {
                gxb_log(pass ? "[pack] the CPU's cache doesn't see disc transfers: it is written back around every read"
                             : "[pack] the CPU's cache sees disc transfers");
                return;
            }
            cache_blind_ = true;
        }
        cache_blind_ = false;  // the file itself is like that, and the header's check will say so
    }

    // One read of the disk. The range must be inside one part.
    bool read_disk(uint32_t sector, void* to, uint32_t sectors) {
        uint32_t part = part_of(sector);
        uint64_t start = gxb_time_ns();
        bool good = transfer(files_[part], kHeader + (sector - part * header_.part_sectors) * kSector, to, sectors * kSector);
        const uint64_t took = gxb_time_ns() - start;
        disk_ns_ += took;
        if (took > longest_ns_) longest_ns_ = took;
        ++disk_reads_;
        if (good) disk_bytes_ += sectors * kSector;
        return good;
    }

    // Tries again a few times: a drive that was asleep or a dirty disc often answers the second time.
    bool read_sure(uint32_t sector, void* to, uint32_t sectors) {
        for (int i = 0;; ++i) {
            if (read_disk(sector, to, sectors)) return true;
            if (i + 1 == kTries) return false;
            ++retries_;
            Os::pause(20u << (2 * i));
        }
    }

    // --- opening ---
    void release() {
        for (uint32_t i = 0; i < parts_; ++i) Os::close(files_[i]);
        parts_ = 0;
        gxb_mem_give(table_);
        gxb_mem_give(files_);
        gxb_mem_give(buffer_);
        table_ = nullptr;
        files_ = nullptr;
        buffer_ = nullptr;
        count_ = 0;
    }

    // Reads a part's header into the buffer and checks what every part has to have.
    int read_header(File file, uint32_t size, GxbPackProblem& problem) {
        if (size < kHeader) {
            problem.found = size;
            problem.expected = 0;
            return GXB_PACK_PART_SIZE;
        }
        bool good = false;
        for (int i = 0; i < kTries && !good; ++i) {
            if (i) Os::pause(20u << (2 * i));
            good = transfer(file, 0, buffer_, kHeader);
        }
        if (!good) return GXB_PACK_DISK_ERROR;
        const PartHeader& h = *reinterpret_cast<const PartHeader*>(buffer_);
        if (memcmp(h.magic, "GXBPACK", 8) != 0) {
            // The headers are written last, so an unfinished pack begins with zeros. Anything else is damage or another file.
            for (int i = 0; i < 8; ++i) {
                if (h.magic[i]) return GXB_PACK_BAD_HEADER;
            }
            return GXB_PACK_UNFINISHED;
        }
        Sha1 hash;
        hash.add(buffer_, kHeader - kDigest);
        if (!hash.matches(buffer_ + kHeader - kDigest)) return GXB_PACK_BAD_HEADER;
        memcpy(problem.tool, h.tool, sizeof h.tool);  // the version text stays in place in every format
        for (char& c : problem.tool) {
            if (c && (c < 0x20 || c > 0x7E)) c = '?';
        }
        if (h.version != kVersion) {
            problem.found = h.version;
            problem.expected = kVersion;
            return h.version < kVersion ? GXB_PACK_OLD : GXB_PACK_NEW;
        }
        return GXB_PACK_OK;
    }

    static bool sane(const PartHeader& h) {
        if (!h.part_sectors || h.part_sectors % kChunkSectors || h.part_sectors > kMaxPartSectors) return false;
        if (h.table_size < sizeof(TableHead) || h.table_size > kMaxTable || h.names_size > kMaxNames) return false;
        uint32_t parts = h.data_sectors / h.part_sectors + (h.data_sectors % h.part_sectors != 0);
        return h.part_count == (parts ? parts : 1) && h.part_count <= kMaxParts;
    }

    int open_parts(GxbPackProblem& problem) {
        File first;
        uint32_t size;
        int found = Os::open(0, first, size, written_);
        if (found) return found == 1 ? GXB_PACK_MISSING : GXB_PACK_DISK_ERROR;
        if (size >= kHeader) try_cache(first);
        int error = read_header(first, size, problem);
        if (!error) {
            memcpy(&header_, buffer_, sizeof header_);
            if (header_.part_index != 0) error = GXB_PACK_MIXED;
            else if (!sane(header_)) error = GXB_PACK_BAD_HEADER;
            else if (memcmp(header_.disc, "RMGE01\0", 8) != 0) error = GXB_PACK_WRONG_DISC;
        }
        if (!error) {
            problem.parts = header_.part_count;
            files_ = static_cast<File*>(take("pack handles", header_.part_count * static_cast<uint32_t>(sizeof(File))));
            if (!files_) error = GXB_PACK_NO_MEMORY;
        }
        if (error) {
            Os::close(first);
            return error;
        }
        files_[0] = first;
        parts_ = 1;
        const uint32_t parts = header_.part_count;
        // Missing parts first: that is the likelier mistake, and part_end() needs the real count.
        uint32_t last_size = size;
        for (uint32_t part = 0; part < parts; ++part) {
            problem.part = part;
            if (part) {
                uint64_t written;
                found = Os::open(part, files_[part], size, written);
                if (found) return found == 1 ? GXB_PACK_PART_MISSING : GXB_PACK_DISK_ERROR;
                parts_ = part + 1;
                written_ = written_ * 0x100000001b3u ^ written;
                error = read_header(files_[part], size, problem);
                if (error) return error;
                PartHeader h;
                memcpy(&h, buffer_, sizeof h);
                if (h.part_index != part) return GXB_PACK_MIXED;
                h.part_index = 0;
                if (memcmp(&h, &header_, sizeof h) != 0) return GXB_PACK_MIXED;
                last_size = size;
            }
            const uint32_t data = part + 1 < parts ? header_.part_sectors : end_sector() - (parts - 1) * header_.part_sectors;
            problem.expected = kHeader + data * kSector;
            problem.found = last_size;
            if (problem.found != problem.expected) return GXB_PACK_PART_SIZE;
        }
        problem.part = 0;
        problem.found = problem.expected = 0;
        return GXB_PACK_OK;
    }

    // Reads the table once, in pieces: hashes all of it, checks each entry and keeps the short form of those that are needed. The whole
    // table is never in memory.
    int read_table(GxbPackProblem& problem) {
        problem.part = parts_ - 1;
        TableHead head = {};
        uint8_t entry[sizeof(TableFile)];
        uint32_t used = 0, files_done = 0, kept = 0, archived = 0, filled = 0, room = 0;
        uint64_t last_hash = 0;
        bool have_head = false, good = true;
        Sha1 hash;
        const uint32_t size = header_.table_size;
        for (uint32_t at = 0; at < size;) {
            uint32_t piece = size - at < kStep ? size - at : kStep;
            if (!read_sure(table_sector() + at / kSector, buffer_, sectors_of(piece))) return GXB_PACK_DISK_ERROR;
            hash.add(buffer_, piece);
            const uint8_t* from = buffer_;
            uint32_t left = piece;
            at += piece;
            if (!have_head) {
                memcpy(&head, from, sizeof head);
                from += sizeof head;
                left -= sizeof head;
                have_head = true;
                uint64_t whole = sizeof head + static_cast<uint64_t>(head.files) * sizeof(TableFile) +
                                 static_cast<uint64_t>(head.scenes) * kScene + static_cast<uint64_t>(head.chunks) * kDigest;
                if (head.version != kVersion || head.data_sectors != header_.data_sectors || head.names_size != header_.names_size ||
                    whole != size || head.in_archives > head.files ||
                    head.chunks != (header_.data_sectors + kChunkSectors - 1) / kChunkSectors) {
                    return GXB_PACK_BAD_TABLE;
                }
                all_ = head.files;
                room = head.files - head.in_archives;
                if (room) {
                    table_ = static_cast<Entry*>(take("pack table", room * static_cast<uint32_t>(sizeof(Entry))));
                    if (!table_) return GXB_PACK_NO_MEMORY;
                }
            }
            while (left && files_done < head.files) {
                uint32_t n = sizeof entry - used < left ? sizeof entry - used : left;
                memcpy(entry + used, from, n);
                used += n;
                from += n;
                left -= n;
                if (used < sizeof entry) break;
                used = 0;
                TableFile f;
                memcpy(&f, entry, sizeof f);
                const uint64_t full = static_cast<uint64_t>(f.hash_high) << 32 | f.hash_low;
                const uint32_t sectors = sectors_of(f.stored_size);
                good &= !files_done || full > last_hash;
                good &= f.kind != 0 && f.kind < kEntryGpu && !(f.flags & ~(kFlagGpu | kFlagInArchive));
                // SEAM M06: a compressed file has another size in memory. When the format gets LZ4, the bigger one has to go into Entry,
                // and `step` unpacks from the buffer. Until then the prep tool writes none.
                good &= f.compression == 0 && f.loaded_size == f.stored_size;
                good &= f.first_sector <= header_.data_sectors && sectors <= header_.data_sectors - f.first_sector;
                last_hash = full;
                filled += sectors;
                ++files_done;
                if (f.flags & kFlagInArchive) {
                    ++archived;
                } else if (kept < room) {
                    Entry& e = table_[kept++];
                    e.hash_high = f.hash_high;
                    e.hash_middle = static_cast<uint16_t>(f.hash_low >> 16);
                    e.kind = static_cast<uint16_t>(f.kind | (f.flags & kFlagGpu ? kEntryGpu : 0));
                    e.first_sector = f.first_sector;
                    e.size = f.stored_size;
                } else {
                    good = false;
                }
            }
        }
        if (!hash.matches(header_.root) || !good || archived != head.in_archives || filled != header_.data_sectors) return GXB_PACK_BAD_TABLE;
        count_ = kept;
        problem.part = 0;
        return GXB_PACK_OK;
    }

    // --- the reading thread ---
    static void thread(void* self);  // at the end of this file, where the one Reader is

  public:
    void run() {
        for (;;) {
            Os::lock();
            GxbPackRead* r = pick();
            const bool quit = quit_, stop = quit || (r && r->cancel);
            if (r && r->priority != GXB_PACK_STREAM) soon_ = kNoSector;  // the load came first: too late to help it, and it wants the buffer
            Os::unlock();
            if (quit && !r) return;
            if (!r) {
                if (!read_soon()) Os::wait(work_);
                continue;
            }
            if (stop) {
                finish(*r, GXB_PACK_CANCELLED);
            } else if (r->job == kName) {
                finish(*r, look_up_name(r->sector, static_cast<char*>(r->to), r->size) ? GXB_PACK_DONE : GXB_PACK_FAILED);
            } else if (r->finished == r->size) {
                finish(*r, GXB_PACK_DONE);
            } else if (!step(*r)) {
                fail(*r);
            }
        }
    }

  private:
    // Nobody wants anything now: the beginning of the file that comes next, into the buffer where a load looks first. False: there is none.
    // One disk read, so whoever comes meanwhile waits no longer than for any other. An error shows when the file is really read.
    bool read_soon() {
        Os::lock();
        const uint32_t sector = soon_;
        soon_ = kNoSector;
        Os::unlock();
        if (sector == kNoSector) return false;
        if (sector - cached_first_ < cached_) return true;
        uint32_t sectors = part_end(part_of(sector)) - sector;
        const uint32_t own = own_end(sector) - sector;
        if (sectors > own) sectors = own;
        if (sectors > kStep / kSector) sectors = kStep / kSector;
        cached_ = 0;
        if (!read_disk(sector, buffer_, sectors)) return true;
        cached_first_ = sector, cached_ = sectors;
        return true;
    }

    // Under the lock. Reads stay in their list until they end, so one that is overtaken goes on where it was.
    GxbPackRead* pick() {
        if (cancels_) {
            for (GxbPackRead* list : first_) {
                for (GxbPackRead* r = list; r; r = r->next) {
                    if (r->cancel) return r;
                }
            }
        }
        for (GxbPackRead* list : first_) {
            if (list) return list;
        }
        return nullptr;
    }

    void submit(GxbPackRead& r) {
        const uint64_t end = static_cast<uint64_t>(r.sector) * kSector + r.offset + r.size;
        if (!running_ || (r.job == kRead && end > static_cast<uint64_t>(end_sector()) * kSector) ||
            r.priority < GXB_PACK_STREAM || r.priority > GXB_PACK_BACKGROUND) {
            gxb_fatal("pack: bad read, sector %u + %u, %u bytes, priority %d, pack open %d", r.sector, r.offset, r.size, r.priority, running_);
        }
        r.cancel = 0;
        r.finished = 0;
        r.next = nullptr;
        r.waiter = nullptr;
        Os::lock();
        r.state = GXB_PACK_WAITING;
        GxbPackRead** at = &first_[r.priority];
        while (*at) at = &(*at)->next;
        *at = &r;
        Os::unlock();
        Os::set(work_);
    }

    void finish(GxbPackRead& r, int state) {
        Os::lock();
        GxbPackRead** at = &first_[r.priority];
        while (*at != &r) at = &(*at)->next;
        *at = r.next;
        if (r.cancel) --cancels_;
        // From the moment the state changes the struct may be gone, so this comes last and nothing below looks at it.
        void (*done)(GxbPackRead*) = r.done;
        Event* waiter = static_cast<Event*>(r.waiter);
        __atomic_store_n(&r.state, state, __ATOMIC_RELEASE);
        if (waiter) Os::set(*waiter);
        Os::unlock();
        if (done) done(&r);
    }

    // Moves a read on by one disk read at most. False: the disk can't.
    bool step(GxbPackRead& r) {
        uint8_t* to = static_cast<uint8_t*>(r.to) + r.finished;
        const uint32_t left = r.size - r.finished;
        const uint64_t position = static_cast<uint64_t>(r.offset) + r.finished;
        const uint32_t sector = r.sector + static_cast<uint32_t>(position / kSector), skip = static_cast<uint32_t>(position % kSector);
        const uint32_t in_part = part_end(part_of(sector)) - sector;
        const bool stream = r.priority == GXB_PACK_STREAM;

        const bool ready = sector - cached_first_ < cached_;  // also false when `sector` is before the first
        if (!ready && !skip && left >= kSector && reinterpret_cast<uintptr_t>(to) % straight_align_ == 0) {
            uint32_t sectors = left / kSector;
            if (sectors > kStep / kSector) sectors = kStep / kSector;
            if (sectors > in_part) sectors = in_part;
            if (read_disk(sector, to, sectors)) {
                r.finished += sectors * kSector;
                return true;
            }
            // A bad place on the disk, a passing error, or memory that the drive's driver doesn't take: RXDK's own code says that such reads
            // need a buffer aligned like a sector. Our buffer is, so it tells which.
            ++retries_;
            cached_ = 0;
            if (!read_sure(sector, buffer_, sectors)) return false;
            if (read_disk(sector, to, sectors)) {
                r.finished += sectors * kSector;
                return true;
            }
            const uint32_t address = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(to));
            straight_align_ = (address & (0u - address)) * 2;  // more than this one had
            if (!straight_align_) straight_align_ = 0x80000000u;
            gxb_log("[pack] no reading straight into %p: from now on only into multiples of %u, the rest is copied", static_cast<void*>(to),
                    straight_align_);
            cached_first_ = sector;
            cached_ = sectors;
            copy(r, to, buffer_, sectors * kSector, left);
            return true;
        }
        if (ready) {
            copy(r, to, buffer_ + (sector - cached_first_) * kSector + skip, (cached_ - (sector - cached_first_)) * kSector - skip, left);
            return true;
        }
        uint32_t needed = left > kStep ? kStep / kSector : sectors_of(skip + left);
        if (stream) {
            // Its ends don't push out what a load has read ahead.
            if (needed > kEdge / kSector) needed = kEdge / kSector;
            if (needed > in_part) needed = in_part;
            if (!read_sure(sector, edge_, needed)) return false;
            copy(r, to, edge_ + skip, needed * kSector - skip, left);
            return true;
        }
        // Reads on past what is asked for: in a load that is usually next. But not past the end of an archive or a large file: what is behind
        // it is seldom wanted, and nearly half of what a stage's start read was that. Small files are read together.
        uint32_t sectors = in_part < kStep / kSector ? in_part : kStep / kSector;
        const uint32_t end = own_end(sector);
        if (own_sectors_ > kSmall / kSector && sectors > end - sector) sectors = end - sector;
        if (needed > sectors) needed = sectors;
        cached_ = 0;
        if (!read_disk(sector, buffer_, sectors)) {
            // The bad place may be in what nobody asked for.
            ++retries_;
            sectors = needed;
            if (!read_sure(sector, buffer_, sectors)) return false;
        }
        cached_first_ = sector;
        cached_ = sectors;
        copy(r, to, buffer_ + skip, sectors * kSector - skip, left);
        return true;
    }

    static void copy(GxbPackRead& r, uint8_t* to, const uint8_t* from, uint32_t bytes, uint32_t left) {
        if (bytes > left) bytes = left;
        memcpy(to, from, bytes);
        r.finished += bytes;
        // What the disk wrote is in memory. What the CPU copies may stay in its cache, where the GPU doesn't look.
        if (gxb_gpu_can_see(to)) gxb_mem_cpu_wrote(to, bytes);
    }

    void fail(GxbPackRead& r) {
        const uint32_t sector = r.sector + static_cast<uint32_t>((static_cast<uint64_t>(r.offset) + r.finished) / kSector);
        const uint32_t part = part_of(sector);
        char name[256];
        if (!look_up_name(sector, name, sizeof name)) strcpy(name, "a file whose name can't be read either");
        // A full check at the next start will say which part to copy again.
        Os::unmark();
        gxb_log("[pack] P%02d disk error: can't read %s, part %u at sector %u, after %d tries", GXB_PACK_DISK_ERROR, name, part,
                sector - part * header_.part_sectors, kTries);
        if (!r.may_fail) gxb_fatal("disk error (P%02d): can't read %s in part %u of the game pack", GXB_PACK_DISK_ERROR, name, part);
        finish(r, GXB_PACK_FAILED);
    }

    // On the reading thread, with the small buffer. The table says which file number it is, the names are in the same order.
    bool look_up_name(uint32_t sector, char* out, uint32_t room) {
        out[0] = '\0';
        uint32_t number = 0xFFFFFFFFu, seen = 0, used = 0;
        uint8_t entry[sizeof(TableFile)];
        uint32_t skip = sizeof(TableHead);
        for (uint32_t at = 0; at < header_.table_size && seen < all_ && number == 0xFFFFFFFFu; at += kEdge) {
            uint32_t bytes = header_.table_size - at < kEdge ? header_.table_size - at : kEdge;
            if (!read_disk(table_sector() + at / kSector, edge_, sectors_of(bytes))) return false;
            for (uint32_t i = skip; i < bytes && seen < all_; ++i) {
                entry[used++] = edge_[i];
                if (used < sizeof entry) continue;
                used = 0;
                TableFile f;
                memcpy(&f, entry, sizeof f);
                if (sector >= f.first_sector && sector - f.first_sector < sectors_of(f.stored_size)) {
                    number = seen;
                    break;
                }
                ++seen;
            }
            skip = 0;
        }
        if (number == 0xFFFFFFFFu) return false;
        for (uint32_t at = 0; at < header_.names_size; at += kEdge) {
            uint32_t bytes = header_.names_size - at < kEdge ? header_.names_size - at : kEdge;
            if (!read_disk(names_sector() + at / kSector, edge_, sectors_of(bytes))) break;
            for (uint32_t i = 0; i < bytes; ++i) {
                char c = static_cast<char>(edge_[i]);
                if (number) {
                    number -= c == '\0';
                } else {
                    if (c == '\0') {
                        out[used < room ? used : room - 1] = '\0';
                        return used != 0;
                    }
                    if (used < room) out[used] = c >= 0x20 && c <= 0x7E ? c : '?';
                    ++used;
                }
            }
        }
        out[0] = '\0';
        return false;
    }

    // --- checking, on the caller's thread ---
    int check_with(Check& work, uint32_t first, uint32_t sectors, int (*progress)(unsigned, unsigned), GxbPackProblem& problem) {
        const uint32_t all = header_.data_sectors;
        const bool whole = sectors == 0;
        if (first > all) first = all;
        if (whole || sectors > all - first) sectors = all - first;
        const uint32_t chunk = whole ? 0 : first / kChunkSectors;
        const uint32_t chunk_end = whole ? sectors_to_chunks(all) : sectors_to_chunks(first + sectors);
        const uint64_t start = gxb_time_ns(), disk_start = disk_ns_;

        // The table was right when the pack was opened. If the disk gives other hashes now, that shows as damage too.
        TableHead head;
        int error = fetch(work, table_sector(), 0, sizeof head, problem);
        if (error) return error;
        memcpy(&head, work.hashes, sizeof head);
        const uint32_t hashes_at = sizeof head + all_ * static_cast<uint32_t>(sizeof(TableFile)) + head.scenes * kScene;
        const uint32_t batch = kEdge / kDigest;

        GxbPackRead reads[2] = {};
        const uint32_t begin = chunk * kChunkSectors, end = chunk_end * kChunkSectors < all ? chunk_end * kChunkSectors : all;
        uint32_t asked = begin, last_bad_part = 0xFFFFFFFFu;
        Sha1 hash;
        for (int i = 0; i < 2; ++i) asked += ask(work, reads[i], i, asked, end);
        int now = 0;
        for (uint32_t at = begin; at < end; now ^= 1) {
            GxbPackRead& r = reads[now];
            if (wait(r) != GXB_PACK_DONE) {
                cancel(reads[now ^ 1]);
                wait(reads[now ^ 1]);
                return disk_error(r, problem);
            }
            hash.add(work.data[now], r.size);
            const uint32_t done = r.size / kSector;
            asked += ask(work, r, now, asked, end);
            at += done;
            if (at % kChunkSectors && at != end) {
                if (progress && progress(at / kChunkSectors - chunk, chunk_end - chunk)) {
                    for (GxbPackRead& other : reads) cancel(other), wait(other);
                    return problem.bad_parts ? GXB_PACK_BAD_DATA : GXB_PACK_STOPPED;
                }
                continue;
            }

            const uint32_t number = (at - 1) / kChunkSectors, in_batch = (number - chunk) % batch;
            if (in_batch == 0) {
                uint32_t count = chunk_end - number < batch ? chunk_end - number : batch;
                error = fetch(work, table_sector(), hashes_at + number * kDigest, count * kDigest, problem);
                if (error) {
                    for (GxbPackRead& other : reads) cancel(other), wait(other);
                    return error;
                }
            }
            if (!hash.matches(work.hashes + in_batch * kDigest)) {
                const uint32_t part = part_of(number * kChunkSectors);
                char name[256];
                name_at(number * kChunkSectors, name, sizeof name);
                gxb_log("[pack] P%02d damaged: part %u, MiB %u of the data, from %s on", GXB_PACK_BAD_DATA, part, number, name);
                if (!problem.bad_parts) {
                    problem.part = part;
                    memcpy(problem.file, name, sizeof name);
                }
                if (part != last_bad_part) ++problem.bad_parts;
                ++problem.bad_chunks;
                last_bad_part = part;
            }
            gxb_watchdog_progress();
            if (progress && progress(number - chunk + 1, chunk_end - chunk)) {
                for (GxbPackRead& other : reads) cancel(other), wait(other);
                return problem.bad_parts ? GXB_PACK_BAD_DATA : GXB_PACK_STOPPED;
            }
        }
        const uint32_t took = static_cast<uint32_t>((gxb_time_ns() - start) / 1000000u);
        const uint32_t disk = static_cast<uint32_t>((disk_ns_ - disk_start) / 1000000u);
        gxb_log("[pack] checked %u MiB in %u ms, the disk was busy for %u of them, damaged parts: %u", chunk_end - chunk, took, disk,
                problem.bad_parts);

        if (whole) {
            for (uint32_t at = 0; at < header_.names_size; at += kStep) {
                uint32_t bytes = header_.names_size - at < kStep ? header_.names_size - at : kStep;
                if (!get(reads[0], work.data[0], names_sector(), at, bytes)) return disk_error(reads[0], problem);
                hash.add(work.data[0], bytes);
            }
            if (!hash.matches(head.names_sha1) && !problem.bad_parts) {
                gxb_log("[pack] P%02d damaged: the names, at the end of part %u", GXB_PACK_BAD_DATA, parts_ - 1);
                problem.part = parts_ - 1;
                problem.bad_parts = 1;
            }
        }
        return problem.bad_parts ? GXB_PACK_BAD_DATA : GXB_PACK_OK;
    }

    static uint32_t sectors_to_chunks(uint32_t sectors) { return sectors / kChunkSectors + (sectors % kChunkSectors != 0); }

    // Starts the next piece of a check. Pieces end where chunks do, because a chunk is a whole number of them.
    uint32_t ask(Check& work, GxbPackRead& r, int buffer, uint32_t sector, uint32_t end) {
        uint32_t sectors = end - sector < kStep / kSector ? end - sector : kStep / kSector;
        r = {};
        if (!sectors) return 0;  // state IDLE: waiting for it ends at once
        r.sector = sector;
        r.to = work.data[buffer];
        r.size = sectors * kSector;
        r.priority = GXB_PACK_LOAD;
        r.may_fail = 1;
        read(r);
        return sectors;
    }

    bool get(GxbPackRead& r, void* to, uint32_t sector, uint32_t offset, uint32_t bytes) {
        r = {};
        r.sector = sector;
        r.offset = offset;
        r.to = to;
        r.size = bytes;
        r.priority = GXB_PACK_LOAD;
        r.may_fail = 1;
        read(r);
        return wait(r) == GXB_PACK_DONE;
    }

    int fetch(Check& work, uint32_t sector, uint32_t offset, uint32_t bytes, GxbPackProblem& problem) {
        GxbPackRead r;
        return get(r, work.hashes, sector, offset, bytes) ? GXB_PACK_OK : disk_error(r, problem);
    }

    int disk_error(const GxbPackRead& r, GxbPackProblem& problem) {
        const uint32_t sector = r.sector + (r.offset + r.finished) / kSector;
        problem.part = part_of(sector);
        problem.bad_parts = 0;
        name_at(sector, problem.file, sizeof problem.file);
        return GXB_PACK_DISK_ERROR;
    }

    void fill_mark(char (&out)[40]) const {
        const uint32_t layout[3] = {kVersion, header_.part_sectors, end_sector()};
        memcpy(out, header_.root, kDigest);
        memcpy(out + 20, layout, 12);
        memcpy(out + 32, &written_, 8);
    }

    // No initial values: they are all zero, and this way `reader` needs no constructor before main.
    bool running_;
    volatile bool quit_;
    bool cache_blind_;          // the cache doesn't notice what the disk writes
    uint32_t straight_align_;   // memory on this boundary is read into without a copy
    PartHeader header_;
    uint32_t parts_, count_, all_;
    uint64_t written_;
    File* files_;
    Entry* table_;
    uint8_t* buffer_;  // sectors cached_first_ to cached_first_ + cached_ of the pack
    uint8_t* edge_;
    uint32_t cached_first_, cached_;
    uint32_t own_first_, own_sectors_;  // the rest of a file, own_end()
    uint32_t soon_;
    GxbPackRead* first_[3];
    int cancels_;
    Event work_;
    // Written by the reading thread only; a reader on another thread may see a torn 64-bit value, which only a log line shows.
    uint32_t disk_reads_, retries_;
    uint64_t disk_bytes_, disk_ns_, longest_ns_;
    uint32_t told_reads_;  // in the last report()
    uint64_t told_bytes_, told_ns_;
};

inline Reader<Os> reader;

template <class T>
void Reader<T>::thread(void*) {
    reader.run();
}

}  // namespace gxb::pack

extern "C" {

int gxb_pack_open(GxbPackProblem* problem) {
    GxbPackProblem own;
    return gxb::pack::reader.open(problem ? *problem : own);
}
int gxb_pack_is_open(void) { return gxb::pack::reader.is_open(); }
void gxb_pack_close(void) { gxb::pack::reader.close(); }
void gxb_pack_report(const char* what) { gxb::pack::reader.report(what); }
void gxb_pack_info(GxbPackInfo* info) { gxb::pack::reader.info(*info); }
int gxb_pack_find(const char* path, GxbPackFile* file) { return gxb::pack::reader.find(path, *file); }
unsigned gxb_pack_sectors(unsigned sector) { return gxb::pack::reader.sectors(sector); }
void gxb_pack_read(GxbPackRead* read) { gxb::pack::reader.read(*read); }
int gxb_pack_wait(GxbPackRead* read) { return gxb::pack::reader.wait(*read); }
void gxb_pack_soon(unsigned sector) { gxb::pack::reader.soon(sector); }
void gxb_pack_cancel(GxbPackRead* read) { gxb::pack::reader.cancel(*read); }
void gxb_pack_read_now(unsigned sector, unsigned offset, void* to, unsigned size) {
    GxbPackRead read = {};
    read.sector = sector;
    read.offset = offset;
    read.to = to;
    read.size = size;
    read.priority = GXB_PACK_LOAD;
    gxb::pack::reader.read(read);
    gxb::pack::reader.wait(read);
}
int gxb_pack_check(unsigned first_sector, unsigned sector_count, int (*progress)(unsigned, unsigned), GxbPackProblem* problem) {
    GxbPackProblem own;
    return gxb::pack::reader.check(first_sector, sector_count, progress, problem ? *problem : own);
}
int gxb_pack_was_checked(void) { return gxb::pack::reader.was_checked(); }
void gxb_pack_mark_checked(int passed) { gxb::pack::reader.mark_checked(passed != 0); }
int gxb_pack_name_at(unsigned sector, char* out, unsigned size) { return gxb::pack::reader.name_at(sector, out, size); }
unsigned gxb_save_room_kb(void) { return gxb::pack::Os::room_kb(); }

}

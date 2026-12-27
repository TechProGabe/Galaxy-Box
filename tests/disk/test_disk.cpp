// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a slow hard disk does to the game: test_disk <stock | fast>. docs/performance.md, "The hard disk".
//
// Real: the pack's reader (gxb/pack_core.h) on a pack of 1.3 GB that is made up as it is read, the log's buffer (gxb/log_core.h), a movie's
// buffers (src/sdk/thp/movie.cpp). Written again here, by the numbers of the real ones: the game's loader (load.cpp and FileLoaderThread.cpp),
// music (stream.cpp), late sounds (waves.cpp), the log's writer and the black box. They share one disk (disk.h) in made-up time (sim.h).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <map>
#include <random>
#include <string>

#include "disk.h"
#include "sim.h"

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/log_core.h"
#include "gxb/mem.h"
#include "gxb/pack.h"
#include "gxb/watchdog.h"
#include "sdk/thp/movie.h"

namespace {

// --- where things are -------------------------------------------------------------------------------------------------------------
// Bytes of the disk. An Xbox's own disk has 2.75 GB of system and cache partitions, then E:, with the game and the log. On a larger one the
// game is on F:, behind the first 8 GB.
struct Places {
    double pack, folder, table, log;
};
constexpr Places kOnStock = {3.4e9, 2.80e9, 2.75e9, 5.4e9}, kOnFast = {9.0e9, 2.80e9, 2.75e9, 5.4e9};
Places places;
HardDisk* disk;

constexpr uint32_t kSector = 2048, kChunk = 512;  // sectors in a MiB

struct File {
    std::string path;
    uint32_t sector, bytes;
};
std::vector<File> files;  // in the pack's order, by path
uint32_t data_sectors;
std::vector<uint8_t> head_bytes, table_bytes, names_bytes;
constexpr uint32_t kMovieFrame = 36 * 1024, kMovieFrames = 1800;  // about 1 MB/s
uint32_t movie_sector;

// --- the log ----------------------------------------------------------------------------------------------------------------------
gxb::core::Ring<8192> ring;
uint32_t log_writes;
std::map<std::string, unsigned> said;

void add_line(const char* format, va_list args) {
    char line[gxb::core::kLine];
    const uint32_t length = gxb::core::make_line(line, static_cast<uint32_t>(sim::now), format, args);
    ring.push(line, length);
    if (getenv("GXB_SHOW")) fwrite(line, 1, length, stdout);
}

}  // namespace

unsigned long long gxb_time_ns() { return static_cast<unsigned long long>(sim::now * 1e6); }

extern "C" {
void gxb_log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    add_line(format, args);
    va_end(args);
}
void gxb_log_fact(const char* format, ...) {
    va_list args;
    va_start(args, format);
    add_line(format, args);
    va_end(args);
}
void gxb_fatal(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    printf("\n");
    fflush(stdout);
    _exit(1);
}
int loading;
void gxb_watchdog_progress(void) {}
void gxb_watchdog_loading(int on) { loading += on ? 1 : -1; }
void gxb_mem_cpu_wrote(const void*, uint32_t) {}
uint32_t gxb_mem_budget(const char*) { return 820 * 1024; }
uint32_t gxb_mem_used(const char*) { return 0; }
void* gxb_mem_take_pages(const char*, const char*, uint32_t bytes, int) { return aligned_alloc(4096, (bytes + 4095) & ~4095u); }
void gxb_mem_give(void* block) { free(block); }
}

namespace gxb::pack {

// The bytes of the pack from `at` on.
void contents(uint32_t at, uint8_t* to, uint32_t bytes) {
    memset(to, 0, bytes);
    const auto part = [&](double from, const std::vector<uint8_t>& what) {
        for (uint32_t i = 0; i < bytes; ++i) {
            const double place = static_cast<double>(at) + i - from;
            if (place >= 0 && place < static_cast<double>(what.size())) to[i] = what[static_cast<size_t>(place)];
        }
    };
    const uint32_t table = 4096 + data_sectors * kSector;
    if (at < 4096) part(0, head_bytes);
    if (at + bytes > table) part(table, table_bytes), part(table + (table_bytes.size() + 2047) / 2048 * 2048.0, names_bytes);
    // The frames of the movie: how long the next one is, and the picture
    const uint32_t movie = 4096 + movie_sector * kSector;
    for (uint32_t frame = at > movie ? (at - movie) / kMovieFrame : 0; frame < kMovieFrames; ++frame) {
        const uint32_t begin = movie + frame * kMovieFrame;
        if (begin >= at + bytes) break;
        const uint8_t words[12] = {0, 0, kMovieFrame >> 8, 0, 0, 0, kMovieFrame >> 8, 0, 0, 0, 100, 0};
        for (uint32_t i = 0; i < sizeof words; ++i) {
            if (begin + i >= at && begin + i < at + bytes) to[begin + i - at] = words[i];
        }
    }
}

struct Os {
    using File = int;
    using Event = sim::Event;
    static int open(uint32_t part, File& file, uint32_t& size, uint64_t& written) {
        file = 0, written = 1;
        size = 4096 + (data_sectors + static_cast<uint32_t>((table_bytes.size() + 2047) / 2048 + (names_bytes.size() + 2047) / 2048)) * kSector;
        return part ? 1 : 0;
    }
    static bool read(File, uint32_t at, void* to, uint32_t bytes) {
        sim::sleep_until(disk->access(sim::now, places.pack + at, bytes));
        contents(at, static_cast<uint8_t*>(to), bytes);
        return true;
    }
    static void close(File) {}
    static void fence() {}
    static void write_back() {}
    static void lock() {}
    static void unlock() {}
    static void init(Event& event) { event = {}; }
    static void set(Event& event) { sim::set(event); }
    static void wait(Event& event) { sim::wait(event); }
    static bool start(void (*body)(void*)) {
        sim::spawn(8, [body] { body(nullptr); });
        return true;
    }
    static void join() {}
    static void pause(uint32_t ms) { sim::sleep(ms); }
    static bool mark(char (&)[40], bool) { return false; }
    static void unmark() {}
    static unsigned room_kb() { return 100000; }
};

}  // namespace gxb::pack

#include "gxb/pack_core.h"

namespace {

using sim::now;

// --- the made-up pack ----------------------------------------------------------------------------------------------------------------
// 3,000 files that aren't in archives (docs/prep-tool.md), by path as the prep tool writes them. The sizes are made up so that a file of a
// stage has 100 KB on average, as in the owner's logs, most of them less.
std::mt19937 dice(5);
uint32_t some_size(double middle, double spread) {
    double sum = 0;  // about a normal distribution, and the same with every library
    for (int i = 0; i < 12; ++i) sum += dice() / 4294967296.0;
    return static_cast<uint32_t>(std::min(2.0e6, std::max(3000.0, middle * exp((sum - 6) * spread))));
}

std::vector<uint32_t> music, objects, layouts, banks;

template <class T>
void put(std::vector<uint8_t>& to, size_t at, T value) {
    memcpy(to.data() + at, &value, sizeof value);
}

void make_pack() {
    const auto add = [](const char* folder, int i, uint32_t bytes) {
        char path[64];
        snprintf(path, sizeof path, "%s%04d.arc", folder, i);
        files.push_back({path, data_sectors, bytes});
        data_sectors += (bytes + kSector - 1) / kSector;
        return static_cast<uint32_t>(files.size() - 1);
    };
    for (int i = 0; i < 80; ++i) music.push_back(add("audiores/stream/", i, 5'000'000));
    for (int i = 0; i < 48; ++i) banks.push_back(add("audiores/waves/", i, 300'000));
    for (int i = 0; i < 300; ++i) layouts.push_back(add("layoutdata/", i, some_size(46'000, 0.9)));
    movie_sector = files[add("moviedata/", 0, kMovieFrames * kMovieFrame)].sector;
    for (int i = 1; i < 6; ++i) add("moviedata/", i, 40'000'000);
    for (int i = 0; i < 2200; ++i) objects.push_back(add("objectdata/", i, some_size(56'000, 1.0)));
    for (int i = 0; i < 360; ++i) add("stagedata/", i, some_size(900'000, 0.8));

    using namespace gxb::pack;
    std::vector<std::pair<uint64_t, uint32_t>> order;
    for (uint32_t i = 0; i < files.size(); ++i) order.push_back({path_hash(files[i].path.c_str()), i});
    std::sort(order.begin(), order.end());
    const uint32_t count = static_cast<uint32_t>(files.size()), chunks = (data_sectors + kChunk - 1) / kChunk;
    names_bytes.assign(count, 0);
    table_bytes.assign(sizeof(TableHead) + count * sizeof(TableFile) + chunks * kDigest, 0);
    TableHead head = {};
    head.version = kVersion, head.files = count, head.chunks = chunks, head.data_sectors = data_sectors, head.names_size = count;
    memcpy(head.disc, "RMGE01", 6);
    put(table_bytes, 0, head);
    for (uint32_t i = 0; i < count; ++i) {
        const File& f = files[order[i].second];
        TableFile t = {};
        t.hash_low = static_cast<uint32_t>(order[i].first), t.hash_high = static_cast<uint32_t>(order[i].first >> 32);
        t.first_sector = f.sector, t.stored_size = t.loaded_size = f.bytes, t.kind = 2;
        put(table_bytes, sizeof head + i * sizeof t, t);
    }
    head_bytes.assign(4096, 0);
    PartHeader part = {};
    memcpy(part.magic, "GXBPACK", 8), memcpy(part.disc, "RMGE01", 6), memcpy(part.tool, "test", 4);
    part.version = kVersion, part.part_count = 1, part.part_sectors = kMaxPartSectors, part.data_sectors = data_sectors;
    part.table_size = static_cast<uint32_t>(table_bytes.size()), part.names_size = count;
    Sha1 root, whole;
    root.add(table_bytes.data(), part.table_size);
    root.finish(part.root);
    put(head_bytes, 0, part);
    whole.add(head_bytes.data(), 4096 - kDigest);
    whole.finish(head_bytes.data() + 4096 - kDigest);
}

// --- the loader ------------------------------------------------------------------------------------------------------------------------

struct Request {
    uint32_t file;
    bool ready = false, begun = false, done = false, wanted = false;
    sim::Event over;
};
std::vector<std::unique_ptr<Request>> requests;
Request* pick();
sim::Event asked;
std::vector<uint8_t> memory(2'100'000 + 64);
uint8_t* room() { return memory.data() + (-reinterpret_cast<uintptr_t>(memory.data()) & 31); }

struct Load {
    GxbPackRead read;
    uint32_t sector, at, bytes;  // of the archive; where the next file begins
    uint32_t file, done;         // the file that is being read
    std::vector<uint32_t> sizes;
    size_t next = 0;
    sim::Event over;
};
void load_goes_on(Load& l) {
    if (l.done == l.file) {
        if (l.next == l.sizes.size()) return sim::set(l.over);
        l.at += (l.file + kSector - 1) / kSector * kSector;
        l.file = l.sizes[l.next++], l.done = 0;
    }
    l.read = {};
    l.read.sector = l.sector + (l.at + l.done) / kSector;
    l.read.to = room() + l.at + l.done;
    l.read.size = std::min(l.file - l.done, 1024u * 1024);
    l.read.priority = GXB_PACK_LOAD;
    l.read.user = &l;
    l.read.done = [](GxbPackRead* r) {
        Load& load = *static_cast<Load*>(r->user);
        load.done += r->size;
        load_goes_on(load);
    };
    gxb_pack_read(&l.read);
}

struct {
    unsigned loads, reads;
    double bytes, ms, worst;
} told;

// load_file() in src/sdk/dvd/load.cpp: a look at the list, all of it, then a read for each file.
void load(uint32_t number) {
    const File& f = files[number];
    const double start = now;
    GxbPackInfo before, after;
    gxb_pack_info(&before);
    gxb_watchdog_loading(1);
    uint8_t head[32];
    gxb_pack_read_now(f.sector, 0, head, sizeof head);
    Load l = {};
    l.sector = f.sector, l.at = 0;
    // The list, then files of uneven size: a third of what is left each, so an archive has a few
    uint32_t left = f.bytes, list = std::min(left, 1000 + left / 64);
    l.file = list, l.done = 0;
    left -= std::min(left, (list + kSector - 1) / kSector * kSector);
    while (left) {
        uint32_t part = left < 6000 ? left : left / 3 + number % 1000;
        l.sizes.push_back(part);
        left -= std::min(left, (part + kSector - 1) / kSector * kSector);
    }
    load_goes_on(l);
    sim::wait(l.over);
    if (Request* const r = pick()) gxb_pack_soon(files[r->file].sector);
    sim::sleep(0.2 + f.bytes * 2e-6);  // addresses and checks
    gxb_watchdog_loading(0);
    gxb_pack_info(&after);
    gxb_log("[load] /%s: %u bytes in %u files, %u disk reads, %u ms", f.path.c_str(), f.bytes, static_cast<unsigned>(l.sizes.size() + 1), after.disk_reads - before.disk_reads,
            static_cast<unsigned>(now - start));
    ++told.loads, told.reads += after.disk_reads - before.disk_reads, told.bytes += f.bytes, told.ms += now - start, told.worst = std::max(told.worst, now - start);
    static unsigned many;
    if (++many >= 20 && !pick()) many = 0, gxb_pack_report(f.path.c_str());
    sim::sleep(0.3);  // mounted, and the next request taken
}

// gxbNextRequest() in src/sdk/dvd/scene_files.cpp: what somebody waits for, else the one that was asked for first
Request* pick() {
    Request* first = nullptr;
    for (auto& r : requests) {
        if (r->begun) continue;
        if (r->wanted) return r.get();
        if (!first) first = r.get();
    }
    return first;
}

void loader() {
    for (;;) {
        Request* const r = pick();
        if (!r) {
            sim::wait(asked);
            continue;
        }
        r->begun = true;
        load(r->file);
        r->done = true;
        sim::set(r->over);
    }
}

Request& ask(uint32_t file) {
    requests.push_back(std::make_unique<Request>());
    requests.back()->file = file, requests.back()->ready = true;
    sim::set(asked);
    return *requests.back();
}
void receive(Request& r) {
    r.wanted = true;
    while (!r.done) sim::wait(r.over);
}

// --- the log's thread and the black box -----------------------------------------------------------------------------------------------------
// A write goes to the data, and flushing it to the file's entry in its folder. A new cluster of 16 KB is noted in the table, too.
void write(double place, uint32_t from, uint32_t bytes) {
    disk->access(now, place + from, bytes);
    double until = disk->access(now, places.folder, 512);
    if (from / 16384 != (from + bytes) / 16384) until = disk->access(now, places.table, 512);
    sim::sleep_until(until);
}

void log_writer() {
    gxb::core::Batch batch = {};
    for (;;) {
        sim::sleep(50);
        if (!batch.due(ring.head - ring.written, sizeof ring.data / 2, static_cast<uint32_t>(now))) continue;
        ++log_writes;
        gxb::core::drain(ring, [](const char*, uint32_t length, uint32_t at) { return write(places.log, at, length), true; });
    }
}
void black_box() {
    for (;;) {
        sim::sleep(1000);
        sim::sleep_until(disk->access(now, places.log + 1e6, 512));
    }
}

// --- sound -------------------------------------------------------------------------------------------------------------------------------------

struct Stream {
    uint32_t file, channels;
    uint32_t stride = 0, ring_rows = 0;
    double position = 0;                    // rows
    uint32_t filled = 0;
    bool playing = false, dry = false;
    double silent_ms = 0;
    unsigned dried = 0, rows = 0;
    double worst = 0;
    explicit Stream(uint32_t f, uint32_t c) : file(f), channels(c) {
        const uint32_t block = 0x2760;
        stride = (0x20 + block * c + kSector - 1) / kSector * kSector, ring_rows = 20 / c;
    }
};
std::vector<Stream> streams;

struct Note {
    GxbPackRead read;
    double began;
    bool busy;
};
struct {
    unsigned notes, late, missed;
    double worst;
} sounds;

constexpr double kStepMs = 2.5, kRowMs = 560;

// The audio thread: each stream as in stream.cpp, one read for both of them. And notes whose wave isn't in memory, `per_second` of them.
void audio(const double& per_second, const uint32_t& ahead) {
    static GxbPackRead read;
    static uint8_t row[64 * 1024 + 32], buffers[3][34 * 1024 + 32];
    static Note notes[3];
    static uint32_t ahead_done;
    const auto align = [](uint8_t* p) { return p + (-reinterpret_cast<uintptr_t>(p) & 31); };
    struct Waiting { uint32_t file, sector, bytes; double began; };
    std::vector<Waiting> waiting;  // notes that found all three reads busy
    Stream* reader = nullptr;
    double since = 0, next_note = now + 100;
    uint32_t bank = 0;
    for (;;) {
        sim::sleep(kStepMs);
        if (reader && read.state != GXB_PACK_WAITING) {
            ++reader->filled, ++reader->rows, reader->worst = std::max(reader->worst, now - since);
            reader = nullptr;
        }
        Stream* hungry = nullptr;
        for (Stream& s : streams) {
            const uint32_t ready = std::min(4u, s.ring_rows - 1);
            if (s.playing && !s.dry) s.position += kStepMs / kRowMs;
            if (s.dry) s.silent_ms += kStepMs;
            const double ahead_rows = s.filled - s.position;
            if (!s.playing || s.dry) {
                if (ahead_rows >= ready - 1 + 0.1) s.playing = true, s.dry = false;
            } else if (ahead_rows <= 0.06) {
                s.dry = true, ++s.dried;
            }
            if (s.filled < s.ring_rows + static_cast<uint32_t>(std::max(0.0, s.position - 0.1)) && (!hungry || ahead_rows < hungry->filled - hungry->position)) hungry = &s;
        }
        if (!reader && hungry) {
            reader = hungry, since = now;
            read = {};
            read.sector = files[hungry->file].sector + 1, read.offset = hungry->filled % 90 * hungry->stride;
            read.to = align(row), read.size = hungry->stride, read.priority = GXB_PACK_STREAM;
            gxb_pack_read(&read);
        }
        int used = 0;
        for (Note& n : notes) {
            if (n.busy && n.read.state != GXB_PACK_WAITING) {
                n.busy = false;
                if (n.began > 0) {
                    ++sounds.late, sounds.worst = std::max(sounds.worst, now - n.began);
                    if (now - n.began > 500) ++sounds.missed;
                }
            }
            used += n.busy;
        }
        const auto start = [&](uint32_t file, uint32_t sector, uint32_t bytes, double began) {  // there is a free one
            for (int i = 0; i < 3; ++i) {
                Note& n = notes[i];
                if (n.busy) continue;
                n = {{}, began, true};
                n.read.sector = files[file].sector + sector, n.read.to = align(buffers[i]);
                n.read.size = bytes, n.read.priority = GXB_PACK_STREAM;
                gxb_pack_read(&n.read);
                return;
            }
        };
        // A scene's waves, read ahead
        for (; ahead_done < ahead && used < 2; ++ahead_done, ++used, ++bank) start(banks[20 + bank / 8 % 6], bank % 8 * 16, 32 * 1024, 0);
        if (per_second <= 0) next_note = now + 100;
        if (now >= next_note) {
            next_note += 1000 / per_second * (0.2 + 1.6 * (dice() / 4294967296.0));
            ++sounds.notes;
            const size_t bank_of_note = dice() % 26;
            const uint32_t from = static_cast<uint32_t>(dice() % 120), sectors = static_cast<uint32_t>(1 + dice() % 12);
            waiting.push_back({banks[bank_of_note], from, sectors * kSector, now});
        }
        for (; !waiting.empty() && used < 3; ++used) {
            const Waiting w = waiting.front();
            waiting.erase(waiting.begin());
            start(w.file, w.sector, w.bytes, w.began);
        }
    }
}

// --- what is measured --------------------------------------------------------------------------------------------------------------------------

struct Since {
    double at = now, busy = disk->busy_ms, read = disk->bytes;
    unsigned seeks = disk->seeks, requests = disk->requests, writes = log_writes;
    Since() { told = {}, sounds = {}; for (Stream& s : streams) s.dried = 0, s.worst = 0, s.rows = 0, s.silent_ms = 0; }
    void tell(const char* what) const {
        const double s = (now - at) / 1000;
        unsigned dried = 0;
        double row = 0;
        for (const Stream& x : streams) dried += x.dried, row = std::max(row, x.worst);
        printf("%-22s %7.2f s  seeks %5u  disk busy %3.0f%%  %5.1f MB  log writes %4u  dry %u, a row took %3.0f ms  late sounds %u, at most %3.0f ms, missed %u\n", what, s,
               disk->seeks - seeks, (disk->busy_ms - busy) / (now - at) * 100, (disk->bytes - read) / 1e6, log_writes - writes, dried, row, sounds.late, sounds.worst, sounds.missed);
        if (told.loads) {
            printf("%-22s %u loads, %.1f MB in %u reads, %.2f s in them, %.1f ms each, the slowest %.0f\n", "", told.loads, told.bytes / 1e6, told.reads, told.ms / 1000, told.ms / told.loads, told.worst);
        }
    }
};

// For run.py
void result(const char* name, double value) { printf("= %s %.1f\n", name, value); }

std::vector<uint32_t> some(const std::vector<uint32_t>& from, size_t count) {
    std::vector<uint32_t> all = from;
    for (size_t i = 0; i < count; ++i) std::swap(all[i], all[i + dice() % (all.size() - i)]);
    all.resize(count);
    return all;
}

double notes_a_second;
uint32_t waves_ahead;

// The screen is black: all files are asked for at once, the objects are made one after another and each waits for its own.
void stage_start() {
    waves_ahead += 64;
    std::vector<Request*> mine;
    const size_t stage = files.size() - 1 - dice() % 300;
    for (size_t i = 0; i < 3; ++i) mine.push_back(&ask(static_cast<uint32_t>(stage - i)));
    for (Request* r : mine) receive(*r);
    mine.clear();
    std::vector<uint32_t> all = some(objects, 190);
    for (uint32_t f : some(layouts, 18)) all.insert(all.begin() + dice() % all.size(), f);
    for (uint32_t f : all) mine.push_back(&ask(f));
    for (Request* r : mine) receive(*r), sim::sleep(4);
}

}  // namespace

int main(int argc, char** argv) {
    const DiskProfile& profile = argc > 1 && !strcmp(argv[1], "fast") ? kFast : kStock;
    HardDisk model(profile);
    disk = &model, places = &profile == &kFast ? kOnFast : kOnStock;
    make_pack();
    sim::run([&] {
        GxbPackProblem problem;
        if (gxb_pack_open(&problem)) gxb_fatal("the made-up pack doesn't open: %d", problem.error);
        printf("%s disk, a pack of %.0f MB with %zu files\n", profile.name, data_sectors * 2048.0 / 1e6, files.size());
        sim::spawn(15, log_writer);
        sim::spawn(1, black_box);
        sim::spawn(13, loader);
        sim::spawn(2, [] { audio(notes_a_second, waves_ahead); });

        // The files that are always there, before the first picture of the game
        {
            Since t;
            std::vector<Request*> mine;
            for (uint32_t f : some(layouts, 60)) mine.push_back(&ask(f));
            for (uint32_t f : some(objects, 96)) mine.push_back(&ask(f));
            for (Request* r : mine) receive(*r);
            t.tell("start of the game");
            result("start_s", (now - t.at) / 1000);
        }
        streams.emplace_back(music[11], 4);
        streams.emplace_back(music[60], 2);
        sim::sleep(3000);
        {
            Since t;
            for (int i = 0; i < 4; ++i) {
                const double from = now;
                stage_start();
                printf("  stage %d: %.2f s\n", i + 1, (now - from) / 1000);
            }
            t.tell("4 stage starts");
            result("stage_s", (now - t.at) / 4000), result("stage_seeks", (disk->seeks - t.seeks) / 4.0), result("dry", streams[0].dried + streams[1].dried);
            result("row_ms", std::max(streams[0].worst, streams[1].worst));
        }
        {
            // Play: two streams, sounds that aren't in memory, three lines in the log a second, and now and then a file that somebody waits for
            Since t;
            double worst = 0, sum = 0;
            notes_a_second = 5;
            const auto wanted = some(objects, 24);
            for (int i = 0; i < 720; ++i) {
                sim::sleep(1000.0 / 12);
                if (i % 4 == 0) gxb_log("[audio] something that is logged now and then: %u of %u, %u ms", 12u, 345u, 6u);
                if (i % 30 != 29) continue;
                const double from = now;
                receive(ask(wanted[static_cast<size_t>(i) / 30]));
                worst = std::max(worst, now - from), sum += now - from;
            }
            t.tell("a minute of play");
            printf("%-22s the picture waited for a file for %.0f ms at most, %.0f on average\n", "", worst, sum / 24);
            notes_a_second = 0;
            result("wait_ms", worst), result("late_ms", sounds.worst), result("missed", sounds.missed), result("play_seeks", disk->seeks - t.seeks);
        }
        {
            // A hundred files are on their way for later, and then one is needed at once
            Since t;
            double worst = 0;
            for (int i = 0; i < 4; ++i) {
                std::vector<Request*> later;
                for (uint32_t f : some(objects, 100)) later.push_back(&ask(f));
                sim::sleep(300);
                const double from = now;
                receive(ask(objects[dice() % objects.size()]));
                worst = std::max(worst, now - from);
                for (Request* r : later) receive(*r);
            }
            t.tell("100 files for later, 4x");
            printf("%-22s one that is needed at once takes %.0f ms at most\n", "", worst);
            result("at_once_ms", worst);
        }
        {
            // A movie, while the next stage's files load behind it
            Since t;
            streams.clear();
            static gxb::thp::Movie movie;
            gxb::thp::Info info = {};
            info.frames = kMovieFrames, info.buffer_bytes = kMovieFrame, info.first_bytes = kMovieFrame, info.rate = 29.97f, info.width = 640, info.height = 368, info.parts = 1;
            static std::vector<uint8_t> buffers(20 * kMovieFrame + 32);
            movie.start(info, kMovieFrames * kMovieFrame, buffers.data() + (-reinterpret_cast<uintptr_t>(buffers.data()) & 31));
            static GxbPackRead read;
            static void (*go_on)() = [] {
                gxb::thp::Read next;
                if (!movie.next_read(&next)) return;
                read = {};
                read.sector = movie_sector, read.offset = next.at, read.to = next.to, read.size = next.bytes, read.priority = GXB_PACK_STREAM;
                read.done = [](GxbPackRead*) { movie.read_done(true), go_on(); };
                gxb_pack_read(&read);
            };
            go_on();
            for (uint32_t f : some(objects, 200)) ask(f);
            int shown = -1;
            unsigned pictures = 0;
            for (;;) {
                sim::sleep(1001.0 / 60);
                go_on();
                if (!movie.step()) break;
                const int frame = movie.due();
                if (frame > shown) movie.shown(shown = frame), ++pictures;
            }
            t.tell("a movie, with loads");
            printf("%-22s %u pictures, %u dropped, it stood still %u times\n", "", pictures, movie.counts.dropped, movie.counts.waits);
            result("dropped", movie.counts.dropped + movie.counts.waits), result("lost_lines", ring.lost);
        }
        if (ring.lost) printf("%u lines of the log lost\n", ring.lost);
        fflush(stdout);
        _exit(0);
    });
}

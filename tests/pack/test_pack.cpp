// Tests of the pack reader and the boot check on a made-up disk. tests/pack/run.py builds and runs this and says what each part is for.
#include "sim.h"

#include <algorithm>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <random>
#include <sstream>
#include <utility>

#include "../../src/port/boot_check.cpp"
#include "../../src/port/splash_simple.cpp"
#include "gxb/pack_core.h"

using namespace gxb::pack;
using Parts = std::vector<sim::Part>;

// --- a second, simpler reading of the format, to compare with -----------------------------------------------------------

struct File {
    std::string path;
    uint32_t sector, size, kind, flags;
};
struct Model {
    PartHeader header;
    Bytes stream;             // data, table and names, not cut
    uint32_t table, names;    // where they start in `stream`
    std::vector<File> files;  // in table order
};

static uint32_t up(uint32_t bytes) { return (bytes + 2047) & ~2047u; }

static Model understand(const Parts& parts) {
    Model m;
    memcpy(&m.header, parts[0].data.data(), sizeof m.header);
    for (const sim::Part& p : parts) m.stream.insert(m.stream.end(), p.data.begin() + 4096, p.data.end());
    m.table = m.header.data_sectors * 2048;
    m.names = m.table + up(m.header.table_size);
    TableHead head;
    memcpy(&head, m.stream.data() + m.table, sizeof head);
    const char* name = reinterpret_cast<const char*>(m.stream.data() + m.names);
    for (uint32_t i = 0; i < head.files; ++i) {
        TableFile f;
        memcpy(&f, m.stream.data() + m.table + 64 + 24 * i, sizeof f);
        m.files.push_back({name, f.first_sector, f.stored_size, f.kind, f.flags});
        name += strlen(name) + 1;
    }
    return m;
}

static void sha1(const uint8_t* data, size_t size, uint8_t* out) {
    Sha1 hash;
    hash.add(data, static_cast<uint32_t>(size));
    hash.finish(out);
}

static void sign(Bytes& part) { sha1(part.data(), 4096 - 20, part.data() + 4096 - 20); }

static Parts cut(const PartHeader& header, const Bytes& stream, uint32_t part_sectors) {
    Parts parts;
    PartHeader h = header;
    h.part_sectors = part_sectors;
    h.part_count = std::max(1u, (h.data_sectors + part_sectors - 1) / part_sectors);
    for (uint32_t i = 0; i < h.part_count; ++i) {
        size_t from = static_cast<size_t>(i) * part_sectors * 2048, to = i + 1 < h.part_count ? from + part_sectors * 2048 : stream.size();
        sim::Part p;
        h.part_index = i;
        p.data.resize(4096);
        memcpy(p.data.data(), &h, sizeof h);
        sign(p.data);
        p.data.insert(p.data.end(), stream.begin() + static_cast<long>(from), stream.begin() + static_cast<long>(to));
        parts.push_back(p);
    }
    return parts;
}

// After changes to the table: makes all hashes right again.
static Parts resigned(Model m) {
    uint8_t* table = m.stream.data() + m.table;
    sha1(m.stream.data() + m.names, m.header.names_size, table + 0x20);
    sha1(table, m.header.table_size, m.header.root);
    return cut(m.header, m.stream, m.header.part_sectors);
}

struct Spec {
    std::string path;
    uint32_t size;
    uint8_t flags;
};

static Parts make(const std::vector<Spec>& specs, uint32_t part_mib) {
    Model m = {};
    memcpy(m.header.magic, "GXBPACK", 8);
    m.header.version = kVersion;
    m.header.part_sectors = part_mib * 512;
    memcpy(m.header.tool, "test", 5);
    memcpy(m.header.disc, "RMGE01", 7);
    std::map<uint64_t, std::pair<std::string, TableFile>> files;
    std::mt19937 random(7);
    TableHead head = {};
    head.version = kVersion;
    memcpy(head.disc, "RMGE01", 7);
    for (const Spec& s : specs) {
        const uint64_t hash = path_hash(s.path.c_str());
        const uint16_t kind = s.path.size() > 4 && s.path.rfind(".arc") == s.path.size() - 4 ? 2 : 1;
        files[hash] = {s.path, {static_cast<uint32_t>(hash), static_cast<uint32_t>(hash >> 32),
                                static_cast<uint32_t>(m.stream.size() / 2048), s.size, s.size, kind, s.flags, 0}};
        head.in_archives += (s.flags & 2) != 0;
        size_t at = m.stream.size();
        m.stream.resize(at + up(s.size));
        for (size_t i = 0; i < s.size; i += 4) {
            uint32_t word = static_cast<uint32_t>(random());
            memcpy(&m.stream[at + i], &word, std::min<size_t>(4, s.size - i));
        }
    }
    head.files = static_cast<uint32_t>(files.size());
    head.scenes = 1;
    head.data_sectors = m.header.data_sectors = static_cast<uint32_t>(m.stream.size() / 2048);
    head.chunks = (head.data_sectors + 511) / 512;
    Bytes table(64), names;
    for (auto& [hash, f] : files) {
        const uint8_t* raw = reinterpret_cast<const uint8_t*>(&f.second);
        table.insert(table.end(), raw, raw + 24);
        names.insert(names.end(), f.first.begin(), f.first.end());
        names.push_back(0);
    }
    uint32_t scene[4] = {0, 0, head.data_sectors, head.files};
    table.insert(table.end(), reinterpret_cast<uint8_t*>(scene), reinterpret_cast<uint8_t*>(scene) + 16);
    for (uint32_t i = 0; i < head.chunks; ++i) {
        uint8_t digest[20];
        size_t from = static_cast<size_t>(i) << 20;
        sha1(&m.stream[from], std::min<size_t>(1 << 20, m.stream.size() - from), digest);
        table.insert(table.end(), digest, digest + 20);
    }
    head.names_size = m.header.names_size = static_cast<uint32_t>(names.size());
    m.header.table_size = static_cast<uint32_t>(table.size());
    memcpy(table.data(), &head, 64);
    m.table = static_cast<uint32_t>(m.stream.size());
    table.resize(up(m.header.table_size));
    names.resize(up(m.header.names_size));
    m.names = m.table + static_cast<uint32_t>(table.size());
    m.stream.insert(m.stream.end(), table.begin(), table.end());
    m.stream.insert(m.stream.end(), names.begin(), names.end());
    return resigned(m);
}

static Parts load(const std::string& folder) {
    Parts parts;
    for (unsigned i = 0;; ++i) {
        std::ifstream in(folder + "/" + PartName(i).text, std::ios::binary);
        if (!in) return parts;
        sim::Part p;
        p.data.assign(std::istreambuf_iterator<char>(in), {});
        parts.push_back(p);
    }
}

static void save(const Parts& parts, const std::string& folder) {
    for (unsigned i = 0; i < parts.size(); ++i) {
        std::ofstream(folder + "/" + PartName(i).text, std::ios::binary)
            .write(reinterpret_cast<const char*>(parts[i].data.data()), static_cast<long>(parts[i].data.size()));
    }
}

static void open_good(const Parts& parts) {
    sim::parts = parts;
    GxbPackProblem problem;
    int error = gxb_pack_open(&problem);
    CHECK(error == GXB_PACK_OK, "error %d part %u found %u expected %u", error, problem.part, problem.found, problem.expected);
}

static void close_all() {
    gxb_pack_close();
    CHECK(sim::open_files == 0 && sim::memory == 0, "%d files, %u bytes left", sim::open_files.load(), sim::memory.load());
}

template <class T>
static uint8_t* aligned(std::vector<T>& v) {
    uint8_t* p = reinterpret_cast<uint8_t*>(v.data());
    return p + (32 - reinterpret_cast<uintptr_t>(p) % 32) % 32;
}

// --- every file, against the list that run.py made with its own parser ---------------------------------------------------

static void test_list(const std::string& folder, const std::string& list) {
    open_good(load(folder));
    GxbPackInfo info;
    gxb_pack_info(&info);
    const uint32_t quick = sim::reads;
    std::ifstream in(list);
    std::string line;
    uint32_t kept = 0, files = 0;
    std::vector<std::pair<unsigned, unsigned>> places;  // of the files found by path, and of all: the first sector, and one past the last
    unsigned end = 0;
    std::vector<uint8_t> memory;
    while (std::getline(in, line)) {
        std::istringstream row(line);
        std::string path, hash;
        uint32_t sector, size, kind, flags;
        std::getline(row, path, '\t');
        row >> sector >> size >> kind >> flags >> hash;
        GxbPackFile file = {};
        std::string shouted = "/" + path;
        for (char& c : shouted) c = static_cast<char>(toupper(c));
        const bool found = gxb_pack_find(files % 2 ? shouted.c_str() : path.c_str(), &file);
        CHECK(found == !(flags & 2), "%s", path.c_str());
        if (found) CHECK(file.sector == sector && file.size == size && file.kind == kind && file.gpu == static_cast<int>(flags & 1), "%s", path.c_str());
        kept += found;
        ++files;
        if (found && size) places.push_back({sector, 0});
        end = std::max(end, sector + (size + 2047) / 2048);
        // On a 32-byte boundary most of the time, as the game's heaps give it.
        memory.assign(size + 128, 0xAA);
        uint8_t* to = aligned(memory) + 32 + (files % 8 == 0 ? files % 32 : 0);
        gxb_pack_read_now(sector, 0, to, size);
        CHECK(to[-1] == 0xAA && to[size] == 0xAA, "%s: written past its memory", path.c_str());
        uint8_t digest[20];
        char text[41];
        sha1(to, size, digest);
        for (int i = 0; i < 20; ++i) snprintf(text + 2 * i, 3, "%02x", digest[i]);
        CHECK(hash == text, "%s: other contents", path.c_str());
        if (files % 16 == 0 && size) {
            char name[256];
            CHECK(gxb_pack_name_at(sector + (size - 1) / 2048, name, sizeof name) && path == name, "%s, not %s", name, path.c_str());
        }
    }
    CHECK(files && files == info.files && kept == info.kept, "%u of %u files, %u of %u kept", files, info.files, kept, info.kept);
    std::sort(places.begin(), places.end());
    for (size_t i = 0; i < places.size(); ++i) {
        const unsigned next = i + 1 < places.size() ? places[i + 1].first : end;
        CHECK(gxb_pack_sectors(places[i].first) == next - places[i].first, "sector %u: %u, not %u", places[i].first, gxb_pack_sectors(places[i].first), next - places[i].first);
    }
    GxbPackFile file;
    CHECK(!gxb_pack_find("no/such.file", &file) && !gxb_pack_find("", &file), "found a file that isn't there");
    GxbPackProblem problem;
    CHECK(gxb_pack_check(0, 0, nullptr, &problem) == GXB_PACK_OK, "part %u", problem.part);
    CHECK(sim::progress == info.data_mib, "%u", sim::progress);
    printf("  %u files in %u parts read back, %u found by path; opened with %u disk reads; table %u bytes, all %u, most %u with a full check%s\n",
           files, info.parts, kept, quick, info.table_bytes, info.all_bytes, sim::peak.load(), sim::blind_cache ? "; cache blind" : "");
    CHECK((sim::log.find("doesn't see disc transfers") != std::string::npos) == sim::blind_cache, "the cache");
    close_all();
}

// --- loads in the pack's order ------------------------------------------------------------------------------------------

static void test_order(const Parts& parts) {
    Model m = understand(parts);
    std::sort(m.files.begin(), m.files.end(), [](const File& a, const File& b) { return a.sector < b.sector; });
    open_good(parts);
    sim::reads = 0;
    std::vector<uint8_t> block(m.stream.size() + 32);
    for (const File& f : m.files) {
        gxb_pack_read_now(f.sector, 0, aligned(block), f.size);
        CHECK(memcmp(aligned(block), m.stream.data() + f.sector * 2048ull, f.size) == 0, "%s", f.path.c_str());
    }
    const uint32_t fewest = (m.table + 131071) / 131072;
    printf("  %zu files one after another: %u disk reads, %u would be the fewest\n", m.files.size(), sim::reads.load(), fewest);
    CHECK(sim::reads <= fewest * 2 + parts.size() * 2, "too many reads");
    close_all();
}

// The beginning of the next file comes by itself, and the load finds it there.
static void test_soon(const Parts& parts) {
    const Model m = understand(parts);
    sim::reset();
    open_good(parts);
    Bytes memory(300000 + 64);
    const uint32_t before = sim::reads;
    gxb_pack_soon(50);
    for (int i = 0; i < 5000 && sim::reads == before; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(sim::reads == before + 1, "%u reads", sim::reads - before);
    gxb_pack_read_now(50, 7, aligned(memory), 1000);
    CHECK(sim::reads == before + 1, "read again");
    CHECK(!memcmp(aligned(memory), m.stream.data() + 50 * 2048 + 7, 1000), "wrong bytes");
    gxb_pack_soon(50);           // there already
    gxb_pack_soon(0xFFFFFFF0u);  // no such place
    gxb_pack_read_now(900, 0, aligned(memory), 1000);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(sim::reads == before + 2, "%u reads", sim::reads - before);  // and none after a load that was quicker
    // A bad place is only told when somebody wants it
    sim::bad.push_back({0, 4096 + 200 * 2048, 4096 + 201 * 2048, 1});
    gxb_pack_soon(200);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    gxb_pack_read_now(200, 0, aligned(memory), 2048);
    CHECK(!memcmp(aligned(memory), m.stream.data() + 200 * 2048, 2048), "wrong bytes");
    sim::log.clear();
    gxb_pack_report("a test");
    CHECK(sim::log.find("[disk] a test: ") == 0, "no line about the disk");
    sim::log.clear();
    gxb_pack_report("nothing");
    CHECK(sim::log.empty(), "a line about nothing");
    close_all();
    gxb_pack_soon(50);           // closed
    printf("  the next file's first piece is there before it is asked for\n");
}

// --- many reads at once -------------------------------------------------------------------------------------------------

struct Slot {
    GxbPackRead read;
    std::vector<uint8_t> memory;
    uint8_t* to = nullptr;
    std::atomic<int> ended{0};
};

static void test_random(const Parts& parts, uint32_t seed, int rounds, bool faults) {
    const Model m = understand(parts);
    sim::reset();
    sim::seek_us = 30;
    sim::us_per_mb = 200;
    open_good(parts);
    if (faults) {
        std::mt19937 random(seed);
        for (int i = 0; i < 40; ++i) {
            uint32_t part = static_cast<uint32_t>(random() % parts.size()), at = static_cast<uint32_t>(random() % parts[part].data.size());
            sim::bad.push_back({part, at, at + 1, 1 + i % 3});
        }
    }
    std::atomic<int> done_count{0}, cancelled{0}, late{0};
    auto player = [&](uint32_t mine) {
        std::mt19937 random(mine);
        std::vector<Slot> slots(8);
        auto end = [&](Slot& s) {
            while (s.read.done && !s.ended) std::this_thread::yield();
            const int state = s.read.done ? s.read.state : gxb_pack_wait(&s.read);
            const uint32_t size = s.read.size;
            CHECK(state == GXB_PACK_DONE || (state == GXB_PACK_CANCELLED && s.read.cancel), "state %d", state);
            CHECK(s.to[-1] == 0xAA && s.to[size] == 0xAA, "written outside its memory");
            const uint8_t* right = m.stream.data() + s.read.sector * 2048ull + s.read.offset;
            if (state == GXB_PACK_DONE) CHECK(memcmp(s.to, right, size) == 0, "sector %u + %u, %u bytes", s.read.sector, s.read.offset, size);
            state == GXB_PACK_DONE ? ++done_count : ++cancelled;
            if (state == GXB_PACK_DONE && s.read.cancel) ++late;
        };
        for (int i = 0; i < rounds; ++i) {
            Slot& s = slots[random() % slots.size()];
            if (s.to) end(s);
            uint32_t from = static_cast<uint32_t>(random() % m.stream.size()), size = static_cast<uint32_t>(random() % (random() % 4 ? 9000 : 700000));
            if (random() % 2) from &= ~2047u;
            size = std::min<uint32_t>(size, static_cast<uint32_t>(m.stream.size()) - from);
            s.memory.assign(size + 100, 0xAA);
            s.to = s.memory.data() + 1;
            if (random() % 4) s.to += 32 - reinterpret_cast<uintptr_t>(s.to) % 32;
            s.read = {};
            s.ended = 0;
            const uint32_t back = random() % 3 ? 0 : std::min(from / 2048, 3u);
            s.read.sector = from / 2048 - back;
            s.read.offset = from % 2048 + back * 2048;
            s.read.to = s.to;
            s.read.size = size;
            s.read.priority = static_cast<int>(random() % 3);
            if (random() % 2) {
                s.read.user = &s;
                s.read.done = [](GxbPackRead* r) { static_cast<Slot*>(r->user)->ended = 1; };
            }
            gxb_pack_read(&s.read);
            if (random() % 4 == 0) {
                if (random() % 2) std::this_thread::sleep_for(std::chrono::microseconds(random() % 300));
                gxb_pack_cancel(&s.read);
            }
        }
        for (Slot& s : slots) {
            if (s.to) end(s);
        }
    };
    std::vector<std::thread> players;
    for (uint32_t i = 0; i < 4; ++i) players.emplace_back(player, seed * 10 + i);
    for (std::thread& t : players) t.join();
    GxbPackInfo info;
    gxb_pack_info(&info);
    CHECK(done_count > 0 && cancelled > 0 && (!faults || info.retries > 0), "%d %d %u", done_count.load(), cancelled.load(), info.retries);
    printf("  seed %u%s: %d reads right, %d cancelled, %d cancelled too late, %u retries\n", seed, faults ? " with a flaky disk" : "",
           done_count.load(), cancelled.load(), late.load(), info.retries);
    close_all();
}

static std::vector<int> order;  // of the ends; only the reading thread writes it, and close_all waits for that thread
static std::atomic<uint32_t> reads_at_end;

static void test_queue(const Parts& parts) {
    const Model m = understand(parts);
    sim::reset();
    sim::us_per_mb = 20000;  // 2.6 ms for 128 KB
    open_good(parts);
    std::vector<uint8_t> load_memory(m.table + 64), stream_memory(32768 + 64), back_memory(300000);
    GxbPackRead load = {}, background = {}, stream = {};
    order.clear();
    reads_at_end = 0;
    background.to = aligned(back_memory), background.size = 200000, background.priority = GXB_PACK_BACKGROUND;
    load.to = aligned(load_memory), load.size = m.table, load.priority = GXB_PACK_LOAD;
    stream.sector = 100, stream.to = aligned(stream_memory), stream.size = 32768, stream.priority = GXB_PACK_STREAM;
    for (GxbPackRead* r : {&background, &load, &stream}) {
        r->done = [](GxbPackRead* read) {
            order.push_back(read->priority);
            if (read->priority == GXB_PACK_STREAM) reads_at_end = sim::reads.load();
        };
    }
    gxb_pack_read(&background);
    gxb_pack_read(&load);
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
    const uint32_t before = sim::reads;
    gxb_pack_read(&stream);
    while (!reads_at_end) std::this_thread::yield();
    const uint32_t waited = reads_at_end - before;
    CHECK(waited <= 2, "the stream waited for %u reads", waited);
    // Cancelled in the middle, and at the end of the line.
    gxb_pack_cancel(&load);
    gxb_pack_cancel(&background);
    close_all();
    CHECK(order.size() == 3 && order[0] == GXB_PACK_STREAM, "%zu ended", order.size());
    CHECK(load.state == GXB_PACK_CANCELLED && background.state == GXB_PACK_CANCELLED, "%d %d", load.state, background.state);
    printf("  a stream's read overtakes a load of %u KB within %u disk reads\n", m.table / 1024, waited);

    // Closing with reads outstanding ends them.
    open_good(parts);
    GxbPackRead left[5] = {};
    for (GxbPackRead& r : left) r.to = aligned(load_memory), r.size = m.table, r.priority = GXB_PACK_LOAD, gxb_pack_read(&r);
    close_all();
    for (GxbPackRead& r : left) CHECK(r.state == GXB_PACK_CANCELLED, "%d", r.state);

    // A driver that wants memory aligned like a sector: everything still arrives, and aligned memory still gets it without a copy.
    sim::reset();
    sim::needs_align = 512;
    open_good(parts);
    std::vector<uint8_t> memory(m.table + 8192);
    uint8_t* page = memory.data() + (4096 - reinterpret_cast<uintptr_t>(memory.data()) % 4096);
    for (uint32_t skew : {32u, 64u, 256u, 0u}) {
        memset(page, 0, m.table);
        gxb_pack_read_now(0, 0, page + skew, m.table);
        CHECK(memcmp(page + skew, m.stream.data(), m.table) == 0, "contents at %u", skew);
    }
    CHECK(sim::log.find("multiples of 512") != std::string::npos, "not logged");
    close_all();
    sim::reset();
}

// --- damage -------------------------------------------------------------------------------------------------------------

static int lines_of(const char* text, int columns) { return gxb::count_lines(text, static_cast<int32_t>(strlen(text)), columns); }

// The whole text at 640x480, in letters 16 pixels high. The places are those of splash_draw.
static void check_text(const GxbPackProblem& p) {
    char text[512];
    gxb_boot_message(&p, text, sizeof text);
    char code[16];
    snprintf(code, sizeof code, "Code P%02d", p.error);
    CHECK(strstr(text, code), "%s", text);
    gxb::Screen s = {nullptr, 640 * 4, 640, 480};
    gxb::Layout l = gxb::make_layout(s);
    int32_t top = l.top + l.safe_h / 16 + 8 * 3 * l.unit + 8 * l.unit + 18 * l.unit + 6 * l.unit;
    int32_t room = (l.footer_y - 25 * l.unit - 4 * l.unit - top) / (10 * l.unit), lines = lines_of(text, gxb::columns(l, l.unit));
    CHECK(lines <= room, "%d lines, room for %d: %s", lines, room, text);
}

struct Result {
    int error;
    GxbPackProblem problem;
};

static Result look(const Parts& parts, bool full = true) {
    Result r;
    sim::parts = parts;
    r.error = gxb_pack_open(&r.problem);
    if (!r.error && full) r.error = gxb_pack_check(0, 0, nullptr, &r.problem);
    CHECK(r.error == r.problem.error, "%d %d", r.error, r.problem.error);
    if (r.error) check_text(r.problem);
    close_all();
    return r;
}

static void expect(const Parts& parts, int error, uint32_t part, const char* what, uint32_t at = 0) {
    Result r = look(parts);
    CHECK(r.error == error && r.problem.part == part, "%s %u: error %d part %u, not %d and %u", what, at, r.error, r.problem.part, error, part);
}

static std::string file_at(const Model& m, uint32_t sector) {
    for (const File& f : m.files) {
        if (sector >= f.sector && sector - f.sector < up(f.size) / 2048) return f.path;
    }
    return "";
}

static void test_flips(const Parts& good, uint32_t data_step, uint32_t header_step, uint32_t table_step) {
    const Model m = understand(good);
    const uint32_t last = static_cast<uint32_t>(good.size()) - 1, part_bytes = m.header.part_sectors * 2048;
    int count = 0;
    sim::parts = good;
    auto flip = [&](uint32_t part, uint32_t at, int error, const std::string* name = nullptr) {
        uint8_t bit = static_cast<uint8_t>(1u << (at % 8));
        sim::parts[part].data[at] ^= bit;
        sim::log.clear();
        GxbPackProblem p;
        int got = gxb_pack_open(&p);
        if (!got) got = gxb_pack_check(0, 0, nullptr, &p);
        if (got) check_text(p);
        close_all();
        CHECK(got == error && (!error || p.part == part), "part %u, byte %u: error %d in part %u, not %d", part, at, got, p.part, error);
        if (name) CHECK(*name == p.file, "part %u, byte %u: %s, not %s", part, at, p.file, name->c_str());
        sim::parts[part].data[at] ^= bit;
        ++count;
    };
    for (uint32_t part = 0; part <= last; ++part) {
        for (uint32_t at = 0; at < 4096; at += at < 0x50 || at >= 4076 ? 1 : header_step) flip(part, at, GXB_PACK_BAD_HEADER);
    }
    for (uint32_t at = 0; at < m.table; at += data_step) {
        std::string name = file_at(m, at / (1 << 20) * 512);
        flip(at / part_bytes, 4096 + at % part_bytes, GXB_PACK_BAD_DATA, &name);
    }
    const uint32_t before = last * part_bytes;
    for (uint32_t at = m.table; at < m.stream.size(); at += table_step) {
        const bool names = at >= m.names;
        const uint32_t used = names ? m.names + m.header.names_size : m.table + m.header.table_size;
        // After each of the two there are only zeros that nobody reads.
        flip(last, 4096 + at - before, at >= used ? GXB_PACK_OK : names ? GXB_PACK_BAD_DATA : GXB_PACK_BAD_TABLE);
    }
    printf("  %d flipped bits, each found and in the right place\n", count);
}

static void test_shapes(const Parts& good, const Parts& other) {
    const Model m = understand(good);
    const uint32_t count = static_cast<uint32_t>(good.size());
    Parts p;
    int tried = 0;
    auto with = [&](auto change, int error, uint32_t part, const char* what) {
        p = good;
        change();
        expect(p, error, part, what);
        ++tried;
    };
    sim::reset();
    expect(good, GXB_PACK_OK, 0, "good");
    with([&] { p.clear(); }, GXB_PACK_MISSING, 0, "nothing there");
    with([&] { p[0].there = false; }, GXB_PACK_MISSING, 0, "first missing");
    with([&] { p[0].opens = false; }, GXB_PACK_DISK_ERROR, 0, "first doesn't open");
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t size = static_cast<uint32_t>(good[i].data.size());
        if (i) {
            with([&] { p[i].there = false; }, GXB_PACK_PART_MISSING, i, "part missing");
            with([&] { p[i].opens = false; }, GXB_PACK_DISK_ERROR, i, "part doesn't open");
            with([&] { p[i] = p[0]; }, GXB_PACK_MIXED, i, "first part twice");
            with([&] { std::swap(p[i], p[0]); }, GXB_PACK_MIXED, 0, "swapped with the first");
            if (i + 1 < count) with([&] { std::swap(p[i], p[i + 1]); }, GXB_PACK_MIXED, i, "swapped with the next");
            if (other.size() > i) with([&] { p[i] = other[i]; }, GXB_PACK_MIXED, i, "part of another pack");
        }
        with([&] { std::fill_n(p[i].data.begin(), 4096, static_cast<uint8_t>(0)); }, GXB_PACK_UNFINISHED, i, "never finished");
        for (uint32_t end : {0u, 1u, 4095u, 4096u, 4097u, size / 2, size - 2048, size - 1}) {
            if (end < size) with([&] { p[i].data.resize(end); }, GXB_PACK_PART_SIZE, i, "cut");
        }
        with([&] { p[i].data.push_back(0); }, GXB_PACK_PART_SIZE, i, "one byte too many");
        for (uint32_t version : {1u, kVersion - 1, kVersion + 1}) {
            with([&] { memcpy(p[i].data.data() + 8, &version, 4), sign(p[i].data); }, version < kVersion ? GXB_PACK_OLD : GXB_PACK_NEW, i, "other version");
        }
        for (uint32_t at : {0u, 4096u, size - 2048}) {  // header, data, names
            p = good;
            sim::bad = {{i, at, at + 1, -1}};
            expect(p, GXB_PACK_DISK_ERROR, i, "unreadable", at);
            sim::bad = {{i, at, at + 1, 3}};
            expect(p, GXB_PACK_OK, 0, "readable the fourth time", at);
            sim::bad.clear();
            tried += 2;
        }
    }
    if (count > 1) {
        with([&] { p[0].data[5000] ^= 1, p[count - 1].data[5000] ^= 1; }, GXB_PACK_BAD_DATA, 0, "two damaged");
        CHECK(look(p).problem.bad_parts == 2, "damaged parts");
    }
    Model w = m;
    memcpy(w.header.disc, "RMGP01", 6);
    expect(cut(w.header, w.stream, w.header.part_sectors), GXB_PACK_WRONG_DISC, 0, "PAL");
    sim::memory_limit = 100 * 1024;
    expect(good, GXB_PACK_NO_MEMORY, 0, "no memory");
    sim::reset();
    printf("  %d ways to lose, cut, swap and mix %u parts, each with its own message\n", tried + 2, count);
}

// Any value in any field, with all hashes right: refused or readable, never a read outside the pack.
static void test_forged(const Parts& good, int rounds) {
    const Model m = understand(good);
    std::mt19937 random(3);
    int refused = 0;
    std::vector<uint8_t> memory((1 << 20) + 32);
    for (int i = 0; i < rounds; ++i) {
        Model f = m;
        for (int n = 1 + static_cast<int>(random() % 3); n; --n) {
            const uint32_t field = random() % 3;
            const uint32_t values[] = {0, 1, 0xFFFFFFFFu, 0x80000000u, 0x7FFFFFFFu, static_cast<uint32_t>(random()), m.header.data_sectors};
            const uint32_t value = values[random() % 7];
            if (field == 0) memcpy(reinterpret_cast<char*>(&f.header) + 0x0C + 4 * (random() % 6), &value, 4);
            else memcpy(f.stream.data() + m.table + (field == 1 ? 4 * (random() % 16) : 4 * (random() % (m.header.table_size / 4))), &value, 4);
        }
        if (f.header.table_size <= f.stream.size() - m.table) sha1(f.stream.data() + m.table, f.header.table_size, f.header.root);
        Bytes part(4096);
        memcpy(part.data(), &f.header, sizeof f.header);
        sign(part);
        part.insert(part.end(), f.stream.begin(), f.stream.end());
        sim::parts.assign(1, sim::Part());
        sim::parts[0].data = part;
        GxbPackProblem problem;
        if (gxb_pack_open(&problem)) {
            check_text(problem);
            ++refused;
        } else {
            for (const File& file : m.files) {
                GxbPackFile found;
                if (gxb_pack_find(file.path.c_str(), &found)) gxb_pack_read_now(found.sector, 0, aligned(memory), std::min(found.size, 1u << 20));
            }
            char name[8];
            gxb_pack_name_at(m.header.data_sectors / 2, name, sizeof name);
            gxb_pack_check(0, 0, nullptr, &problem);
        }
        close_all();
    }
    CHECK(refused > rounds / 2 && refused < rounds, "%d of %d refused", refused, rounds);
    printf("  %d of %d packs with forged fields refused, the others read without harm\n", refused, rounds);
}

static void test_errors(const Parts& parts) {
    const Model m = understand(parts);
    sim::reset();
    open_good(parts);
    gxb_pack_mark_checked(1);
    CHECK(gxb_pack_was_checked(), "mark");
    const uint32_t per_part = m.header.part_sectors;
    int tried = 0;
    std::vector<uint8_t> memory;
    for (size_t i = 0; i < m.files.size(); i += 7) {
        const File& f = m.files[i];
        if (!f.size) continue;
        const uint32_t bad = f.sector + (f.size - 1) / 2048;
        const uint32_t part = std::min<uint32_t>(bad / per_part, static_cast<uint32_t>(parts.size()) - 1);
        const uint32_t at = 4096 + (bad - part * per_part) * 2048;
        // Something far away first, so the place isn't in the buffer already.
        uint8_t one;
        gxb_pack_read_now(f.sector > m.header.data_sectors / 2 ? 0 : m.header.data_sectors, 0, &one, 1);
        sim::bad = {{part, at, at + 1, -1}};
        sim::log.clear();
        memory.assign(f.size + 64, 0);
        GxbPackRead r = {};
        r.sector = f.sector, r.size = f.size, r.priority = static_cast<int>(i % 3), r.may_fail = 1;
        r.to = aligned(memory) + (i % 2);
        gxb_pack_read(&r);
        CHECK(gxb_pack_wait(&r) == GXB_PACK_FAILED, "%s: state %d", f.path.c_str(), r.state);
        CHECK(sim::log.find("can't read " + f.path + ",") != std::string::npos, "%s isn't named", f.path.c_str());
        CHECK(!gxb_pack_was_checked(), "the mark is still there");
        gxb_pack_mark_checked(1);
        // What lies before the bad place is still readable, although reading ahead fails there.
        if (f.sector) {
            gxb_pack_read_now(f.sector - 1, 5, &one, 1);
            CHECK(one == m.stream[(f.sector - 1) * 2048ull + 5], "contents");
        }
        sim::bad.clear();
        ++tried;
    }
    GxbPackProblem problem;
    const File& f = m.files[m.files.size() / 2];
    CHECK(gxb_pack_check(f.sector, up(f.size) / 2048, nullptr, &problem) == GXB_PACK_OK, "the check of one file");
    close_all();
    printf("  %d files on a bad place of the disk: each reported by name, the files before it still read\n", tried);
}

// --- the start of the program -------------------------------------------------------------------------------------------

static std::string shown, last_step;
static int pictures, quick, time_to_ask;
static std::vector<int> burning;
static std::function<unsigned()> press;
static bool boot(const Parts& parts, int starts_game, std::function<unsigned()> buttons) {
    shown.clear(), last_step.clear(), sim::log.clear();
    pictures = 0, burning.clear();
    press = buttons;
    sim::parts = parts;
    const GxbBootScreen screen = {[](const char* step, int progress, const char* error) {
                                      if (!step && !error) return;  // while the player may ask
                                      CHECK(step && progress >= 0 && progress <= 1000, "%d", progress);
                                      CHECK(lines_of(step, 33) <= (error ? 1 : 2), "%s", step);
                                      CHECK(++pictures < 1000, "nobody answers: %s", error ? error : step);
                                      last_step = step;
                                      if (error) shown = error;
                                  },
                                  [] { return press(); }, starts_game, quick, [](int progress) { burning.push_back(progress); },
                                  [] { return int(time_to_ask > 0 && time_to_ask--); }};
    return gxb_boot_check(&screen);
}
static bool logged(const char* text) { return sim::log.find(text) != std::string::npos; }

static void test_boot(const Parts& good) {
    sim::reset();
    // A check takes seconds here, so the longer times are asked for one by one.
    for (unsigned left : {0u, 3u, 80u, 599u, 600u, 5999u, 6000u, 0xFFFFFFFFu}) {
        char text[96];
        progress_text(left, text, sizeof text);
        const char* const second = strchr(text, '\n');
        CHECK(second && second - text <= 33 && strlen(second + 1) <= 33 && !strchr(second + 1, '\n'), "too long for the screen: %s", text);
    }
    auto nothing = [] { return 0u; };
    // Some time after the message has come
    auto then = [](unsigned button) { return [button, n = 0]() mutable { return !shown.empty() && ++n > 20 ? button : 0u; }; };
    // A program without the game: a line in the log, no screen, and on it goes.
    CHECK(boot({}, 0, nothing) && !pictures && logged("P01 no GALAXY.GXP"), "no pack");
    Parts bad = good;
    bad[0].data[100] ^= 1;
    CHECK(boot(bad, 0, nothing) && !pictures && logged("P05"), "bad pack");
    CHECK(boot(good, 0, nothing) && !pictures && gxb_pack_is_open() && !gxb_pack_was_checked(), "good pack");
    close_all();
    CHECK(!boot({}, 0, [n = 0]() mutable { return ++n == 1 ? GXB_BOOT_CHECK : n > 4 ? GXB_BOOT_QUIT : 0u; }) && pictures, "asked for a check");

    // With the game: the first start checks everything, the second doesn't, new files and L + R + Y do.
    CHECK(boot(good, 1, nothing) && pictures && gxb_pack_was_checked() && last_step.find("B SKIPS") != std::string::npos, "first start");
    close_all();
    CHECK(boot(good, 1, nothing) && !pictures, "second start");
    close_all();
    CHECK(boot(good, 1, [n = 0]() mutable { return n++ ? 0u : unsigned(GXB_BOOT_CHECK); }) && pictures, "L + R + Y");
    close_all();
    // Also a little later, while the loading screen's first line stands, but not after that
    for (const int when : {20, 60}) {
        time_to_ask = 40;
        CHECK(boot(good, 1, [&, n = 0]() mutable { return ++n == when ? unsigned(GXB_BOOT_CHECK) : 0u; }) && !pictures == (when > 40) && !time_to_ask == (when > 40),
              "L + R + Y after %d pictures: %d", when, pictures);
        close_all();
    }
    time_to_ask = 0;
    Parts copied = good;
    copied.back().written = 2000;
    CHECK(boot(copied, 1, nothing) && pictures, "copied again");
    close_all();
    sim::mark.clear();
    CHECK(boot(good, 1, [n = 0]() mutable { return n++ ? unsigned(GXB_BOOT_B) : 0u; }) && !gxb_pack_was_checked() && logged("skipped"), "B");
    close_all();

    // Damage: A goes on, but only once it was let go. Without the pack's table there is no going on.
    bad = good;
    bad.back().data[4096] ^= 1;
    CHECK(boot(bad, 1, then(GXB_BOOT_A)) && shown.find("is damaged") != std::string::npos && gxb_pack_is_open(), "A");
    CHECK(burning.size() == 1 && burning[0] > 0 && burning[0] <= 1000, "%zu damaged pieces shown", burning.size());
    close_all();
    // A screen that never waits is told of every read
    quick = 1;
    CHECK(boot(copied, 1, nothing) && pictures >= static_cast<int>((copied.back().data.size() >> 20)) && pictures > 1, "%d pictures", pictures);
    quick = 0;
    close_all();
    // Seconds go by before anything is checked, as when a console opens its sound: no division by nothing
    sim::mark.clear();
    sim::slow = 4'000'000'000;
    CHECK(boot(copied, 1, nothing) && pictures, "a slow start");
    sim::slow = 0;
    close_all();
    int asked = 0;
    CHECK(!boot(bad, 1, [&] { return ++asked < 60 ? GXB_BOOT_A : GXB_BOOT_QUIT; }) && asked == 60, "A held from before, %d", asked);
    close_all();
    bad = good;
    bad[0].data[100] ^= 1;
    asked = 0;
    CHECK(!boot(bad, 1, [&] { return ++asked < 60 ? (asked & 1 ? unsigned(GXB_BOOT_A) : 0u) : unsigned(GXB_BOOT_QUIT); }) && asked == 60,
          "went on without a table, %d", asked);
    CHECK(!boot({}, 1, then(GXB_BOOT_QUIT)) && shown.find("GALAXY.GXP is missing") == 0 && shown.find("P01") != std::string::npos, "%s", shown.c_str());

    sim::room_kb = 100;
    CHECK(boot(good, 1, then(GXB_BOOT_A)) && shown.find("P14") != std::string::npos, "%s", shown.c_str());
    close_all();
    CHECK(boot(good, 0, nothing) && !pictures && logged("P14"), "room without the game");
    close_all();
    sim::room_kb = 100000;

    GxbPackProblem p = {};
    p.part = 999, p.parts = 1000, p.bad_parts = 999, p.found = p.expected = 4294967295u;
    memset(p.tool, 'W', 16);
    memset(p.file, 'x', 255);
    for (p.error = 1; p.error <= GXB_PACK_STOPPED; ++p.error) check_text(p);
    printf("  the start: with and without the game, skipped, asked for, damaged, drive E full\n");
}

// --- size and speed -----------------------------------------------------------------------------------------------------

static void test_real_size() {
    std::vector<Spec> specs;
    for (uint32_t i = 0; i < 3000; ++i) specs.push_back({"objectdata/archive" + std::to_string(i) + ".arc", 700, 0});
    for (uint32_t i = 0; i < 17000; ++i) specs.push_back({"objectdata/archive" + std::to_string(i % 3000) + ".arc/file" + std::to_string(i) + ".bck", 900, 2});
    Parts parts = make(specs, 16);
    sim::reset();
    uint64_t start = gxb_time_ns();
    open_good(parts);
    uint32_t us = static_cast<uint32_t>((gxb_time_ns() - start) / 1000);
    GxbPackInfo info;
    gxb_pack_info(&info);
    CHECK(info.kept == 3000 && info.files == 20000 && info.table_bytes == 48000, "%u %u %u", info.kept, info.files, info.table_bytes);
    printf("  20,000 files, 17,000 of them in archives: table on the disk %u bytes, in memory %u; all memory %u, never more than %u; opened in %u us here\n",
           understand(parts).header.table_size, info.table_bytes, info.all_bytes, sim::peak.load(), us);
    GxbPackFile file;
    start = gxb_time_ns();
    for (int i = 0; i < 100000; ++i) CHECK(gxb_pack_find(specs[static_cast<size_t>(i) % 3000].path.c_str(), &file), "find");
    printf("  a look-up takes %u ns here\n", static_cast<uint32_t>((gxb_time_ns() - start) / 100000));
    close_all();

    // With a disk of 20 MB a second, the check should wait for nothing but the disk.
    parts = make({{"a", 24u << 20, 0}, {"b", 5, 0}}, 16);
    sim::us_per_mb = 50000;
    open_good(parts);
    GxbPackProblem problem;
    start = gxb_time_ns();
    CHECK(gxb_pack_check(0, 0, nullptr, &problem) == GXB_PACK_OK, "check");
    const uint64_t took = gxb_time_ns() - start;
    gxb_pack_info(&info);
    const uint32_t busy = static_cast<uint32_t>(info.disk_ns * 100 / took);
    printf("  a full check keeps a 20 MB/s disk busy %u%% of the time, with the CPU of this computer\n", busy);
    CHECK(busy >= 90, "slow");
    close_all();
    sim::reset();
}

static Parts sample() {
    return make({{"music/a.ast", 3000000, 0}, {"empty", 0, 0}, {"x.arc", 5000, 0}, {"x.arc/one", 1, 2}, {"x.arc/two", 2048, 3},
                 {"x.arc/none", 0, 2}, {"big.bin", 1500000, 1}, {"movie/b.thp", 2097152, 0}, {"last", 2049, 0}}, 1);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    const std::string mode = argc > 2 ? argv[1] : "";
    const std::string one = argc > 2 ? argv[2] : "", two = argc > 3 ? argv[3] : "";
    if (mode == "list") {
        test_list(one, two);
    } else if (mode == "blind") {
        sim::blind_cache = true;
        test_list(one, two);
    } else if (mode == "cut") {  // writes the pack again in smaller parts
        const Model m = understand(load(one));
        save(cut(m.header, m.stream, 512), two);
    } else if (mode == "make") {
        save(sample(), one);
    } else if (mode == "reads") {
        const Parts parts = load(one);
        test_order(parts);
        for (uint32_t seed = 1; seed <= 4; ++seed) test_random(parts, seed, 400, seed % 2 == 0);
        test_random(sample(), 9, 400, true);
        test_soon(load(argv[2]));
        test_queue(sample());
    } else if (mode == "flips") {
        test_flips(load(one), 4999, 7, 1);
        test_flips(load(two), 300007, 401, 97);
        test_flips(sample(), 500009, 1009, 13);
    } else if (mode == "shapes") {
        test_shapes(load(one), {});
        test_shapes(load(two), sample());
        test_shapes(sample(), load(two));
        test_forged(load(one), 3000);
        test_errors(load(two));
    } else if (mode == "boot") {
        test_boot(sample());
        test_real_size();
    } else if (mode == "roots") {  // built with the root of the first pack as the only good one
        const bool first = boot(load(one), 1, [] { return 0u; });
        close_all();
        const bool second = boot(load(two), 1, [n = 0]() mutable { return ++n > 9 ? unsigned(GXB_BOOT_QUIT) : 0u; });
        CHECK(first && !second && shown.find("P09") != std::string::npos, "%d %d %s", first, second, shown.c_str());
        printf("  a pack that isn't on the list of roots is refused\n");
    } else if (mode == "fatal") {
        open_good(load(one));
        sim::bad = {{0, 4096, 4097, -1}};
        uint8_t byte;
        gxb_pack_read_now(0, 0, &byte, 1);
        return 1;
    } else {
        return 2;
    }
    return 0;
}

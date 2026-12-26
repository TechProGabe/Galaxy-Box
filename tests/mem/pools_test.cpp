// The bookkeeping of src/sdk/mem/pools.cpp and the 64 MB hold of src/hw/mem_hold.h, on a model of the Xbox's memory: pages
// that are free or not. Runs on any computer. Random work is compared with a second, simpler account of the same thing.
#include <cstdarg>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <random>
#include <string>
#include <vector>

#include "gxb/mem.h"
#include "hw/mem_hold.h"
#include "sdk/mem/backend.h"

namespace {

constexpr uint32_t kPage = 4096, kMB = 1024 * 1024;
int failures;

#define CHECK(what)                                                    \
    do {                                                               \
        if (!(what)) {                                                 \
            ++failures;                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #what);     \
        }                                                              \
    } while (0)

// --- the machine: real memory behind each physical page, so what is written there can be checked ---
struct Machine {
    std::vector<char> used;
    char* memory;
    uint32_t highest = 0;  // the highest page ever given out through a range
    bool ignores_range = false, refuses_upper = false, bios_keeps_upper = false;

    explicit Machine(uint32_t mb) : used(mb * 256), memory(static_cast<char*>(aligned_alloc(kMB, mb * kMB))) {}
    ~Machine() { free(memory); }

    uint32_t total() { return static_cast<uint32_t>(used.size()); }
    uint32_t in_use = 0;
    void use(uint32_t page) {
        in_use += !used[page];
        used[page] = 1;
    }
    void unuse(uint32_t page) {
        in_use -= used[page] != 0;
        used[page] = 0;
    }
    uint32_t free_pages() { return total() - in_use; }
    bool forbidden(uint32_t page) { return (refuses_upper || bios_keeps_upper) && page >= gxb::kHoldPages; }

    // From the top down, as the kernel does it.
    void* take(uint32_t bytes, uint32_t low, uint32_t high, uint32_t align) {
        uint32_t pages = (bytes + kPage - 1) / kPage, step = align / kPage ? align / kPage : 1;
        if (!pages) pages = 1;
        uint32_t end = high / kPage + 1 < total() ? high / kPage + 1 : total();
        if (end < pages) return nullptr;
        for (uint32_t first = (end - pages) / step * step + step; first >= step;) {
            first -= step;
            if (first * static_cast<uint64_t>(kPage) < low) break;
            bool room = true;
            for (uint32_t i = first; room && i < first + pages; ++i) room = !used[i] && !forbidden(i);
            if (!room) continue;
            for (uint32_t i = first; i < first + pages; ++i) use(i);
            if (first + pages - 1 > highest) highest = first + pages - 1;
            sizes[first] = pages;
            return memory + static_cast<size_t>(first) * kPage;
        }
        return nullptr;
    }
    void give(void* at) {
        uint32_t first = physical(at) / kPage;
        CHECK(sizes.count(first) == 1);
        for (uint32_t i = first; i < first + sizes[first]; ++i) unuse(i);
        sizes.erase(first);
    }
    uint32_t physical(void* at) { return static_cast<uint32_t>(static_cast<char*>(at) - memory); }
    std::map<uint32_t, uint32_t> sizes;
};

struct Kernel {
    Machine& machine;
    std::mt19937& random;
    uint32_t total() { return machine.total(); }
    uint32_t free() { return machine.free_pages(); }
    bool claim(uint32_t bytes, uint32_t low, uint32_t high) {
        if (machine.ignores_range && low >= gxb::kHoldLimit) return false;
        return machine.take(bytes, low, high, kPage) != nullptr;
    }
    void* page() {  // anywhere
        uint32_t start = static_cast<uint32_t>(random()) % total();
        for (uint32_t n = 0; n < total(); ++n) {
            uint32_t i = (start + n) % total();
            if (machine.used[i] || machine.forbidden(i)) continue;
            machine.use(i);
            machine.sizes[i] = 1;
            return machine.memory + static_cast<size_t>(i) * kPage;
        }
        return nullptr;
    }
    void give(void* page) { machine.give(page); }
    uint32_t physical(void* page) { return machine.physical(page); }
};

// --- the hold ---
void test_hold() {
    std::mt19937 random(1);
    struct Case {
        uint32_t mb, low_in_use, high_in_use;  // pages in use before the hold
        bool ignores_range, refuses, bios;
        bool ok;
    };
    const Case cases[] = {
        {64, 2000, 0, false, false, false, true},     {128, 2000, 0, false, false, false, true},
        {128, 1200, 1500, false, false, false, true}, {128, 1200, 1500, true, false, false, true},
        {128, 0, 2700, false, false, false, true},    {128, 2000, 0, false, false, true, true},
        {128, 2000, 0, false, true, false, false},
    };
    for (const Case& c : cases) {
        Machine machine(c.mb);
        for (uint32_t i = 0; i < c.low_in_use; ++i) machine.use(i);
        for (uint32_t n = 0; n < c.high_in_use;) {
            uint32_t i = gxb::kHoldPages + static_cast<uint32_t>(random()) % gxb::kHoldPages;
            if (!machine.used[i]) machine.use(i), ++n;
        }
        for (uint32_t i = gxb::kHoldPages; c.bios && i < machine.total(); ++i) machine.use(i);  // counted as used
        machine.ignores_range = c.ignores_range;
        machine.refuses_upper = c.refuses;
        machine.bios_keeps_upper = c.bios;

        Kernel kernel{machine, random};
        gxb::Hold hold = gxb::hold_upper(kernel);
        uint32_t before_us = c.low_in_use + c.high_in_use;
        CHECK(hold.ok == c.ok);
        CHECK(hold.by_bios == c.bios);
        CHECK(hold.in_use(machine.free_pages()) == before_us);
        if (!c.ok) continue;
        // Exactly what a 64 MB console would have left, and none of it above.
        CHECK(machine.free_pages() == gxb::kHoldPages - before_us);
        for (uint32_t i = gxb::kHoldPages; i < machine.total(); ++i) CHECK(machine.used[i]);
        // What others take now, without a range, comes from below. Their use shows up in the count.
        CHECK(kernel.claim(3 * kMB, 0, 0xFFFFFFFF) == true);
        CHECK(machine.highest < gxb::kHoldPages || c.mb == 128);
        CHECK(hold.in_use(machine.free_pages()) == before_us + 3 * 256);
    }
}

// --- the pools ---
Machine* machine;
gxb::Hold hold;
jmp_buf stopped;
std::string stop_text;
int stop_kind;
std::vector<std::string> lines;
int write_backs, fences, locked;

// Runs `what` and says whether it stopped. -1: it didn't; otherwise what gxb_mem_backend_stop() got.
template <typename F>
int stops(F what) {
    stop_kind = -1;
    if (!setjmp(stopped)) what();
    CHECK(locked == 0);
    return stop_kind;
}

bool logged(const char* text) {
    for (const std::string& line : lines) {
        if (line.find(text) != std::string::npos) return true;
    }
    return false;
}

struct Row {
    const char* id;
    const char* kind;
    uint32_t budget;
    int parent;
};
const Row kRows[] = {
#define GXB_MEM_LINE(id, kind, kib, parent) {id, kind, kib * 1024u, parent},
#include "sdk/mem/budgets.inc"
};
constexpr int kRowCount = sizeof kRows / sizeof kRows[0];

void test_misuse() {
    CHECK(stops([] { gxb_mem_take("nonsense", "x", 1, 0, GXB_MEM_CACHED); }) == 0);
    CHECK(stop_text.find("not in port/ledger.toml") != std::string::npos);
    CHECK(stops([] { gxb_mem_take("kernel", "x", 1, 0, GXB_MEM_CACHED); }) == 0);
    CHECK(stops([] { gxb_mem_take("frame", "x", 1, 12345, GXB_MEM_CACHED); }) == 0);
    CHECK(stops([] { gxb_mem_give(&failures); }) == 0);
    CHECK(stops([] { gxb_mem_note("video", "x", 3600 * 1024 + 1); }) == 1);
    CHECK(stops([] { gxb_mem_give(nullptr); }) == -1);
}

void test_exhaustion() {
    const uint32_t budget = gxb_mem_budget("frame");
    void* all = gxb_mem_take("frame", "everything", budget, 0, GXB_MEM_COMBINED);
    CHECK(gxb_mem_used("frame") == budget);
    lines.clear();
    CHECK(stops([] { gxb_mem_take("frame", "one more", 1, 0, GXB_MEM_COMBINED); }) == 1);
    char expected[160];
    snprintf(expected, sizeof expected, "out of memory: pool frame, asked 1 bytes, 0 of %u free, for one more, scene Astro_Galaxy", budget);
    CHECK(logged(expected));
    CHECK(stop_text.find("OUT OF MEMORY\npool frame\nFOR one more\n") == 0);
    gxb_mem_give(all);
    for (uint32_t bytes : {budget + 1, 0xFFFFFFFFu, 0xFFFFF001u}) {
        CHECK(stops([=] { gxb_mem_take("frame", "too much", bytes, 0, GXB_MEM_CACHED); }) == 1);
    }
    CHECK(gxb_mem_used("frame") == 0);

    // Inside its budget, but the machine is full: that is said too, and nothing is counted.
    std::vector<void*> rest;
    while (void* page = machine->take(kPage, 0, 0xFFFFFFFF, kPage)) rest.push_back(page);
    CHECK(stops([] { gxb_mem_take("frame", "no room", 65536, 0, GXB_MEM_CACHED); }) == 1);
    CHECK(stop_text.find("not in one piece") != std::string::npos);
    CHECK(gxb_mem_used("frame") == 0);
    for (void* page : rest) machine->give(page);

    // More blocks than the table has places for.
    std::vector<void*> small;
    int result = stops([&] {
        for (int i = 0; i < 200; ++i) small.push_back(gxb_mem_take("frame", "small", 1, 0, GXB_MEM_CACHED));
    });
    CHECK(result == 0 && small.size() >= 100);
    for (void* block : small) gxb_mem_give(block);
    CHECK(gxb_mem_used("frame") == 0);
}

void test_random(uint32_t seed) {
    std::mt19937 random(seed);
    auto below = [&](uint32_t n) { return static_cast<uint32_t>(random()) % n; };
    struct Mine {
        char* at;
        uint32_t bytes, whole;
        int row;
        char fill;
    };
    std::vector<Mine> mine;
    std::vector<uint32_t> used(kRowCount);
    std::vector<int> pools;
    for (int i = 0; i < kRowCount; ++i) {
        used[static_cast<size_t>(i)] = gxb_mem_used(kRows[i].id);
        if (!strcmp(kRows[i].kind, "pool")) pools.push_back(i);
    }
    const uint32_t free_before = machine->free_pages();
    int refused = 0;
    for (int step = 0; step < 4000; ++step) {
        if (mine.size() < 100 && below(100) < 55) {
            int row = pools[below(static_cast<uint32_t>(pools.size()))];
            uint32_t bytes = below(3) ? below(200000) : below(6 * kMB), align = below(2) ? 0 : 1u << below(17);
            uint32_t whole = bytes ? (bytes + kPage - 1) / kPage * kPage : kPage;
            bool fits = true;
            for (int i = row; i >= 0; i = kRows[i].parent) fits &= used[static_cast<size_t>(i)] + whole <= kRows[i].budget;
            char* at = nullptr;
            bool pages = below(4) == 0;
            int result = stops([&] {
                void* got = pages ? gxb_mem_take_pages(kRows[row].id, "random", bytes, GXB_MEM_CACHED)
                                  : gxb_mem_take(kRows[row].id, "random", bytes, align, static_cast<int>(below(3)));
                at = static_cast<char*>(got);
            });
            // Within its budget, but the random blocks left no piece that big: refused too, and rightly.
            if (fits && result == 1 && stop_text.find("free on the console") != std::string::npos) fits = false;
            CHECK(result == (fits ? -1 : 1));
            if (!fits) {
                ++refused;
                continue;
            }
            uint32_t physical = machine->physical(at);
            CHECK(physical % kPage == 0 && (pages || !align || physical % align == 0));
            CHECK(physical + whole <= 64 * kMB);
            for (int i = row; i >= 0; i = kRows[i].parent) used[static_cast<size_t>(i)] += whole;
            char fill = static_cast<char>(random());
            memset(at, fill, bytes);
            mine.push_back({at, bytes, whole, row, fill});
        } else if (!mine.empty()) {
            size_t which = below(static_cast<uint32_t>(mine.size()));
            Mine block = mine[which];
            bool intact = true;
            for (uint32_t i = 0; i < block.bytes; i += 509) intact &= block.at[i] == block.fill;
            CHECK(intact);  // nobody else was given the same memory
            gxb_mem_give(block.at);
            for (int i = block.row; i >= 0; i = kRows[i].parent) used[static_cast<size_t>(i)] -= block.whole;
            mine[which] = mine.back();
            mine.pop_back();
        }
        if (step % 97 == 0) {
            for (int i = 0; i < kRowCount; ++i) CHECK(gxb_mem_used(kRows[i].id) == used[static_cast<size_t>(i)]);
        }
    }
    CHECK(refused > 20);
    for (const Mine& block : mine) gxb_mem_give(block.at);
    CHECK(machine->free_pages() == free_before);
}

// A heap of the game, as the bookkeeping sees it.
struct FakeHeap {
    uint32_t size, free;
};
bool scene_heap_broken;
std::string crash;
__attribute__((format(printf, 1, 2))) void print_crash(const char* format, ...) {
    char line[254];
    va_list args;
    va_start(args, format);
    CHECK(vsnprintf(line, sizeof line, format, args) < static_cast<int>(sizeof line));
    va_end(args);
    crash += std::string(line) + "\n";
}
void read_fake(void* heap, uint32_t* size, uint32_t* free) {
    CHECK(!scene_heap_broken);
    *size = static_cast<FakeHeap*>(heap)->size;
    *free = static_cast<FakeHeap*>(heap)->free;
}

void test_arena(bool one_piece, bool fresh) {
    // Something in the middle of memory, so no single piece is big enough.
    if (!one_piece) machine->use(42 * 256);
    void* low[2];
    void* high[2];
    const uint32_t free_before = machine->free_pages();
    lines.clear();
    gxb_mem_arena(GXB_MEM1, &low[0], &high[0]);
    gxb_mem_arena(GXB_MEM2, &low[1], &high[1]);
    CHECK(logged(one_piece ? "in one piece" : "in two pieces"));
    uint32_t bytes[2];
    for (int i = 0; i < 2; ++i) bytes[i] = static_cast<uint32_t>(static_cast<char*>(high[i]) - static_cast<char*>(low[i]));
    CHECK(bytes[0] == gxb_mem_budget("system.game_heap") + gxb_mem_budget("audio.heap") + gxb_mem_budget("stationed.napa") +
                          gxb_mem_budget("scene.napa"));
    CHECK(bytes[1] == GXB_MEM_ARAM_BYTES + gxb_mem_budget("stationed.gddr") + gxb_mem_budget("scene.files") +
                          gxb_mem_budget("scene.gddr"));
    CHECK((free_before - machine->free_pages()) * kPage == bytes[0] + bytes[1]);
    CHECK(machine->physical(high[0]) <= 64 * kMB && machine->physical(high[1]) <= 64 * kMB);
    CHECK(machine->physical(low[0]) % kPage == 0 && machine->physical(low[1]) % kPage == 0);
    // Counted once: the parts fill their lines, and nothing else fits on them.
    CHECK(gxb_mem_used("scene") == gxb_mem_budget("scene") && gxb_mem_used("stationed") == gxb_mem_budget("stationed"));
    CHECK(stops([] { gxb_mem_take("scene", "too late", 1, 0, GXB_MEM_CACHED); }) == 1);

    static char somewhere[64];
    FakeHeap scene_heap = {3 * kMB, 3 * kMB};
    gxb_mem_watch("scene.napa", &scene_heap, somewhere, read_fake);
    scene_heap.free = kMB / 2;
    gxb_mem_watch_peak(&scene_heap);
    scene_heap.free = 1 * kMB;
    lines.clear();
    gxb_mem_scene_end("Astro Galaxy");
    // After random work the line has an older, higher peak.
    const std::string budget = std::to_string(gxb_mem_budget("scene.napa")), budget_kib = std::to_string(gxb_mem_budget("scene.napa") / 1024);
    CHECK(logged(("[mem] id=scene.napa size=" + budget + " used=2097152 peak=" + (fresh ? "2621440 scene=Astro_Galaxy" : "")).c_str()));
    CHECK(lines.back().find("[mem] id=free size=67108864 used=") == 0);
    CHECK(stops([&] { gxb_mem_heap_full(somewhere, 5 * kMB, 32, 3 * kMB, 4 * kMB); }) == 1);
    CHECK(stop_text.find("heap scene.napa") != std::string::npos);
    CHECK(stops([&] { gxb_mem_heap_full(somewhere + 8, 1, 4, 0, 0); }) == 1);
    CHECK(stop_text.find("a heap inside scene.napa") != std::string::npos);

    // The crash report's version must not touch the heaps: a broken one would crash the report too.
    scene_heap_broken = true;
    crash.clear();
    int locks = locked;
    gxb_mem_crash_lines(print_crash);
    scene_heap_broken = false;
    CHECK(locked == locks);
    CHECK(crash.find("[memory] scene Astro_Galaxy, change 0,") == 0);
    CHECK(!fresh || crash.find("scene.napa 2560/" + budget_kib) != std::string::npos);

    const char* id = "";
    uint32_t size = 0, used = 0, most = 0;
    CHECK(gxb_mem_heap_at(0, &id, &size, &used, &most) && !strcmp(id, "scene.napa") && size == 3 * kMB && used == 2 * kMB && most >= 5 * kMB / 2);
    CHECK(!gxb_mem_heap_at(1, &id, &size, &used, &most));

    gxb_mem_unwatch(&scene_heap);
    gxb_mem_scene_freed();
    CHECK(logged("[mem] change=1 freed=2097152 kept="));
    CHECK(!gxb_mem_heap_at(0, &id, &size, &used, &most));

    // The list of stages: every scene with its own peaks. What is in use when the last one has gone counts
    gxb_mem_peaks_by_scene();
    gxb_mem_watch("scene.napa", &scene_heap, somewhere, read_fake);
    CHECK(gxb_mem_heap_at(0, &id, &size, &used, &most) && most >= 5 * kMB / 2);
    gxb_mem_scene_freed();
    CHECK(gxb_mem_heap_at(0, &id, &size, &used, &most) && most == 2 * kMB);
    gxb_mem_unwatch(&scene_heap);
}

void test_caches() {
    write_backs = fences = 0;
    for (int i = 0; i < 150; ++i) gxb_mem_cpu_wrote(nullptr, 32);
    gxb_mem_gpu_sync();
    CHECK(write_backs == 1 && fences == 1);
    gxb_mem_gpu_sync();
    CHECK(write_backs == 1 && fences == 2);
}

void write_lines(const char* path) {  // for `ledger.py report`, in test_mem.py
    FILE* file = fopen(path, "w");
    for (const std::string& line : lines) fprintf(file, "%s\n", line.c_str());
    fclose(file);
}

}  // namespace

extern "C" {

void* gxb_mem_backend_take(int kind, uint32_t bytes, uint32_t align, int) {
    CHECK(locked == 1);
    return machine->take(bytes, 0, gxb::kHoldLimit - 1, kind == GXB_BLOCK_PAGES ? kPage : align);
}
void gxb_mem_backend_give(int, void* block) { machine->give(block); }
uint32_t gxb_mem_backend_in_use(void) { return hold.in_use(machine->free_pages()) * kPage; }
uint32_t gxb_mem_backend_image(void) { return 7 * kMB; }
int gxb_mem_backend_held(void) { return hold.ok; }
void gxb_mem_backend_lock(void) { ++locked; }
void gxb_mem_backend_unlock(void) { --locked; }
void gxb_mem_backend_write_back(void) { ++write_backs; }
void gxb_mem_backend_fence(void) { ++fences; }
void gxb_mem_backend_log(const char* line) { lines.push_back(line); }
[[noreturn]] void gxb_mem_backend_stop(const char* text, int out_of_memory) {
    stop_text = text;
    stop_kind = out_of_memory;
    longjmp(stopped, 1);
}

}

int main(int, char** argv) {
    // pools.cpp keeps its state for the whole program, so each run is one machine: MB, whether the arenas get one piece.
    const uint32_t mb = static_cast<uint32_t>(atoi(argv[1]));
    const bool one_piece = atoi(argv[2]) != 0;
    std::mt19937 random(7);
    Machine real(mb);
    machine = &real;
    // The kernel and the XBE, before anything of ours: 9 MB at the bottom, on a big console half of it at the top.
    for (uint32_t i = 0; i < 9 * 256; ++i) real.use(mb == 128 && i % 2 ? real.total() - 1 - i : i);
    Kernel kernel{real, random};
    hold = gxb::hold_upper(kernel);
    CHECK(hold.ok);

    test_hold();
    test_misuse();
    const int seed = atoi(argv[4]);  // 0: no random work
    if (seed) test_random(static_cast<uint32_t>(seed));
    test_caches();
    test_arena(one_piece, !seed);
    write_lines(argv[3]);
    test_exhaustion();  // last: it fills the machine, and that is a peak
    printf("%s: %u MB, arenas in %s\n", failures ? "FAILED" : "ok", mb, one_piece ? "one piece" : "two");
    return failures ? 1 : 0;
}

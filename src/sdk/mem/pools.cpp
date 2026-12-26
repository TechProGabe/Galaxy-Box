// Who holds which memory: budgets, blocks, the game's arenas and the report. The memory itself comes from backend.h.
//
// Costs about 4 KB of tables and no heap. Everything here runs at load time, except gxb_mem_watch_peak(), which every
// allocation in a JKRHeap calls, and the two cache functions at the end.
#include "gxb/mem.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "sdk/mem/backend.h"

namespace {

constexpr uint32_t kPage = 4096;
constexpr uint32_t kMachine = 64u * 1024 * 1024;

struct Line {
    const char* id;
    const char* kind;
    uint32_t budget;
    int parent;
};
constexpr Line kLines[] = {
#define GXB_MEM_LINE(id, kind, kib, parent) {id, kind, kib * 1024u, parent},
#include "sdk/mem/budgets.inc"
#undef GXB_MEM_LINE
};
constexpr int kLineCount = sizeof kLines / sizeof kLines[0];

constexpr bool same(const char* a, const char* b) {
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}
constexpr int find(const char* id) {
    for (int i = 0; i < kLineCount; ++i) {
        if (same(kLines[i].id, id)) return i;
    }
    return -1;
}

// The game's two arenas, cut into the heaps that HeapMemoryWatcher makes, in the order it makes them.
struct Part {
    int arena;
    int line;
};
constexpr Part kParts[] = {
    {GXB_MEM1, find("system.game_heap")}, {GXB_MEM1, find("audio.heap")},       {GXB_MEM1, find("stationed.napa")},
    {GXB_MEM1, find("scene.napa")},       {GXB_MEM2, find("audio.aram")},       {GXB_MEM2, find("stationed.gddr")},
    {GXB_MEM2, find("scene.files")},      {GXB_MEM2, find("scene.gddr")},
};
constexpr bool parts_fit() {
    for (Part part : kParts) {
        if (part.line < 0 || kLines[part.line].budget % kPage) return false;
    }
    return true;
}
static_assert(parts_fit(), "a part of the arenas is not in port/ledger.toml, or isn't whole 4 KB pages");
static_assert(kLines[find("audio.aram")].budget == GXB_MEM_ARAM_BYTES, "gxb/mem.h and port/ledger.toml disagree");

struct Block {
    void* at;
    uint32_t bytes;  // whole pages
    int8_t line;
    int8_t kind;
};
struct Heap {
    void* heap;
    void* start;
    void (*read)(void*, uint32_t*, uint32_t*);
    int line;
};

Block blocks[128];
Heap heaps[12];
uint32_t held[kLineCount];    // of the budget, the lines inside included
uint32_t direct[kLineCount];  // on this line itself
uint32_t peak[kLineCount];
bool in_arena[kLineCount];
uint32_t machine_peak;
bool peaks_by_scene;

void* arena_low[2];
void* arena_high[2];
bool arena_open;

char scene[32] = "boot";
uint32_t changes;
uint32_t before_change;
volatile bool cpu_wrote;

struct Lock {
    Lock() { gxb_mem_backend_lock(); }
    ~Lock() { gxb_mem_backend_unlock(); }
};

__attribute__((format(printf, 1, 2))) void say(const char* format, ...) {
    char line[224];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    gxb_mem_backend_log(line);
}

unsigned number(uint32_t value) { return static_cast<unsigned>(value); }  // uint32_t is long in game code

const char* or_unnamed(const char* name) { return name && *name ? name : "(no name)"; }

// Logs the message on one line and stops with it on several, short enough for the screen. Never while holding the lock.
[[noreturn]] void out_of_memory(const char* what, const char* id, const char* name, uint32_t asked, const char* room) {
    say("out of memory: %s %s, asked %u bytes, %s, for %s, scene %s", what, id, number(asked), room, or_unnamed(name), scene);
    char text[224];
    snprintf(text, sizeof text, "OUT OF MEMORY\n%s %s\nFOR %s\nASKED %u BYTES\n%s\nSCENE %s", what, id, or_unnamed(name),
             number(asked), room, scene);
    gxb_mem_backend_stop(text, 1);
}

[[noreturn]] void misuse(const char* id, const char* why) {
    char text[160];
    snprintf(text, sizeof text, "pool %s %s", id, why);
    say("%s", text);
    gxb_mem_backend_stop(text, 0);
}

int find_or_stop(const char* id) {
    int line = find(id);
    if (line < 0) misuse(id, "is not in port/ledger.toml");
    return line;
}

void charge(int line, uint32_t bytes) {
    direct[line] += bytes;
    if (!in_arena[line] && direct[line] > peak[line]) peak[line] = direct[line];
    for (int i = line; i >= 0; i = kLines[i].parent) held[i] += bytes;
}
void discharge(int line, uint32_t bytes) {
    direct[line] -= bytes;
    for (int i = line; i >= 0; i = kLines[i].parent) held[i] -= bytes;
}

// The line on the way up that has no room for this many bytes, or -1.
int full_line(int line, uint32_t bytes, uint32_t whole) {
    for (int i = line; i >= 0; i = kLines[i].parent) {
        uint32_t left = kLines[i].budget - held[i];
        if (bytes > left || whole > left) return i;  // both: rounding a huge size up gives 0
    }
    return -1;
}

[[noreturn]] void over_budget(int line, uint32_t left, uint32_t bytes, const char* name) {
    char room[64];
    snprintf(room, sizeof room, "%u of %u free", number(left), number(kLines[line].budget));
    out_of_memory(kLines[line].kind, kLines[line].id, name, bytes, room);
}

uint32_t machine_in_use() {
    uint32_t bytes = gxb_mem_backend_in_use();
    if (!bytes) {
        for (int i = 0; i < kLineCount; ++i) {
            if (kLines[i].parent < 0) bytes += held[i];
        }
    }
    if (bytes > machine_peak) machine_peak = bytes;
    return bytes;
}

void* take(int kind, const char* id, const char* name, uint32_t bytes, uint32_t align, int mode) {
    int line = find_or_stop(id);
    if (!same(kLines[line].kind, "pool")) {
        char why[96];
        snprintf(why, sizeof why, "its kind in port/ledger.toml is %s, so nothing can be taken from it", kLines[line].kind);
        misuse(id, why);
    }
    if (align < kPage) align = kPage;
    if (align & (align - 1)) misuse(id, "asked for an alignment that isn't a power of two");
    uint32_t whole = (bytes + kPage - 1) / kPage * kPage;
    if (!bytes) whole = kPage;

    int full;
    uint32_t left = 0;
    void* at = nullptr;
    Block* slot = nullptr;
    {
        Lock lock;
        full = full_line(line, bytes, whole);
        if (full >= 0) {
            left = kLines[full].budget - held[full];
        } else {
            for (Block& block : blocks) {
                if (!block.at) {
                    slot = &block;
                    break;
                }
            }
            // The size asked for, not the whole pages, so the host build can catch the first byte too many.
            if (slot) at = gxb_mem_backend_take(kind, bytes, align, mode);
            if (at) {
                *slot = {at, whole, static_cast<int8_t>(line), static_cast<int8_t>(kind)};
                charge(line, whole);
                machine_in_use();
            }
        }
    }
    if (full >= 0) over_budget(full, left, bytes, name);
    if (!slot) misuse(id, "has no place left in the table of blocks. Take fewer, bigger ones");
    if (!at) {
        // Within its budget, so some other line is over, or free memory is in pieces.
        uint32_t used = machine_in_use();
        char room[64];
        snprintf(room, sizeof room, "%u free on the console%s", number(used < kMachine ? kMachine - used : 0),
                 kind == GXB_BLOCK_PAGES ? "" : ", not in one piece");
        out_of_memory("pool", id, name, bytes, room);
    }
    static const char* const kModes[] = {"cached", "write-combined", "uncached"};
    say("mem: %s, %s: %u bytes at %p, %s%s", id, or_unnamed(name), number(whole), at, kModes[mode],
        kind == GXB_BLOCK_PAGES ? ", not contiguous" : "");
    return at;
}

// Bytes in use inside the heap that fills this part of the arenas.
uint32_t heap_use(const Heap& heap) {
    uint32_t size = 0, free = 0;
    heap.read(heap.heap, &size, &free);
    return size - free;
}
uint32_t in_use(int line) {
    if (!in_arena[line]) return direct[line];
    uint32_t bytes = 0;
    for (const Heap& heap : heaps) {
        if (heap.heap && heap.line == line) bytes += heap_use(heap);
    }
    if (bytes > peak[line]) peak[line] = bytes;
    return bytes;
}
uint32_t all_in_use() {
    uint32_t bytes = gxb_mem_backend_image();
    for (int i = 0; i < kLineCount; ++i) bytes += in_use(i);
    return bytes;
}

void mem_line(const char* id, uint32_t size, uint32_t used, uint32_t most) {
    say("[mem] id=%s size=%u used=%u peak=%u scene=%s%s", id, number(size), number(used), number(most), scene,
        gxb_mem_backend_held() ? "" : "(128MB)");
}

}  // namespace

extern "C" {

void* gxb_mem_take(const char* id, const char* name, uint32_t bytes, uint32_t align, int mode) {
    return take(GXB_BLOCK_CONTIGUOUS, id, name, bytes, align, mode);
}

void* gxb_mem_take_pages(const char* id, const char* name, uint32_t bytes, int mode) {
    return take(GXB_BLOCK_PAGES, id, name, bytes, 0, mode);
}

void gxb_mem_give(void* block) {
    if (!block) return;
    {
        Lock lock;
        for (Block& candidate : blocks) {
            if (candidate.at != block) continue;
            discharge(candidate.line, candidate.bytes);
            gxb_mem_backend_give(candidate.kind, block);
            candidate.at = nullptr;
            return;
        }
    }
    char address[24];
    snprintf(address, sizeof address, "%p", block);
    misuse(address, "is not a block in use");
}

void gxb_mem_note(const char* id, const char* name, uint32_t bytes) {
    int line = find_or_stop(id);
    if (!same(kLines[line].kind, "pool") && !same(kLines[line].kind, "stack")) {
        misuse(id, "is not a pool or a stack in port/ledger.toml");
    }
    int full;
    uint32_t left = 0;
    {
        Lock lock;
        full = full_line(line, bytes, bytes);
        if (full >= 0) {
            left = kLines[full].budget - held[full];
        } else {
            charge(line, bytes);
            machine_in_use();
        }
    }
    if (full >= 0) over_budget(full, left, bytes, name);
}

uint32_t gxb_mem_budget(const char* id) { return kLines[find_or_stop(id)].budget; }
uint32_t gxb_mem_used(const char* id) { return held[find_or_stop(id)]; }

int gxb_mem_arena_open(void) {
    Lock lock;
    if (arena_open) return 1;
    uint32_t bytes[2] = {};
    for (Part part : kParts) bytes[part.arena] += kLines[part.line].budget;
    for (Part part : kParts) {
        if (full_line(part.line, kLines[part.line].budget, kLines[part.line].budget) < 0) continue;
        say("mem: arenas: %s is in use already", kLines[part.line].id);
        return 0;
    }

    char* first = static_cast<char*>(gxb_mem_backend_take(GXB_BLOCK_ARENA, bytes[0] + bytes[1], kPage, GXB_MEM_CACHED));
    char* second = first ? first + bytes[0] : nullptr;
    bool pieces = !first;
    if (pieces) {
        // The bigger one first, while the big free pieces are whole.
        second = static_cast<char*>(gxb_mem_backend_take(GXB_BLOCK_ARENA, bytes[1], kPage, GXB_MEM_CACHED));
        if (second) first = static_cast<char*>(gxb_mem_backend_take(GXB_BLOCK_ARENA, bytes[0], kPage, GXB_MEM_CACHED));
        if (!first) {
            if (second) gxb_mem_backend_give(GXB_BLOCK_ARENA, second);
            say("mem: arenas: no room for %u and %u bytes, %u in use", number(bytes[0]), number(bytes[1]),
                number(machine_in_use()));
            return 0;
        }
    }
    for (Part part : kParts) {
        in_arena[part.line] = true;
        charge(part.line, kLines[part.line].budget);
    }
    arena_low[0] = first;
    arena_low[1] = second;
    arena_high[0] = first + bytes[0];
    arena_high[1] = second + bytes[1];
    arena_open = true;
    machine_in_use();
    say("mem: arenas: MEM1 %u bytes at %p, MEM2 %u bytes at %p, in %s", number(bytes[0]), arena_low[0], number(bytes[1]),
        arena_low[1], pieces ? "two pieces" : "one piece");
    return 1;
}

void gxb_mem_arena(int which, void** low, void** high) {
    if (!gxb_mem_arena_open()) {
        uint32_t bytes = 0;
        for (Part part : kParts) bytes += kLines[part.line].budget;
        out_of_memory("arena", "MEM1 and MEM2", "the game", bytes, "not in one or two pieces");
    }
    *low = arena_low[which];
    *high = arena_high[which];
}

void gxb_mem_cpu_wrote(const void*, uint32_t) { cpu_wrote = true; }

// One write-back per start of the GPU, however many ranges the game marked. A Pentium III has no instruction for a single
// range (clflush came later). Cleared first: what another thread marks in between is then written back next time as well.
void gxb_mem_gpu_sync(void) {
    if (cpu_wrote) {
        cpu_wrote = false;
        gxb_mem_backend_write_back();
    }
    gxb_mem_backend_fence();
}

void gxb_mem_report(void) {
    if (!gxb_mem_backend_held()) {
        say("mem: THE MEMORY ABOVE 64 MB IS NOT HELD. This report doesn't show that the build fits a 64 MB console");
    }
    uint32_t image = gxb_mem_backend_image();
    if (image) mem_line("xbe", image, image, image);
    for (int i = 0; i < kLineCount; ++i) {
        uint32_t used = in_use(i);
        if (direct[i] || peak[i]) mem_line(kLines[i].id, direct[i], used, peak[i]);
    }
    uint32_t machine = machine_in_use();
    mem_line("free", kMachine, machine, machine_peak);
}

void gxb_mem_crash_lines(void (*print)(const char* format, ...)) {
    print("[memory] scene %s%s, change %u, our lines as peak/size in KB:", scene,
          gxb_mem_backend_held() ? "" : ", 64 MB NOT HELD", number(changes));
    for (int i = 0; i < kLineCount;) {
        struct { const char* id; uint32_t peak, size; } row[3] = {{"", 0, 0}, {"", 0, 0}, {"", 0, 0}};
        int used = 0;
        for (; i < kLineCount && used < 3; ++i) {
            if (direct[i] || peak[i]) row[used++] = {kLines[i].id, peak[i] / 1024, direct[i] / 1024};
        }
        if (used == 1) print("[memory] %s %u/%u", row[0].id, number(row[0].peak), number(row[0].size));
        if (used == 2) {
            print("[memory] %s %u/%u, %s %u/%u", row[0].id, number(row[0].peak), number(row[0].size), row[1].id,
                  number(row[1].peak), number(row[1].size));
        }
        if (used == 3) {
            print("[memory] %s %u/%u, %s %u/%u, %s %u/%u", row[0].id, number(row[0].peak), number(row[0].size), row[1].id,
                  number(row[1].peak), number(row[1].size), row[2].id, number(row[2].peak), number(row[2].size));
        }
    }
}

void gxb_mem_scene_end(const char* name) {
    size_t i = 0;
    for (; name && name[i] && i < sizeof scene - 1; ++i) scene[i] = name[i] > ' ' && name[i] <= '~' ? name[i] : '_';
    if (!i) scene[i++] = '-';
    scene[i] = '\0';
    gxb_mem_report();
    before_change = all_in_use();
}

void gxb_mem_scene_freed(void) {
    for (int i = 0; peaks_by_scene && i < kLineCount; ++i) {
        if (in_arena[i]) peak[i] = 0;  // what is in use counts again right below
    }
    uint32_t kept = all_in_use();
    say("[mem] change=%u freed=%u kept=%u scene=%s", number(++changes),
        number(before_change > kept ? before_change - kept : 0), number(kept), scene);
}

void gxb_mem_watch(const char* id, void* heap, void* start, void (*read)(void*, uint32_t*, uint32_t*)) {
    int line = find_or_stop(id);
    for (Heap& slot : heaps) {
        if (slot.heap) continue;
        slot = {heap, start, read, line};
        return;
    }
    misuse(id, "has no place left in the table of heaps");
}

int gxb_mem_heap_at(int index, const char** id, uint32_t* size, uint32_t* used, uint32_t* most) {
    for (const Heap& slot : heaps) {
        if (!slot.heap || index--) continue;
        uint32_t free = 0;
        slot.read(slot.heap, size, &free);
        *id = kLines[slot.line].id;
        *used = in_use(slot.line);
        *most = peak[slot.line];
        return 1;
    }
    return 0;
}

void gxb_mem_peaks_by_scene(void) { peaks_by_scene = true; }

void gxb_mem_unwatch(void* heap) {
    for (Heap& slot : heaps) {
        if (!slot.heap || slot.heap != heap) continue;
        in_use(slot.line);  // its last chance to raise the peak
        slot.heap = nullptr;
    }
}

void gxb_mem_watch_peak(void* heap) {
    for (const Heap& slot : heaps) {
        if (slot.heap != heap) continue;
        uint32_t bytes = heap_use(slot);
        if (bytes > peak[slot.line]) peak[slot.line] = bytes;
        return;
    }
}

void gxb_mem_heap_full(const void* start, uint32_t asked, int align, uint32_t biggest, uint32_t free) {
    const char* id = "(not in the ledger)";
    const char* where = "heap";
    for (const Heap& slot : heaps) {
        if (!slot.heap) continue;
        uint32_t size = 0, unused = 0;
        slot.read(slot.heap, &size, &unused);
        const char* low = static_cast<const char*>(slot.start);
        const char* at = static_cast<const char*>(start);
        if (at < low || at >= low + size) continue;
        id = kLines[slot.line].id;
        if (at != low) where = "a heap inside";
    }
    char room[96], name[32];
    snprintf(room, sizeof room, "%u free, %u in one piece", number(free), number(biggest));
    snprintf(name, sizeof name, "alignment %d", align);
    out_of_memory(where, id, name, asked, room);
}

}  // extern "C"

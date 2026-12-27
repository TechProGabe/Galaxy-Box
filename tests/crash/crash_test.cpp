// The console-free parts of S01: text, line buffer, file layout, black box, hang decision, and finding calls on a stack.
//   crash_test                            runs the checks
//   crash_test scan <code> <base> <stack> prints the calls found, as crash.cpp prints them; test_crash.py makes the files
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "divisions.h"
#include "gxb/chip_core.h"
#include "gxb/crash_core.h"
#include "gxb/divide_core.h"
#include "gxb/log_core.h"
#include "gxb/watchdog_core.h"

using namespace gxb::core;

static int failures;
#define CHECK(what) \
    do { \
        if (!(what)) printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #what), ++failures; \
    } while (0)

// --- text ---
static uint32_t ours(char* out, uint32_t size, bool* cut, const char* format, ...) {
    va_list args;
    va_start(args, format);
    uint32_t used = format_text(out, size, cut, format, args);
    va_end(args);
    return used;
}
template <typename... Args>
static void same(const char* format, Args... args) {
#pragma clang diagnostic ignored "-Wformat-security"
    char a[128], b[128];
    bool cut;
    uint32_t used = ours(a, sizeof a, &cut, format, args...);
    int length = snprintf(b, sizeof b, format, args...);
    if (strcmp(a, b) || static_cast<int>(used) != length || cut) printf("FAIL %s: \"%s\", C says \"%s\"\n", format, a, b), ++failures;
}

static void text() {
    same("plain %% text");
    for (int value : {0, 1, -1, 42, -12345, 2147483647, -2147483647 - 1}) {
        for (const char* format : {"%d", "%5d", "%-5d|", "%05d", "%+d", "% d", "%.3d", "%8.3d", "%x", "%08x", "%#x", "%X", "%u", "%hd", "%hhu"})
            same(format, value);
        same("%*d", 9, value);
        same("%-*d|", 9, value);
        same("%lld %llu %llx", value * 1000000007ll, value * 1000000007ull, value * 1000000007ull);
        same("%ld %lu %08lx", static_cast<long>(value), static_cast<unsigned long>(value), static_cast<unsigned long>(value));
    }
    for (double value : {0.0, 1.0, -1.5, 0.1, 99.996, 1234567.891, 1e-7, 16.6667, 4294967296.5, 1e15, 5e-324, 0.03125})
        for (const char* format : {"%f", "%.3f", "%8.2f", "%-9.1f|", "%09.3f", "%+.2f", "%.9f"}) same(format, value);
    same("%s %10s %-10s| %.2s %c", "one", "two", "three", "four", '5');
    same("%zu %i", sizeof(int), 7);
    same("%f %f", static_cast<double>(INFINITY), static_cast<double>(-INFINITY));
    char out[16];
    bool cut;
    CHECK(ours(out, 16, &cut, "%s", static_cast<const char*>(nullptr)) == 6 && !strcmp(out, "(null)"));
    CHECK(ours(out, 16, &cut, "0123456789abcdefgh") == 15 && cut && !strcmp(out, "0123456789abcde"));
    CHECK(ours(out, 16, &cut, "0123456789abcde") == 15 && !cut);
    CHECK(ours(out, 16, &cut, "a%qb%d", 1) == 6 && !strcmp(out, "a%qb%d"));  // the rest is copied
    CHECK(ours(out, 16, &cut, "%f", 1e300) == 3 && !strcmp(out, "big"));
}

static std::string line(uint32_t ms, const char* format, ...) {
    char out[kLine];
    va_list args;
    va_start(args, format);
    uint32_t length = make_line(out, ms, format, args);
    va_end(args);
    return std::string(out, length);
}

static void lines() {
    char old[64];  // the format main.cpp used until S01
    for (uint32_t ms : {0u, 7u, 1234u, 59999u, 86400000u, 999999999u, 4294967295u}) {
        snprintf(old, sizeof old, "%6u.%03u boot\r\n", ms / 1000, ms % 1000);
        CHECK(line(ms, "boot") == old);
    }
    std::string big(400, 'x');
    std::string got = line(5, "%s", big.c_str());
    CHECK(got.size() == 255 && got.substr(250) == "...\r\n" && got[249] == 'x');
    CHECK(line(5, "%s", std::string(242, 'y').c_str()) == "     0.005 " + std::string(242, 'y') + "\r\n");  // just fits
    CHECK(line(5, "a\nb\tc") == "     0.005 a b c\r\n");
}

// --- buffer and file ---
struct File {
    std::string bytes;
    bool operator()(const char* data, uint32_t length, uint32_t at) {
        if (at + length > kFileLimit) printf("FAIL: write past the limit\n"), ++failures;
        if (bytes.size() < at + length) bytes.resize(at + length, '\0');
        bytes.replace(at, length, data, length);
        return true;
    }
};

static void buffer() {
    static Ring<1024> ring;
    std::string text = "0123456789\r\n";
    int in = 0;
    while (ring.push(text.data(), 12)) ++in;
    CHECK(in == 85 && ring.lost == 1);  // full; nothing overwritten
    ring.push(text.data(), 12);
    File file;
    CHECK(drain(ring, std::ref(file)));
    CHECK(file.bytes.size() == 85 * 12 && ring.written == ring.head);
    ring.push(text.data(), 12);
    drain(ring, std::ref(file));
    CHECK(file.bytes.substr(85 * 12) == "       (2 lines lost)\r\n" + text);
    char out[100];
    uint32_t length = ring.tail(out, sizeof out);
    CHECK(length <= 100 && std::string(out, length).substr(0, 12) == text);  // starts at a line, and ends with the last one
    CHECK(std::string(out, length).substr(length - 12) == text);
}

// When the log's thread writes: seldom, but nothing waits for long, and a lot of lines not at all
static void batches() {
    gxb::core::Batch batch = {};
    CHECK(!batch.due(0, 4096, 100));
    CHECK(!batch.due(80, 4096, 0xFFFFFE00));  // the milliseconds may go round
    CHECK(!batch.due(160, 4096, 0xFFFFFE00 + 1999));
    CHECK(batch.due(160, 4096, 0xFFFFFE00 + 2000));
    CHECK(!batch.due(80, 4096, 5000));        // counted anew
    CHECK(batch.due(4096, 4096, 5001));
    CHECK(!batch.due(80, 4096, 6000) && !batch.due(0, 4096, 6500) && !batch.due(80, 4096, 8400));  // somebody else wrote it
}

static std::string wrap() {
    static Ring<8192> ring;
    static File file;
    uint32_t total = 0;
    for (int i = 0; total < 3 * kFileLimit + 100000; ++i) {
        std::string text = line(static_cast<uint32_t>(i), "line %d%s", i, i % 7 ? "" : " and some more of it");
        CHECK(ring.push(text.data(), static_cast<uint32_t>(text.size())));
        total += static_cast<uint32_t>(text.size());
        if (i % 13 == 0) drain(ring, std::ref(file));
    }
    drain(ring, std::ref(file));
    CHECK(file.bytes.size() == kFileLimit);
    CHECK(file.bytes.find(kMarker) != std::string::npos && file.bytes.find(kMarker) == file.bytes.rfind(kMarker));
    return file.bytes;
}

static void threads() {
    static Ring<8192> ring;
    static File file;
    constexpr int kThreads = 8, kLines = 800;
    volatile bool done = false;
    std::thread writer([&] {
        while (!done) drain(ring, std::ref(file));
        drain(ring, std::ref(file));
    });
    std::vector<std::thread> all;
    for (int t = 0; t < kThreads; ++t) {
        all.emplace_back([t] {
            for (int i = 0; i < kLines; ++i) {
                std::string text = line(0, "thread %d line %d end", t, i);
                ring.push(text.data(), static_cast<uint32_t>(text.size()));
                if (i % 50 == 0) std::this_thread::yield();
            }
        });
    }
    for (std::thread& thread : all) thread.join();
    done = true;
    writer.join();
    // Lines are whole, in order within a thread, and every missing one was counted.
    int next[kThreads] = {}, seen = 0, lost = static_cast<int>(ring.lost);
    if (ring.head > kKept) printf("FAIL: the test is too big for the file\n"), ++failures;
    size_t at = 0;
    while (at < file.bytes.size() && file.bytes.compare(at, sizeof kMarker - 1, kMarker)) {
        size_t end = file.bytes.find("\r\n", at);
        std::string text = file.bytes.substr(at, end - at);
        int t, i, n;
        if (sscanf(text.c_str(), "     0.000 thread %d line %d end", &t, &i) == 2 && text.substr(text.size() - 4) == " end") {
            CHECK(t < kThreads && i >= next[t]);
            next[t] = i + 1;
            ++seen;
        } else if (sscanf(text.c_str(), " (%d lines lost)", &n) == 1) {
            lost += n;
        } else {
            printf("FAIL: broken line \"%s\"\n", text.c_str()), ++failures;
        }
        at = end + 2;
    }
    CHECK(seen + lost == kThreads * kLines);
}

static void box() {
    char sector[kSector];
    memcpy(sector + kBoxText, "running after 1.000 s", 21);
    box_seal(sector, 21);
    CHECK(box_good(sector) && sector[kSector - 1] == '\n' && !memcmp(sector, "GXBBOX1 ", 8));
    for (uint32_t i : {0u, 9u, kBoxText, kSector / 2, kSector - 1}) {
        sector[i] ^= 1;
        CHECK(!box_good(sector));
        sector[i] ^= 1;
    }
    memset(sector, 0, sizeof sector);
    CHECK(!box_good(sector));
    box_seal(sector, 5000);  // too much is cut, not written past the end
    CHECK(box_good(sector));
    const auto before_reset = [&](const char* text) {
        memcpy(sector + kBoxText, text, strlen(text));
        box_seal(sector, static_cast<uint32_t>(strlen(text)));
        return box_before_reset(sector);
    };
    CHECK(before_reset("running, L + R held, after 1.000 s"));
    CHECK(!before_reset("running after 1.000 s") && !before_reset("hung after 1.000 s") && !before_reset("left after 1.000 s") && !before_reset(""));
    CHECK(first_line("one\r\ntwo", 8) == 3 && first_line("one\ntwo", 7) == 3 && first_line("one", 3) == 3 && first_line("", 0) == 0);
}

// --- logs of earlier starts ---
static void old_logs() {
    char name[16];
    const char* const names[] = {"boot.log", "boot_prev.log", "boot_2.log", "boot_3.log", "boot_4.log", "boot_5.log", "boot_6.log", "boot_7.log", "boot_8.log"};
    for (uint32_t age = 0; age <= kOldLogs; ++age) {
        log_name(age, name);
        CHECK(!strcmp(name, names[age]));
    }

    // Every set of files, and the power going before every step. Files hold the number of their start
    struct Folder {
        int* files;
        int* left;
        void remove(uint32_t age) const {
            if ((*left)-- > 0) files[age] = 0;
        }
        Moved move(uint32_t age) const {
            if (!files[age]) return Moved::kNothingThere;
            if (files[age + 1]) return Moved::kInTheWay;
            if ((*left)-- > 0) files[age + 1] = files[age], files[age] = 0;
            return Moved::kYes;
        }
    };
    const auto kept = [](const int* files) {
        std::vector<int> all;
        for (uint32_t age = 0; age <= kOldLogs; ++age)
            if (files[age]) all.push_back(files[age]);
        return all;
    };
    for (uint32_t set = 0; set < 1u << (kOldLogs + 1); ++set) {
        const bool full = set == (1u << (kOldLogs + 1)) - 1;
        for (int steps = 0; steps < 12; ++steps) {
            int files[kOldLogs + 1] = {}, left = steps;
            for (uint32_t age = 0; age <= kOldLogs; ++age) files[age] = set >> age & 1 ? 100 - static_cast<int>(age) : 0;
            std::vector<int> before = kept(files);
            shift_logs(Folder{files, &left});
            std::vector<int> after = kept(files);
            if (full && steps) before.pop_back();                // only the oldest, and only if there was no room
            CHECK(before == after);
            CHECK(std::is_sorted(after.rbegin(), after.rend()));
            if (steps == 11) CHECK(!files[0]);
        }
    }
}

// --- the graphics chip ---
static void refusals() {
    Refusals all;
    const auto note = [&](uint32_t source, uint32_t object_class, uint32_t method, uint32_t data, uint32_t get) {
        return all.note({source, object_class, method, data, get});
    };
    CHECK(!all.kinds() && !all.total());
    CHECK(note(2, 0x97, 0x1D94, 5, 0x1000) && !note(2, 0x97, 0x1D94, 6, 0x2000));
    CHECK(all.kinds() == 1 && all.total() == 2 && all[0].data == 5 && all[0].get == 0x1000);  // the first stays
    CHECK(note(4, 0x97, 0x1D94, 5, 0) && note(2, 0x9F, 0x1D94, 5, 0) && note(2, 0x97, 0x1D98, 5, 0));
    for (uint32_t i = 0; i < 100; ++i) CHECK(note(2, 0x62, i * 4, 0, 0) == (i < 4));
    CHECK(all.kinds() == Refusals::kKinds && all.total() == 105 && all[7].method == 12);
}

// --- watchdog ---
struct Game {
    HangCheck check;
    uint64_t now = 5000000000u;
    uint32_t frames = 0, progress = 0;
    int hangs = 0, backs = 0;
    void run(int seconds, int frames_each, bool loading = false, int progress_each = 0, uint64_t step = 1000000000u) {
        for (int i = 0; i < seconds; ++i) {
            now += step;
            frames += static_cast<uint32_t>(frames_each);
            progress += static_cast<uint32_t>(progress_each);
            HangCheck::Result result = check.step(now, frames, progress, loading || frames == 0);
            hangs += result == HangCheck::kHang;
            backs += result == HangCheck::kBack;
        }
    }
};

static void hangs() {
    {
        Game game;
        game.run(45, 0);  // a slow boot
        CHECK(game.hangs == 0);
        game.run(30, 0);
        CHECK(game.hangs == 1);  // and one that never ends; reported once
    }
    {
        Game game;
        game.run(100, 60);
        game.run(9, 0);
        CHECK(game.hangs == 0);
        game.run(3, 0);
        CHECK(game.hangs == 1 && game.check.stood_seconds >= 10);
        game.run(1000, 0);
        CHECK(game.hangs == 1 && game.backs == 0);
        game.run(1, 1);
        CHECK(game.backs == 1 && game.check.stood_seconds >= 1000);
        game.run(5, 60);
        game.run(12, 0);
        CHECK(game.hangs == 2);
    }
    {
        Game game;
        game.run(10, 60);
        game.run(55, 0, true);  // a long load
        game.run(9, 0, false);  // whose first frame takes a while: counted from the end of the load
        CHECK(game.hangs == 0);
        game.run(5, 60);
        game.run(400, 0, true, 1);  // checking the whole pack, chunk by chunk
        CHECK(game.hangs == 0);
        game.run(70, 0, true);
        CHECK(game.hangs == 1);
    }
    {
        Game game;
        game.run(10, 60);
        game.run(2, 0, false, 0, 3600000000000u);  // the clock jumps an hour ahead
        CHECK(game.hangs == 0);
        game.run(5, 60);
        game.now -= 4000000000u;  // or back
        game.run(5, 60);
        CHECK(game.hangs == 0);
        game.run(16, 0);
        CHECK(game.hangs == 1);
    }
    {
        Game game;
        game.frames = 0xFFFFFFF0u;  // the frame counter goes round
        game.run(100, 7);
        CHECK(game.hangs == 0);
    }
}

// --- stack ---
static void calls() {
    // Every form of call, then things that only look like one.
    const uint8_t code[] = {
        0xE8, 0x05, 0, 0, 0,                       // 5: call +5
        0xFF, 0xD0,                                // 7: call eax
        0xFF, 0x13,                                // 9: call [ebx]
        0xFF, 0x50, 0x10,                          // 12: call [eax+16]
        0xFF, 0x54, 0x24, 0x08,                    // 16: call [esp+8]
        0xFF, 0x15, 1, 2, 3, 4,                    // 22: call [address]
        0xFF, 0x90, 1, 2, 3, 4,                    // 28: call [eax+disp32]
        0xFF, 0x94, 0x81, 1, 2, 3, 4,              // 35: call [ecx+eax*4+disp32]
        0xFF, 0x14, 0x85, 1, 2, 3, 4,              // 42: call [eax*4+disp32]
        0xFF, 0x14, 0x81,                          // 45: call [ecx+eax*4]
        0xFF, 0xE0,                                // 47: jmp eax
        0xFF, 0x75, 0x08,                          // 50: push [ebp+8]
        0xE8, 0, 0, 0, 0x40,                       // 55: call far outside
        0x90,
    };
    const CodeRange range = {0x20000, 0x20000 + sizeof code, code};
    Frame frame;
    std::vector<uint32_t> found;
    for (uint32_t i = 0; i <= sizeof code; ++i) {
        if (after_call(&range, 1, 0x20000 + i, &frame)) found.push_back(i);
    }
    CHECK((found == std::vector<uint32_t>{5, 7, 9, 12, 16, 22, 28, 35, 42, 45}));
    CHECK(after_call(&range, 1, 0x20005, &frame) && frame.target == 0x2000A);
    CHECK(!after_call(&range, 1, 0x1FFFF, &frame) && !after_call(&range, 1, 0, &frame) && !after_call(&range, 1, ~0u, &frame));
    const uint32_t stack[] = {0, 0x12345678, 0x31234, 8, 0x246, 0x20005, 1, 0x20007};
    CHECK(interrupted_at(stack, stack + 8) == 0x31234);
    CHECK(interrupted_at(stack + 3, stack + 8) == 0 && interrupted_at(stack, stack + 4) == 0);
    const uint32_t* at = stack;
    Frame frames[1];
    CHECK(find_calls(&at, stack + 8, &range, 1, frames, 1) == 1 && frames[0].address == 0x20005 && at == stack + 6);
    CHECK(find_calls(&at, stack + 8, &range, 1, frames, 1) == 1 && frames[0].address == 0x20007);
    CHECK(find_calls(&at, stack + 8, &range, 1, frames, 1) == 0 && at == stack + 8);
}

static std::vector<uint8_t> read(const char* path) {
    std::vector<uint8_t> data;
    FILE* file = fopen(path, "rb");
    if (!file) exit(2);
    for (int c; (c = fgetc(file)) != EOF;) data.push_back(static_cast<uint8_t>(c));
    fclose(file);
    return data;
}

// --- divisions that x86 refuses and the Wii doesn't ---
static void divide() {
    constexpr uint32_t kStack = 0x8009F000;
    uint32_t forms = 0, overflows = 0;
    std::set<uint32_t> named;
    const auto run = [&](const divisions::Case& c, const std::vector<uint8_t>& code, Divider& now) {
        const uint8_t* const exact = new uint8_t[code.size()];  // so that ASan sees a byte too many
        std::copy(code.begin(), code.end(), const_cast<uint8_t*>(exact));
        const bool done = divide_as_the_wii(now, exact, static_cast<uint32_t>(code.size()), [&](uint32_t at) {
            CHECK(c.memory && at - c.at < c.bytes);
            return static_cast<uint8_t>(c.value >> (at - c.at) * 8);
        });
        delete[] exact;
        return done;
    };
    const auto state = [](const divisions::Case& c) {
        Divider now;
        memcpy(now.r, c.r, sizeof now.r);
        now.ip = 0x20000;
        return now;
    };
    for (const divisions::Case& c : divisions::all(kStack, 1, true)) {
        ++forms;
        size_t op = 0;
        while (c.code[op] < 0xF6) ++op;
        const uint32_t mod_rm = c.code[op + 1];
        named.insert(c.bytes << 16 | mod_rm << 8 | (mod_rm < 0xC0 && (mod_rm & 7) == 4 ? c.code[op + 2] : 0));
        Divider now = state(c);
        const bool done = run(c, c.code, now);
        CHECK(done);
        CHECK(!memcmp(now.r, c.after, sizeof now.r));
        CHECK(now.ip == 0x20000 + c.code.size());
        // Cut short
        for (size_t length = 0; length < c.code.size(); ++length) {
            now = state(c);
            CHECK(!run(c, {c.code.begin(), c.code.begin() + static_cast<long>(length)}, now));
        }
        // The upper half isn't what a compiler puts there: a longer number, which PowerPC has no instruction for
        if (!c.memory) continue;
        overflows += c.value != 0;
        now = state(c);
        now.r[c.bytes == 1 ? 0 : 2] ^= c.bytes == 1 ? 0x0100 : 1;
        const Divider before = now;
        const auto value = [&](uint32_t) { return static_cast<uint8_t>(c.value); };
        CHECK(!divide_as_the_wii(now, c.code.data(), static_cast<uint32_t>(c.code.size()), value) && !memcmp(&now, &before, sizeof now));
    }
    CHECK(named.size() == 3 * 2 * (3 * (7 + 256) + 8) && overflows > 1000);
    // By hand, from the instruction set's tables
    const auto one = [&](std::vector<uint8_t> code, uint32_t a, uint32_t d, uint32_t c, bool good, uint32_t q = 0, uint32_t rest = 0) {
        Divider now = {{a, c, d, 0, kStack, 0, 0, 0}, 0x20000};
        const Divider before = now;
        const bool done = divide_as_the_wii(now, code.data(), static_cast<uint32_t>(code.size()), [](uint32_t) { return uint8_t{0}; });
        CHECK(done == good);
        if (good) CHECK(now.r[0] == q && now.r[2] == rest && now.ip == before.ip + code.size());
        else CHECK(!memcmp(&now, &before, sizeof now));
    };
    one({0xF7, 0xF9}, 7, 0, 0, true, 0, 7);                                     // idiv ecx
    one({0xF7, 0xF9}, ~6u, ~0u, 0, true, ~0u, ~6u);
    one({0xF7, 0xF9}, 0x80000000, ~0u, ~0u, true, ~0u, 0x7FFFFFFF);
    one({0xF7, 0xF1}, 0x80000000, 0, 0, true, 0, 0x80000000);                   // div ecx
    one({0x66, 0xF7, 0xF9}, 0x12348000, 0x5678FFFF, 0xFFFF, true, 0x12348000, 0x56780000);
    one({0x26, 0xF7, 0x3C, 0x8D, 4, 0, 0, 0}, 9, 0, 1, true, 0, 9);             // idiv dword es:[ecx*4+4]
    one({0xF7, 0xF9}, 7, 0, 3, false);                                          // the CPU does these
    one({0xF7, 0xF9}, 7, 1, 0, false);                                          // 2^32 + 7
    one({0xF7, 0xF1}, 7, ~0u, 0, false);
    one({0xF7, 0xF1}, 0x80000000, ~0u, ~0u, false);                             // unsigned has no such overflow
    one({0xF7, 0xE1}, 7, 0, 0, false);                                          // mul
    one({0xF7, 0xD9}, 7, 0, 0, false);                                          // neg
    one({0x64, 0xF7, 0x39}, 7, 0, 0, false);                                    // fs:
    one({0x65, 0xF7, 0x39}, 7, 0, 0, false);
    one({0x67, 0xF7, 0x39}, 7, 0, 0, false);                                    // 16-bit addresses
    one({0xF0, 0xF7, 0x39}, 7, 0, 0, false);                                    // lock
    one({0xF3, 0xF7, 0xF9}, 7, 0, 0, false);
    one({0x90}, 7, 0, 0, false);
    printf("%u refused divisions in every form, %u of them overflows\n", forms, overflows);
}

int main(int argc, char** argv) {
    if (argc == 5 && !strcmp(argv[1], "scan")) {
        std::vector<uint8_t> code = read(argv[2]), bytes = read(argv[4]);
        std::vector<uint32_t> stack(bytes.size() / 4);
        memcpy(stack.data(), bytes.data(), stack.size() * 4);
        uint32_t base = static_cast<uint32_t>(strtoul(argv[3], nullptr, 16));
        const CodeRange range = {base, base + static_cast<uint32_t>(code.size()), code.data()};
        const uint32_t* at = stack.data();
        Frame frames[6];
        while (uint32_t count = find_calls(&at, stack.data() + stack.size(), &range, 1, frames, 6)) {
            printf("     1.000 [crash] likely");
            for (uint32_t i = 0; i < count; ++i) {
                printf(" %08x", frames[i].address);
                if (frames[i].target) printf(">%08x", frames[i].target);
            }
            printf("\r\n");
        }
        return 0;
    }
    text();
    lines();
    buffer();
    batches();
    std::string wrapped = wrap();
    if (argc == 3 && !strcmp(argv[1], "wrap")) {  // the file, for sym.py's test
        FILE* file = fopen(argv[2], "wb");
        fwrite(wrapped.data(), 1, wrapped.size(), file);
        fclose(file);
    }
    threads();
    box();
    old_logs();
    refusals();
    hangs();
    calls();
    divide();
    if (failures) return printf("%d failed\n", failures), 1;
    printf("text, lines, buffer, file, threads, black box, old logs, refusals, hangs, calls, divisions: OK\n");
    return 0;
}

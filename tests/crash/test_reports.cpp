// SPDX-License-Identifier: GPL-3.0-or-later
//
// The reports of S01 and S10 on the made-up console: the real log writer, watchdog and answer to the graphics chip's errors, from default.xbe.
//   test_reports <folder with default.xbe>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include "../console/xbox/machine.h"

namespace {

int problems = 0;
void check(bool good, const std::string& what) {
    if (!good) ++problems, printf("FAILED: %s\n", what.c_str());
}

const std::string kWatchdog = "gxb::hw::(anonymous namespace)::";
constexpr u32 kSetEvent = 145, kWait = 159, kWriteFile = 236;

struct Console : Machine {
    std::vector<u32> lights;                                    // what the system chip was told
    u32 writes = 0, writes_done = 0;                            // of the log's own thread
    bool leaving = false;

    explicit Console(const std::string& build) : Machine(build) {
        ticks = true;                                           // the kernel's own picture of each thread, for the report
        // XAPI's start code hasn't run, so it can't make threads. A handle is the thread's number + 1
        replace_simple("CreateThread@24", [this](Thread& t) {
            const u32 routine = arg(t, 2), given = arg(t, 3);
            start("from CreateThread", [routine, given](Script& s) { return s.call_back(routine, {given}); });
            return static_cast<u32>(threads.size());
        }, 6);
        replace_simple("SetThreadPriority@8", [this](Thread& t) {
            const int wanted = static_cast<int>(arg(t, 1));
            Thread& one = *threads[arg(t, 0) - 1];
            one.priority = one.base = wanted == 15 ? 15 : 8 + wanted;
            return 1;
        }, 2);
        replace_simple("CloseHandle@4", [](Thread&) { return 1; }, 1);
        observe("gxb::hw::say_threads()", [this](Thread&) { list_threads(); });
        import(152, 1, [this](Thread& t) {                      // KeSuspendThread
            for (auto& one : threads)
                if (one->object == arg(t, 0)) ++one->suspended;
            return 0;
        });
        import(50, 4, [this](Thread& t) { return lights.push_back(arg(t, 1) << 8 | arg(t, 3)), 0; });
    }

    void put(u32 at, const std::vector<u8>& bytes) { memcpy(memory + at, bytes.data(), bytes.size()); }
    static void word(std::vector<u8>& code, u32 v) {
        for (int i = 0; i < 4; ++i) code.push_back(static_cast<u8>(v >> i * 8));
    }
    static void call(std::vector<u8>& code, u32 to) { code.push_back(0xB8), word(code, to), code.push_back(0xFF), code.push_back(0xD0); }

    // The kernel's list of threads. xboxkrnl.h: KTHREAD.ApcState.Process and ThreadListEntry, KPROCESS.ThreadListHead
    void list_threads() {
        if (!process) process = take_virtual(4096);
        const u32 head = process + 8;
        u32 last = head;
        for (const auto& t : threads) {
            if (t->state == Thread::kDone) continue;
            store<u32>(t->object + 68, process);
            store<u32>(last, t->object + 260), store<u32>(t->object + 264, last);
            last = t->object + 260;
        }
        store<u32>(last, head), store<u32>(head + 4, last);
    }
    u32 process = 0;

    // A write takes a while on the CPU, with a lock held that every other write has to wait for: the kernel's file system.
    void slow_writes(u32 ns) {
        const u32 real = exported(kWriteFile), at = 0x3000000, lock = at + 0x800;
        commit(at, 4096);
        store<u32>(lock, 1), store<u32>(lock + 4, 1);           // an event for one at a time, free
        store<u32>(lock + 8, lock + 8), store<u32>(lock + 12, lock + 8);
        std::vector<u8> code = {0x6A, 0, 0x6A, 0, 0x6A, 0, 0x6A, 0, 0x68};
        word(code, lock);
        call(code, exported(kWait));                            // KeWaitForSingleObject(lock, 0, 0, 0, 0)
        for (int i = 0; i < 8; ++i) code.insert(code.end(), {0xFF, 0x74, 0x24, 0x20});  // push [esp+32], eight times
        call(code, real);
        code.push_back(0xB9), word(code, ns / instruction_ns / 2);
        begun = at + static_cast<u32>(code.size());
        code.insert(code.end(), {0x49, 0x75, 0xFD});            // dec ecx; jnz
        code.insert(code.end(), {0x6A, 0, 0x6A, 0, 0x68}), word(code, lock);
        ended = at + static_cast<u32>(code.size());
        call(code, exported(kSetEvent));
        code.insert(code.end(), {0x31, 0xC0, 0xC2, 0x20, 0});   // xor eax, eax; ret 32
        put(at, code);
        u32 places = 0;
        for (u32 slot = symbol("gxb_game_ctors_last") & ~3u; slot < 0x10000 + load<u32>(0x1010C); slot += 4)
            if (load<u32>(slot) == real) store<u32>(slot, at), ++places;
        if (places != 1) throw Fault(text("NtWriteFile is in %u places", places));
    }
    u32 begun = 0, ended = 0;

    std::string file(const std::string& name) const {
        for (const auto& [path, bytes] : files)
            if (path.size() >= name.size() && !path.compare(path.size() - name.size(), name.size(), name)) return {bytes.begin(), bytes.end()};
        return "";
    }
    void boot(Script& s) {
        s.call("gxb_log_open"), s.call("gxb_watchdog_start");
        store<u32>(symbol(kWatchdog + "frames"), 1);  // gxb_watchdog_frame() is part of who calls it
        s.sleep_ms(10);                                         // the watchdog's thread begins
    }
    // A build that starts the game has no thread for the log: there every line waits for the disk.
    void log_writer(Script& s) {
        if (has("gxb_log_start_writer")) s.call("gxb_log_start_writer");
    }
    void guarded(const std::string& name, std::function<u32(Script&)> body) {
        start(name, [this, name, body](Script& s) { return s.call("gxb_crash_guard", {function(body), 0, s.string(name)}); });
    }
};

bool has(const std::string& all, const std::string& part) { return all.find(part) != all.npos; }

// The game's thread spins and never lets go, as Direct3D does when it waits for a chip that is stuck. The log's thread was just writing.
void starved(const std::string& build) {
    Console m(build);
    bool writing = false;
    u32 spin = 0;
    m.guarded("main", [&](Script& s) {
        m.boot(s);
        m.slow_writes(3'000'000);
        s.call("gxb_log_start_writer");
        spin = m.take_virtual(4096);
        m.put(spin, {0xEB, 0xFE});
        m.observe_at(m.begun, [&](Thread&) { writing = true; });
        s.call("gxb_log", {s.string("the last line before it")});
        while (!writing) s.sleep_ms(1);
        return s.call(spin);
    });
    m.run([&] { return has(m.file("hang.log"), "[hang] end") || m.now > 20'000'000'000; });
    check(has(m.file("hang.log"), "[hang] no frame for 10 s"), "no report of a hang that began while the log was written");
    check(has(m.file("hang.log"), "\"main\", state 1") && has(m.file("hang.log"), text("running at %08x", spin)), "the report doesn't say where the thread spins");
    check(has(m.file("boot.log"), "[hang] end"), "the hang isn't in boot.log");
    check(m.lights.empty(), "the light on the front was changed, which modchips use");
    check(has(m.file("blackbox.txt"), "hung after"), "the black box says: " + m.file("blackbox.txt").substr(0, 60));
}

std::string box(const Console& m) { return m.file("blackbox.txt").substr(0, 90); }

// The first lines of the next start.
std::string next_start(const std::string& build, const Console& last) {
    Console m(build);
    for (const auto& [path, bytes] : last.files)
        if (path.find("blackbox") != path.npos) m.files[path] = bytes;
    bool done = false;
    m.guarded("main", [&](Script& s) { return m.boot(s), done = true, 0; });
    m.run([&] { return done; });
    return m.file("boot.log");
}

// A dozen starts on the same disk.
void old_logs(const std::string& build) {
    std::map<std::string, std::vector<u8>> disk;
    const std::string folder = "E:\\UDATA\\47580001\\";
    for (int number = 1; number <= 12; ++number) {
        Console m(build);
        m.files.insert(disk.begin(), disk.end());
        u32 error = 0;
        m.replace_simple("DeleteFileA@4", [&](Thread& t) { return static_cast<u32>(m.files.erase(m.string(Machine::arg(t, 0)))); }, 1);
        m.replace_simple("MoveFileA@8", [&](Thread& t) {
            const std::string from = m.string(Machine::arg(t, 0)), to = m.string(Machine::arg(t, 1));
            error = !m.files.count(from) ? 2 : m.files.count(to) ? 183 : 0;
            if (error) return 0;
            m.files[to] = m.files[from], m.files.erase(from);
            return 1;
        }, 2);
        m.replace_simple("GetLastError@0", [&](Thread&) { return error; });
        bool done = false;
        m.guarded("main", [&](Script& s) { return m.boot(s), s.call("gxb_log", {s.string(text("this is start %d.", number))}), done = true, 0; });
        m.run([&] { return done; });
        for (const auto& [path, bytes] : m.files)
            if (path.rfind(folder, 0) == 0) disk[path] = bytes;
        for (auto at = disk.begin(); at != disk.end();) at = m.files.count(at->first) ? std::next(at) : disk.erase(at);
        const char* const names[] = {"boot.log", "boot_prev.log", "boot_2.log", "boot_3.log", "boot_4.log", "boot_5.log", "boot_6.log", "boot_7.log", "boot_8.log"};
        for (int age = 0; age < 9; ++age) {
            const auto found = disk.find(folder + names[age]);
            check((found != disk.end()) == (age < number), text("start %d: %s", number, names[age]));
            if (found != disk.end()) check(has({found->second.begin(), found->second.end()}, text("this is start %d.", number - age)), text("start %d: %s is of another", number, names[age]));
        }
    }
}

// Both triggers down: the last that the program sees before a softmod resets the console.
void reset(const std::string& build) {
    Console m(build);
    int at = 0;
    m.guarded("main", [&](Script& s) {
        m.boot(s);
        s.sleep_ms(1500);
        ++at, s.sleep_ms(1);
        s.call("gxb_watchdog_triggers", {1});
        s.sleep_ms(20);
        ++at, s.sleep_ms(1);
        for (int i = 0; i < 30; ++i) s.call("gxb_watchdog_triggers", {1}), s.sleep_ms(50);
        ++at, s.sleep_ms(1);
        s.call("gxb_watchdog_triggers", {0});
        s.sleep_ms(1100);
        ++at;
        s.sleep_ms(1000);
        return 0;
    });
    const auto until = [&](int step) { m.run([&] { return at >= step; }); };
    until(1);
    check(has(box(m), "running after 1."), "after a second the box says: " + box(m));
    std::string log = next_start(build, m);
    check(has(log, "did not end normally") && has(log, "[box] running after 1."), "the start after the power went says: " + log);
    until(2);
    check(has(box(m), "running, L + R held, after 1.5"), "20 ms after L + R the box says: " + box(m));
    log = next_start(build, m);
    check(has(log, "a reset with L + R + Back + Black, unless somebody saw it freeze") && has(log, "[box] running, L + R held, after 1.5") &&
          !has(log, "did not end normally"), "the start after a reset says: " + log);
    until(3);
    check(has(box(m), "running, L + R held, after 2."), "a second later the box says: " + box(m));
    until(4);
    check(has(box(m), "running after "), "after they were let go the box says: " + box(m));
}

// The registers that Direct3D's deferred call looks at. Writing a 1 to a bit of an interrupt register clears it, as in the chip.
struct Chip : Io {
    explicit Chip(Machine& m) : m_(m) { m_.commit(kAt, 0x1000000), m_.set_io(this); }
    static constexpr u32 kAt = 0xFD000000, kDrawing = 0x400100, kWords = 0x2100;
    u32& reg(u32 offset) { return *reinterpret_cast<u32*>(m_.memory + kAt + offset); }
    u32 read(u32 at, int bytes) override {
        if (at - kAt == 0x100) return (reg(kDrawing) ? 1u << 12 : 0) | (reg(kWords) ? 1u << 8 : 0);
        u32 v = 0;
        memcpy(&v, m_.memory + at, static_cast<size_t>(bytes));
        return v;
    }
    void write(u32 at, u32 v, int bytes) override {
        const u32 offset = at - kAt;
        if (offset == kDrawing || offset == kWords) v = reg(offset) & ~v;
        if (offset == 0x400720 && v && more) --more, reg(kDrawing) = 0x100000;  // it takes the next word, and that is wrong again
        memcpy(m_.memory + at, &v, static_cast<size_t>(bytes));
    }
    u32 port_in(u32, int) override { return 0; }
    void port_out(u32, u32, int) override {}
    u64 cycles() override { return m_.now; }
    u32 more = 0;

  private:
    Machine& m_;
};

// Direct3D's own deferred call, from the library in default.xbe, with an error in the chip's registers.
struct Direct3D {
    Console& m;
    Chip chip;
    u32 miniport;
    explicit Direct3D(Console& console) : m(console), chip(console), miniport(console.take_virtual(4096)) {
        memset(m.memory + miniport, 0, 4096);
        m.store<u32>(miniport, Chip::kAt);
        m.store<u32>(miniport + 0xA4, 1), m.store<u32>(miniport + 0xB4, 0x1234);  // it is wanted; and the interrupts to switch on after it
        chip.reg(0x3214) = chip.reg(0x2400) = 0x10;             // nothing waits in the chip
        chip.reg(0x3220) = 1;
        // It may go on behind the int3 instead of returning, which the made-up CPU would call a damaged stack
        if (m.has("__wrap_DbgPrint")) m.observe("__wrap_DbgPrint", [](Thread& t) { t.cpu.frames.pop_back(); });
    }
    void deferred(Script& s, const std::string& what) {
        const int before = s.t.irql;
        s.t.irql = 2;
        s.call_back(m.symbol("__ZN3D3D9CMiniport3DpcEP5_KDPCPvS3_S3_@16"), {0, miniport, 0, 0});
        s.t.irql = before;
        check(!m.load<u32>(miniport + 0xA4) && chip.reg(0x140) == 0x1234, what + ": the library didn't come to its end");
    }
    void refuse(Script& s, u32 method, u32 data, u32 source = 2) {
        chip.reg(0x400108) = source, chip.reg(0x400704) = method, chip.reg(0x400708) = data, chip.reg(0x40014C) = 0x97;
        chip.reg(0x3244) = 0x03F01234;
        chip.reg(0x400720) = 1;
        chip.reg(Chip::kDrawing) = 0x100000;
        deferred(s, text("method %04x", method));
        check(!chip.reg(Chip::kDrawing) && chip.reg(0x400720) == 1, text("method %04x: the chip still waits", method));
    }
};

u32 count(const std::string& all, const std::string& part) {
    u32 n = 0;
    for (size_t at = all.find(part); at != all.npos; at = all.find(part, at + 1)) ++n;
    return n;
}

void refused(const std::string& build) {
    Console m(build);
    Direct3D d(m);
    int at = 0;
    m.guarded("main", [&](Script& s) {
        m.boot(s);
        m.log_writer(s);
        d.refuse(s, 0x1D94, 0xBAD);
        s.sleep_ms(200);
        ++at, s.sleep_ms(1);
        d.chip.more = 11;                                       // twelve in one go
        d.refuse(s, 0x1D94, 5);
        for (int i = 0; i < 2000; ++i) d.refuse(s, 0x1D94, static_cast<u32>(i));
        s.sleep_ms(3500);                                      // the watchdog looks every second, and the log's thread writes every two
        ++at, s.sleep_ms(1);
        for (u32 i = 0; i < 20; ++i) d.refuse(s, 0x200 + 4 * i, i, 0x10);
        s.sleep_ms(200);
        ++at;
        d.chip.reg(Chip::kDrawing) = 0x100000;                  // what the library lets pass without a word: a method nobody knows
        d.chip.reg(0x400108) = 0x40;
        d.deferred(s, "an unknown method");
        s.sleep_ms(1500);
        ++at;
        s.sleep_ms(1000);
        return 0;
    });
    const auto until = [&](int step) { m.run([&] { return at >= step; }); };
    until(1);
    const std::string line = "[chip] refused: class 97 method 1d94 data 00000bad, source 2, get 03f01234. Going on without it";
    check(has(m.file("boot.log"), line) && has(m.file("hang.log"), line), "the refused method isn't in the logs: " + m.file("boot.log"));
    until(2);
    check(count(m.file("boot.log"), "[chip] refused: ") == 1, "the same mistake is in the log again");
    check(has(m.file("boot.log"), "[chip] refused 2013 times by now"), "the log doesn't say that there were many: " + m.file("boot.log"));
    until(3);
    check(count(m.file("boot.log"), "[chip] refused: ") == 8 && count(m.file("boot.log"), "more kinds are only counted") == 1, "not eight kinds are in the log");
    until(4);
    check(count(m.file("boot.log"), "[chip] ") <= 12, text("%u lines about the chip", count(m.file("boot.log"), "[chip] ")));
    check(m.lights.empty() && has(box(m), "running after"), "the game doesn't go on");
}

// The graphics test's build stops at the first error of any kind, with the same report, and the text of its screen stays in memory.
void refused_in_test(const std::string& build) {
    Console m(build);
    Direct3D d(m);
    m.guarded("main", [&](Script& s) {
        m.boot(s);
        m.log_writer(s);
        d.refuse(s, 0x1B00, 0x40);
        check(!(d.chip.reg(0x3220) & 1), "the chip gets more words");
        for (;;) s.sleep_ms(1);
        return 0;
    });
    m.run([&] { return has(m.file("hang.log"), "[hang] end"); }, 8'000'000'000);
    const std::string log = m.file("hang.log"), screen = m.string(m.symbol("gxb_gpu_error"));
    check(has(log, "[chip] refused: class 97 method 1b00 data 00000040, source 2, get 03f01234. The chip gets no more words"), "hang.log says: " + log);
    check(has(log, "[hang] the graphics chip is stopped") && has(screen, "METHOD 1b00"), "the screen says: " + screen);
}

void no_command(const std::string& build) {
    Console m(build);
    Direct3D d(m);
    u32 loops = 0;
    m.guarded("main", [&](Script& s) {
        m.boot(s);
        m.log_writer(s);
        s.sleep_ms(100);
        d.chip.reg(0x3240) = 0x03F02000, d.chip.reg(0x3244) = 0x03F01230;
        d.chip.reg(0x3228) = 0x80000000, d.chip.reg(0x32A4) = 0x03F00000, d.chip.reg(0x32A8) = 0x3F800003;
        d.chip.reg(0x3220) = 0x1001;                            // it has stopped fetching
        d.chip.reg(Chip::kWords) = 0x1000;
        d.deferred(s, "no command");
        check(!(d.chip.reg(0x3220) & 1), "the chip gets more words");
        check(!d.chip.reg(Chip::kWords), "the chip's interrupt isn't answered");
        for (;; ++loops) s.sleep_ms(1);
        return 0;
    });
    m.run([&] { return has(m.file("hang.log"), "[hang] end"); }, 5'000'000'000);
    const std::string log = m.file("hang.log");
    check(has(log, "[chip] no command: word 3f800003 before get 03f01230, last jump from 03f00000, state 80000000. The chip gets no more words"),
          "the word isn't in hang.log: " + log);
    check(has(log, "[hang] the graphics chip is stopped") && has(log, "\"main\""), "no report of the stop: " + log);
    check(has(box(m), "graphics chip stopped after"), "the box says: " + box(m));
    check(m.lights.empty(), "the light on the front was changed, which modchips use");
    bool left = false;                                          // the quit buttons
    m.import(49, 1, [&](Thread& t) { return left = true, t.state = Thread::kWaiting, 0; });
    m.replace_simple("gxb_pad_after_crash", [](Thread&) { return 1; });
    m.store<u32>(m.symbol(kWatchdog + "buttons_held"), m.symbol("gxb_pad_after_crash"));
    m.run([&] { return left; }, 1'000'000'000);
}

}  // namespace

int main(int words_given, char** words) {
    if (words_given != 2) return 2;
    Machine::instruction_ns = 1000;                             // a slow one, so that ten seconds are soon over
    for (void (*const test)(const std::string&) : {starved, old_logs, reset, refused, refused_in_test, no_command}) {
        try {
            const bool graphics_test = Machine(words[1]).has("gxb_gpu_error");
            if (test == (graphics_test ? refused : refused_in_test)) continue;
            if (test == starved && !Machine(words[1]).has("gxb_log_start_writer")) continue;
            test(words[1]);
        } catch (const std::exception& error) {
            ++problems, printf("FAILED: %s\n", error.what());
        }
    }
    if (!problems) printf("reports on the made-up console: OK\n");
    fflush(stdout);
    _exit(problems != 0);                                       // scripts may still wait
}

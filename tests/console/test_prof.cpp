// SPDX-License-Identifier: GPL-3.0-or-later
//
// The profiler (O05) on the made-up console: the real src/hw/prof.cpp from a developer build looks at two threads whose time is known,
// because this file wrote what they do. run.py gives the file to tools/prof.py and compares.
// "early" is main too: what it does between the end of a sleep and the next tick, which the profiler sees too seldom.
//   test_prof <folder with default.xbe> <where to put prof.bin>
// Prints a line for each thing that took time: thread, address, 1 if it isn't in the program, ns.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unistd.h>

#include "xbox/machine.h"

namespace {

u32 word(std::vector<u8>& code, u32 v) {
    for (int i = 0; i < 4; ++i) code.push_back(static_cast<u8>(v >> i * 8));
    return v;
}

struct Load : Machine {
    using Machine::Machine;

    void put(u32 at, const std::vector<u8>& bytes) { memcpy(memory + at, bytes.data(), bytes.size()); }
    // Takes `ns` and returns. locked: with interrupts off
    void spin(u32 at, u32 ns, bool locked = false) {
        std::vector<u8> code = {0xB9};                          // mov ecx, n
        word(code, ns / instruction_ns / 2);
        if (locked) code.insert(code.begin(), 0xFA);            // cli
        code.insert(code.end(), {0x49, 0x75, 0xFD});            // dec ecx; jnz
        if (locked) code.push_back(0xFB);                       // sti
        code.push_back(0xC3);
        put(at, code);
    }
    void calls(u32 at, const std::vector<u32>& functions) {
        std::vector<u8> code;
        for (const u32 f : functions) code.push_back(0xB8), word(code, f), code.push_back(0xFF), code.push_back(0xD0);  // mov eax, f; call eax
        code.push_back(0xC3);
        put(at, code);
    }
    void guarded(const std::string& name, int priority, std::function<u32(Script&)> body) {
        start(name, [this, name, body](Script& s) { return s.call("gxb_crash_guard", {function(body), 0, s.string(name)}); }, priority);
    }
};

int run(const std::string& build, const std::string& out) {
    Machine::instruction_ns = 20;                               // a slow one, so that ten seconds are soon over
    Load m(build);
    m.ticks = true;
    m.files["prof.txt"] = {'1', ' ', '1', '0', '\n'};           // after a second, for ten
    m.replace_simple("gxb_log", [&m](Thread& t) { return m.say(m.format(Machine::arg(t, 0), t.cpu.r[ESP] + 8)), 0; });
    // XAPI's start code hasn't run, so it can't make threads. A handle is the thread's number + 1
    m.replace_simple("CreateThread@24", [&m](Thread& t) {
        const u32 routine = Machine::arg(t, 2), given = Machine::arg(t, 3);
        m.start("from CreateThread", [routine, given](Script& s) { return s.call_back(routine, {given}); });
        return static_cast<u32>(m.threads.size());
    }, 6);
    m.replace_simple("SetThreadPriority@8", [&m](Thread& t) {
        const int wanted = static_cast<int>(Machine::arg(t, 1));
        m.threads[Machine::arg(t, 0) - 1]->priority = wanted == 15 ? 15 : 8 + wanted;
        return 1;
    }, 2);
    m.replace_simple("CloseHandle@4", [](Thread&) { return 1; }, 1);

    // Bodies of the game's functions are written over: only their places and names matter
    const u32 often = m.symbol("MarioActor::movement()"), less = m.symbol("OceanRing::init(JMapInfoIter const&)"), rare = m.symbol("FireBar::init(JMapInfoIter const&)"),
              asks = m.symbol("FlashingCtrl::movement()"), all = m.symbol("MarioActor::updateRandomTexture(float)"), locked = m.symbol("PlantGroup::control()"),
              first = m.symbol("BezierRail::calcPos(JGeometry::TVec3<float>*, float) const"), mixes = m.symbol("MogucchiHill::init(JMapInfoIter const&)");
    const u32 outside = 0x3000000;                              // stands for the kernel
    m.commit(outside, 4096);
    m.spin(often, 142'000), m.spin(less, 59'000), m.spin(rare, 24'000), m.spin(outside, 12'000), m.spin(locked, 3'400'000, true), m.spin(mixes, 2'700'000);
    m.calls(asks, {outside}), m.calls(all, {often, less, rare, asks});

    bool done = false;
    u32 rounds = 0, holds = 0, mixed = 0;
    u64 led = 0;
    const u64 from = 1'500'000'000, to = 10'500'000'000;        // what is counted here lies inside of what is sampled
    const auto counts = [&] { return m.now >= from && m.now < to; };
    m.guarded("main", 8, [&](Script& s) {
        s.call("gxb_prof_start");
        while (!done) {
            // A sleep ends with a tick, and the samples come with ticks: what always does the same after it would always be met in the same
            // places. The game goes by the screen, which has another beat than the kernel's clock. So this starts somewhere else each time
            const u32 lead = 1'000 + holds * 137'000 % 1'000'000;
            m.spin(first, lead), led += counts() ? lead : 0, s.call(first);
            for (int i = 0; i < 20; ++i) rounds += counts(), s.call(all);
            if (++holds % 40 == 0) s.call(locked);
            s.sleep_ms(2);
        }
        return 0;
    });
    m.guarded("audio", 10, [&](Script& s) {
        while (!done) mixed += counts(), s.call(mixes), s.sleep_ms(20);
        return 0;
    });
    const u64 end = 13'000'000'000;                             // the writer has its last turn before
    m.after(end, [] {});                                        // or everybody has ended by then
    m.run([&] {
        for (const std::string& line : m.log) done |= line.rfind("[prof] done", 0) == 0;
        return done && m.now >= end;
    }, 2 * end);
    for (const std::string& line : m.log) printf("log %s\n", line.c_str());
    for (const auto& [name, bytes] : m.files) {
        if (name.size() < 9 || name.compare(name.size() - 9, 9, "\\prof.bin")) continue;
        std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    const auto expect = [](const char* thread, u32 at, bool kernel, u64 ns) { printf("time %s %08x %d %llu\n", thread, at, kernel, static_cast<unsigned long long>(ns)); };
    expect("main", often, false, u64{rounds} * 142'000), expect("main", less, false, u64{rounds} * 59'000), expect("main", rare, false, u64{rounds} * 24'000);
    expect("main", asks, true, u64{rounds} * 12'000), expect("early", first, false, led);
    expect("audio", mixes, false, u64{mixed} * 2'700'000);
    printf("locked %u\n", holds / 40);
    return 0;
}

}  // namespace

int main(int count, char** words) {
    if (count != 3) return 2;
    try {
        run(words[1], words[2]);
    } catch (const std::exception& error) {
        printf("FAILED: %s\n", error.what());
        fflush(stdout);
        _exit(1);
    }
    fflush(stdout);
    _exit(0);                                                   // scripts may still wait
}

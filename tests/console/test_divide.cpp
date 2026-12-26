// SPDX-License-Identifier: GPL-3.0-only
//
// Divisions by 0 on the made-up console (S09): the interpreter refuses them as the chip does, the kernel asks the handlers, and the one
// of src/hw/crash.cpp in the real default.xbe goes on as the Wii would, for the game's code and nobody else's.
//   test_divide <folder with default.xbe>
#include <cstdio>
#include <map>
#include <utility>

#include "../crash/divisions.h"
#include "xbox/machine.h"

namespace {

int problems = 0;
void check(bool good, const std::string& what) {
    if (good) return;
    if (++problems <= 20) printf("FAILED: %s\n", what.c_str());
}

struct Divider : Machine {
    u32 first, last, place, end;
    std::vector<std::string> crash_lines;

    explicit Divider(const std::string& build) : Machine(build) {
        first = symbol("gxb_game_ctors_first"), last = symbol("gxb_game_ctors_last");
        // Any of the game's code will do: it is written over
        place = (first + (last - first) / 2) & ~15u, end = place + 48;
        replace_simple("gxb_log", [this](Thread& t) {
            say(format(arg(t, 0), t.cpu.r[ESP] + 8));
            return 0;
        });
        replace_simple("gxb::hw::say(char const*, ...)", [this](Thread& t) {
            crash_lines.push_back(format(arg(t, 0), t.cpu.r[ESP] + 8));
            return 0;
        });
        import(50, 4, [](Thread&) { return 0; });  // the light at the front
        replace_simple("gxb::hw::log_copy(char const*)", [](Thread&) { return 0; });
        if (!has("gxb_crash_test")) return;
        // That build looks for the kernel's own answer to a stack overflow, with sidt and sgdt. It gets an empty table.
        for (u32 at = symbol("gxb_crash_guard"), to = at + 0x400; at < to; ++at) {
            u8* code = memory + at;
            if (code[0] == 0x0F && code[1] == 0x01 && code[2] == 0x4D && code[4] == 0x0F && code[5] == 0x01) {
                put(at, {0x66, 0xC7, 0x45, code[3], 0, 0, 0x90, 0x90});  // movw $0, (the table's length)
            }
        }
    }

    // As a thread of the game, inside of gxb_crash_guard. True when it ends, false when it is stopped by a crash report.
    bool in_guard(std::function<void(Script&)> body) {
        bool done = false, crashed = false;
        const u32 stop = symbol("gxb::hw::(anonymous namespace)::stand_still()");
        observe_at(stop, [&](Thread&) { crashed = true; });
        Thread& t = start("test", [&, body](Script& s) {
            const u32 inside = function([body](Script& in) { return body(in), 0; });
            s.call("gxb_crash_guard", {inside, 0, s.string("test")});
            done = true;
            return 0;
        });
        run([&] { return done || crashed; });
        if (!done) t.state = Thread::kDone;
        observe_at(stop, [](Thread&) {});
        return done;
    }
    void put(u32 at, const std::vector<u8>& bytes) { memcpy(memory + at, bytes.data(), bytes.size()); }
    u32 word(const std::string& name) { return load<u32>(symbol("gxb::hw::(anonymous namespace)::" + name)); }
};

// Every form, and that nothing else changes: other registers, memory above the stack, x87, SSE, the level and the interrupt flag.
void forms(const std::string& build) {
    Divider m(build);
    std::map<std::string, u32> how;
    u32 count = 0;
    std::vector<divisions::Case> cases;
    const divisions::Case* now = nullptr;
    Cpu before;
    u32 stack = 0;
    m.put(m.place, {0x90}), m.put(m.end, {0x90, 0xC3});  // before the traps that go over them
    m.observe_at(m.place, [&](Thread& t) {
        before = t.cpu;
        stack = t.cpu.r[ESP] - 1024;
        if (!now) return;
        for (int i = 0; i < 8; ++i) t.cpu.r[i] = now->r[i];
        t.cpu.interrupts = count % 3 != 0;
        t.irql = count % 5 == 0 ? 2 : 0;
        for (u32 i = 0; i < 8; ++i) {
            t.cpu.x[i].q[0] = 0x0123456789ABCDEFull * (i + count + 1), t.cpu.x[i].q[1] = ~t.cpu.x[i].q[0];
            t.cpu.st[i] = {i + 0.25 * count};
        }
        t.cpu.top = static_cast<int>(count % 8);
        before.top = t.cpu.top;
        memcpy(before.x, t.cpu.x, sizeof before.x);
        m.divide_code = count % 2 ? 0xC0000094 : 0xC0000095;
        if (now->memory) memcpy(m.memory + now->at, &now->value, now->bytes);
    });
    m.observe_at(m.end, [&](Thread& t) {
        if (!now) return;
        ++count;
        const std::string name = text("%u bytes, %s, %02x %02x %02x %02x", now->bytes, now->is_signed ? "idiv" : "div", now->code[0], now->code[1],
                                                       now->code.size() > 2 ? now->code[2] : 0, now->code.size() > 3 ? now->code[3] : 0);
        for (int i = 0; i < 8; ++i) check(t.cpu.r[i] == now->after[i], name + text(": register %d is %08x, not %08x", i, t.cpu.r[i], now->after[i]));
        const u32 i = count - 1;
        check(t.cpu.interrupts == (i % 3 != 0) && t.irql == (i % 5 == 0 ? 2 : 0), name + ": the interrupt level is another");
        check(!memcmp(t.cpu.x, before.x, sizeof before.x) && t.cpu.top == before.top, name + ": the SSE registers have changed");
        for (u32 k = 0; k < 8; ++k) check(t.cpu.st[k].d == k + 0.25 * i, name + ": the x87 registers have changed");
        t.cpu.interrupts = true, t.irql = 0;
        for (int k : {EBX, ESP, EBP, ESI, EDI}) t.cpu.r[k] = before.r[k];
        m.divide_code = 0xC0000094;
    });
    const bool done = m.in_guard([&](Script& s) {
        m.put(m.place + 1, std::vector<u8>(m.end - m.place - 1, 0x90));
        s.call(m.place);  // where will the stack be?
        for (divisions::Case& c : divisions::all(stack, 2, false)) {
            if (c.r[ESP] == stack) cases.push_back(std::move(c));  // not esp as the divisor: at 0 it is no stack for a handler
        }
        for (const divisions::Case& c : cases) {
            now = &c;
            std::vector<u8> code(m.end - m.place - 1, 0x90);
            memcpy(code.data(), c.code.data(), c.code.size());
            m.put(m.place + 1, code);
            s.call(m.place);
        }
    });
    check(done && count == cases.size() && count > 10000, text("%u of %zu divisions went on", count, cases.size()));
    check(m.word("divided") == count, "the count is wrong");
    check(m.word("divided_at") == m.place + 1, "the place is wrong");
    check(m.load<u32>(m.symbol("gxb::hw::(anonymous namespace)::divided_at") + 4) == 0, "one place is there twice");
    printf("%u refused divisions went on, in every form\n", count);
}

// The compiler's own code: a function of the game, and calls that return as always after a division below them.
void functions(const std::string& build) {
    Divider m(build);
    const bool done = m.in_guard([&](Script& s) {
        const u32 heap = s.room(0x100);
        memset(m.memory + heap, 0, 0x100);
        const u32 index = m.symbol("JKRUnitHeap::addressToIndex(void*)");
        check(s.call(index, {0}, heap) == ~0u, "a heap without units has an index for its start");     // 0 / 0, and 0 of 0 units
        check(s.call(index, {5}, heap) == ~0u, "a heap without units has an index");
        // outer: push ecx; call inner; pop ecx; add eax, ecx; ret. inner: xor edx, edx; div ecx; lea eax, [eax+edx]; ret
        m.put(m.place, {0x51, 0xE8, 4, 0, 0, 0, 0x59, 0x01, 0xC8, 0xC3, 0x31, 0xD2, 0xF7, 0xF1, 0x8D, 0x04, 0x10, 0xC3});
        // From the start with eax = 77 and ecx = 0: 0, the rest 77, and 0 again
        m.put(m.place + 32, {0xB8, 77, 0, 0, 0, 0x31, 0xC9, 0xEB, 0xD7});                              // mov eax, 77; xor ecx, ecx; jmp outer
        const u32 out = s.call(m.place + 32);
        check(out == 77, text("two calls deep: %u, not 77", out));
    });
    check(done, "the game's functions stopped");
    // More places than it keeps. The watchdog's part writes each down once
    const bool more = m.in_guard([&](Script& s) {
        for (u32 i = 0; i < 12; ++i) {
            m.put(m.place + i * 16, {0x31, 0xC9, 0x89, 0xC8, 0x99, 0xF7, 0xF9, 0xC3});  // xor ecx, ecx; mov eax, ecx; cltd; idiv ecx; ret
            for (int k = 0; k < 3; ++k) check(s.call(m.place + i * 16) == 0, "0 / 0 isn't 0");
        }
        s.call("gxb::hw::check_divisions()");
        s.call("gxb::hw::check_divisions()");
    });
    u32 said = 0;
    for (const std::string& line : m.log) said += line.rfind("[divide] ", 0) == 0;
    check(more && said == 8, text("%u places are in the log, not 8", said));
    check(m.word("divided") >= 38, "the count is wrong");
    if (!m.log.empty()) printf("%s\n", m.log.back().c_str());
}

// What has to stay a crash, with a report that names it
void crashes(const std::string& build) {
    struct Kind {
        const char* name;
        std::vector<u8> code;
        bool ours;
        u32 number;
    };
    const std::vector<Kind> kinds = {
        {"our own code", {0x31, 0xC9, 0x31, 0xD2, 0xF7, 0xF1, 0xC3}, true, 0xC0000094},
        {"a number of 64 bits", {0x31, 0xC9, 0x6A, 1, 0x5A, 0xF7, 0xF1, 0xC3}, false, 0xC0000094},
        {"a quotient of 64 bits", {0x6A, 1, 0x59, 0x6A, 1, 0x5A, 0xF7, 0xF1, 0xC3}, false, 0xC0000095},
        {"another exception", {0x31, 0xC9, 0x31, 0xD2, 0xF7, 0xF1, 0xC3}, false, 0xC0000005},
        {"another segment", {0x6A, 16, 0x59, 0x31, 0xD2, 0x64, 0xF7, 0x31, 0xC3}, false, 0xC0000094},
    };
    for (const Kind& kind : kinds) {
        Divider m(build);
        m.divide_code = kind.number;
        const u32 at = kind.ours ? m.symbol("gxb_boot_check") : m.place;
        m.put(at, kind.code);
        const bool done = m.in_guard([&](Script& s) {
            s.call(at);
        });
        std::string head;
        for (const std::string& line : m.crash_lines) {
            if (line.rfind("[crash] ", 0) == 0 && head.empty()) head = line;
        }
        check(!done, std::string(kind.name) + " went on");
        check(head.find(text("(%08x) at %08x", kind.number, m.load<u32>(m.symbol("gxb::hw::(anonymous namespace)::record") + 4))) != head.npos ||
              kind.number == 0xC0000005, std::string(kind.name) + ": the report says '" + head + "'");
        const u32 where = m.load<u32>(m.symbol("gxb::hw::(anonymous namespace)::record") + 4);
        check(where > at && where < at + 16, std::string(kind.name) + ": the report has another place");
        printf("%s: %s\n", kind.name, head.c_str());
    }
}

// The crash test's page for a real console (docs/first-boot.md), where the build has it: tools/build.py --crash-test
void page(const std::string& build) {
    Divider m(build);
    if (!m.has("gxb_crash_test")) return;
    check(m.in_guard([&](Script& s) { s.call("gxb_crash_test", {11}); }), "the crash test's divisions stopped it");
    u32 right = 0;
    for (const std::string& line : m.log) {
        if (line.rfind("divide test", 0) != 0) continue;
        printf("%s\n", line.c_str());
        right += line.find("numbers right, x87 and SSE kept") != line.npos;
    }
    check(right == 3, "the crash test's divisions went wrong");
}

// Without a handler it is what it was: the end of the run
void nobody(const std::string& build) {
    Divider m(build);
    m.put(m.place, {0x31, 0xC9, 0x31, 0xD2, 0xF7, 0xF1, 0xC3});
    std::string said;
    try {
        bool done = false;
        m.start("alone", [&](Script& s) { return s.call(m.place), done = true, 0; });
        m.run([&] { return done; });
    } catch (const Stopped& stopped) {
        said = stopped.what();
    }
    check(said.rfind(text("division by zero at %08x", m.place + 4), 0) == 0, "without a handler: '" + said + "'");
}

}  // namespace

int main(int count, char** words) {
    if (count != 2) return 2;
    try {
        forms(words[1]);
        functions(words[1]);
        crashes(words[1]);
        nobody(words[1]);
        page(words[1]);
    } catch (const std::exception& error) {
        printf("FAILED: %s\n", error.what());
        return 1;
    }
    return problems != 0;
}

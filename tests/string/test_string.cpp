// SPDX-License-Identifier: GPL-3.0-or-later
//
// memcpy, memmove, memset and memcmp as they are in default.xbe (O12), run by the interpreter of the made-up console.
//   test_string <folder with default.xbe>
// Each call works on blocks at the very edge of memory that is there, so one byte read or written beyond stops the test.
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <unistd.h>
#include <vector>

#include "../console/xbox/machine.h"

namespace {

constexpr u32 kSpace = 0x10000, kFirst = 0x3000000, kSecond = kFirst + 3 * kSpace, kStack = kSecond + 3 * kSpace;  // with nothing between them
constexpr u32 kReturn = 0x12345678;

char what[160];
[[noreturn]] void fail(const char* why) {
    printf("FAILED: %s: %s\n", what, why);
    fflush(stdout);
    _exit(1);
}

struct Caller : Machine {
    using Machine::Machine;
    Cpu cpu;
    u64 steps = 0;

    void prepare() {
        for (const u32 at : {kFirst, kSecond, kStack}) commit(at, kSpace);
        cpu.memory = memory;
        for (int i = 0; i < 8; ++i) cpu.x[i].q[0] = cpu.x[i].q[1] = 0x1111111111111111u * static_cast<u32>(i), cpu.st[i].d = i + 0.5;
    }
    u32 call(u32 function, u32 a, u32 b, u32 c) {
        const Cpu before = cpu;
        for (int i = 0; i < 8; ++i) cpu.r[i] = 0xABCD0000u + static_cast<u32>(i);
        cpu.r[ESP] = kStack + kSpace - 64;
        cpu.push(c), cpu.push(b), cpu.push(a), cpu.push(kReturn);
        cpu.called(function);
        cpu.ip = function;
        for (steps = 0; cpu.ip != kReturn; ++steps) {
            if (steps > 100000) fail("it doesn't end");
            cpu.step();
        }
        for (const int i : {EBX, EBP, ESI, EDI}) {
            if (cpu.r[i] != 0xABCD0000u + static_cast<u32>(i)) fail("a register that belongs to the caller has changed");
        }
        if (cpu.r[ESP] != kStack + kSpace - 64 - 12) fail("the stack is off");
        if (cpu.df) fail("the direction flag is set");
        if (memcmp(cpu.x, before.x, sizeof cpu.x) || cpu.top != before.top || cpu.mxcsr != before.mxcsr || cpu.fcw != before.fcw) fail("SSE's or the FPU's registers have changed");
        for (int i = 0; i < 8; ++i) {
            if (cpu.st[i].d != before.st[i].d) fail("SSE's or the FPU's registers have changed");
        }
        return cpu.r[EAX];
    }
};

std::vector<u32> lengths() {
    std::vector<u32> all;
    for (u32 n = 0; n <= 80; ++n) all.push_back(n);
    for (const u32 around : {128u, 256u, 4096u}) {
        for (u32 n = around - 5; n <= around + 5; ++n) all.push_back(n);
    }
    return all;
}

}  // namespace

int main(int count, char** words) {
    if (count != 2) return 2;
    Caller m(words[1]);
    m.prepare();
    // A page that isn't there: which call it was
    signal(SIGSEGV, [](int) { fail("memory outside of the block"); });
    signal(SIGBUS, [](int) { fail("memory outside of the block"); });
    const u32 copy = m.symbol("memcpy"), move = m.symbol("memmove"), set = m.symbol("memset"), compare = m.symbol("memcmp");
    std::mt19937 dice(12);
    u32 calls = 0;
    std::vector<u8> wanted(kSpace);
    u8* const first = m.memory + kFirst;
    u8* const second = m.memory + kSecond;
    for (u32 i = 0; i < kSpace; ++i) second[i] = static_cast<u8>(dice());

    // Both blocks at the end of their memory, or at its start, in every alignment against each other
    for (const u32 n : lengths()) {
        for (u32 to = 0; to < 8; ++to) {
            for (u32 from = 0; from < 8; ++from) {
                for (const bool at_end : {true, false}) {
                    const u32 d = at_end ? kSpace - n - to : to, s = at_end ? kSpace - n - from : from;
                    for (const u32 function : {copy, move}) {
                        snprintf(what, sizeof what, "%s of %u bytes, %u and %u from the %s", function == copy ? "memcpy" : "memmove", n, to, from, at_end ? "end" : "start");
                        const u32 near_start = d > 16 ? d - 16 : 0, near_end = std::min(d + n + 16, kSpace);
                        memset(first + near_start, 0xEE, near_end - near_start);
                        if (m.call(function, kFirst + d, kSecond + s, n) != kFirst + d) fail("another result");
                        if (memcmp(first + d, second + s, n)) fail("another copy");
                        for (u32 i = near_start; i < near_end; ++i) {
                            if ((i < d || i >= d + n) && first[i] != 0xEE) fail("a byte beside it has changed");
                        }
                        ++calls;
                    }
                    if (from) continue;
                    snprintf(what, sizeof what, "memset of %u bytes, %u from the %s", n, to, at_end ? "end" : "start");
                    const u32 near_start = d > 16 ? d - 16 : 0, near_end = std::min(d + n + 16, kSpace), value = dice();
                    memset(first + near_start, static_cast<u8>(~value), near_end - near_start);
                    if (m.call(set, kFirst + d, value, n) != kFirst + d) fail("another result");
                    for (u32 i = near_start; i < near_end; ++i) {
                        if (first[i] != static_cast<u8>(i >= d && i < d + n ? value : ~value)) fail("a wrong byte");
                    }
                    ++calls;
                }
            }
        }
    }

    // Blocks that overlap, both ways
    for (const u32 n : lengths()) {
        for (int apart = -40; apart <= 40; ++apart) {
            for (const u32 function : {copy, move}) {
                const u32 s = 1000 + dice() % 4, d = s + static_cast<u32>(apart);
                snprintf(what, sizeof what, "%s of %u bytes to a place %d further", function == copy ? "memcpy" : "memmove", n, apart);
                for (u32 i = 0; i < n + 200; ++i) first[900 + i] = wanted[900 + i] = static_cast<u8>(dice());
                memmove(wanted.data() + d, wanted.data() + s, n);
                m.call(function, kFirst + d, kFirst + s, n);
                if (memcmp(first + 900, wanted.data() + 900, n + 200)) fail("another copy");
                ++calls;
            }
        }
    }

    // Equal blocks, and one byte that differs at every place; the result is the difference, and what comes after it doesn't count
    for (const u32 n : lengths()) {
        for (int turn = 0; turn < (n < 100 ? 24 : 6); ++turn) {
            const bool at_end = turn & 1;
            const u32 a = at_end ? kSpace - n - dice() % 8 : dice() % 8, b = at_end ? kSpace - n - dice() % 8 : dice() % 8;
            memcpy(first + a, second + b, n);
            snprintf(what, sizeof what, "memcmp of %u bytes at %u and %u", n, a, b);
            if (m.call(compare, kFirst + a, kSecond + b, n)) fail("equal blocks differ");
            ++calls;
            for (u32 i = 0; i < n; i += n < 100 ? 1 : 1 + dice() % 97) {
                const u8 was = first[a + i], other = static_cast<u8>(was + 1 + dice() % 255);
                first[a + i] = other;
                std::vector<u8> rest(first + a + i + 1, first + a + n);
                for (u32 k = i + 1; k < std::min(n, i + 6); ++k) first[a + k] = static_cast<u8>(dice());
                const int result = static_cast<int>(m.call(compare, kFirst + a, kSecond + b, n));
                if (result != other - was) fail("another difference");
                first[a + i] = was;
                if (!rest.empty()) memcpy(first + a + i + 1, rest.data(), rest.size());
                ++calls;
            }
        }
    }
    printf("%u calls, all right\ninstructions for 16, 64, 256 and 4096 bytes (a rep, however long, is one):", calls);
    for (const auto& [name, function] : {std::pair("memcpy", copy), std::pair("memset", set), std::pair("memcmp", compare)}) {
        printf("  %s", name);
        for (const u32 n : {16u, 64u, 256u, 4096u}) {
            memcpy(first, second, n);
            m.call(function, kFirst, function == set ? 0 : kSecond, n);
            printf(" %llu", static_cast<unsigned long long>(m.steps));
        }
    }
    printf("\n");
    fflush(stdout);
    _exit(0);
}

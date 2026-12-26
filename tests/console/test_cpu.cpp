// SPDX-License-Identifier: GPL-3.0-or-later
//
// The interpreter's second stack (cpu.h): does it see a callback with the wrong calling convention, and only that?
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "xbox/cpu.h"

namespace {

constexpr u32 kCaller = 0x1000, kCallback = 0x2000, kStack = 0x8000, kEnd = 0xFE000000;

// Runs a caller that hands one argument to a callback. Returns what the interpreter said, or nothing.
std::string run(std::vector<u8> caller, std::vector<u8> callback) {
    std::vector<u8> memory(0x10000);
    std::copy(caller.begin(), caller.end(), memory.begin() + kCaller);
    std::copy(callback.begin(), callback.end(), memory.begin() + kCallback);
    Cpu cpu;
    cpu.memory = memory.data();
    cpu.r[ESP] = kStack;
    cpu.r[EAX] = kCallback;
    cpu.push(kEnd);
    cpu.ip = kCaller;
    try {
        for (int i = 0; i < 100 && cpu.ip != kEnd; ++i) cpu.step();
    } catch (const Fault& fault) {
        return fault.what();
    }
    return cpu.ip == kEnd && cpu.r[ESP] == kStack ? "" : "it went somewhere else";
}

int problems = 0;
void check(const char* what, bool good, const std::string& said) {
    if (!good) printf("FAILED: %s: '%s'\n", what, said.c_str()), ++problems;
}

}  // namespace

int main() {
    // outer: call inner; ret. inner, 16 bytes on: push 7; call *eax; (add esp, 4;) ret
    const std::vector<u8> takes = {0xE8, 11, 0, 0, 0, 0xC3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x6A, 7, 0xFF, 0xD0, 0xC3};
    const std::vector<u8> leaves = {0xE8, 11, 0, 0, 0, 0xC3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x6A, 7, 0xFF, 0xD0, 0x83, 0xC4, 4, 0xC3};
    const std::vector<u8> standard = {0xC2, 4, 0}, c = {0xC3};
    std::string said = run(takes, standard);
    check("stdcall, as the caller has it", said.empty(), said);
    said = run(leaves, c);
    check("cdecl, as the caller has it", said.empty(), said);
    said = run(takes, c);
    check("cdecl for a caller of stdcall", said.find("-4 bytes") != said.npos && said.find("pointer: 00002000") != said.npos, said);

    // What the C library and Windows' functions use beside the compiler's own: lock cmpxchg and xadd in 8, 16 and 32 bits, cmpxchg8b.
    // EAX is what is compared with, ECX what is written, and the word is at 0x3000.
    const auto word = [&](std::vector<u8> code, u32 have, u32 a, u32 b, u32 want, u32 want_a, u32 want_c, bool same) {
        std::vector<u8> memory(0x10000);
        std::copy(code.begin(), code.end(), memory.begin() + kCaller);
        memcpy(memory.data() + 0x3000, &have, 4);
        Cpu cpu;
        cpu.memory = memory.data();
        cpu.r[EAX] = a, cpu.r[ECX] = b, cpu.r[EDX] = 0, cpu.r[EBX] = b, cpu.r[ESI] = 0x3000, cpu.ip = kCaller;
        cpu.step();
        u32 now;
        memcpy(&now, memory.data() + 0x3000, 4);
        const bool good = now == want && cpu.r[EAX] == want_a && cpu.r[ECX] == want_c && (cpu.zr == 0) == same && cpu.ip == kCaller + code.size();
        check("a locked instruction", good, text("%02x %02x %02x %02x: %08x, eax %08x, ecx %08x", code[0], code[1], code[2], code[3], now, cpu.r[EAX], cpu.r[ECX]));
    };
    word({0xF0, 0x0F, 0xB0, 0x0E}, 0x11223344, 0xAAAAAA44, 0xBBBBBB55, 0x11223355, 0xAAAAAA44, 0xBBBBBB55, true);
    word({0xF0, 0x0F, 0xB0, 0x0E}, 0x11223344, 0xAAAAAA00, 0xBBBBBB55, 0x11223344, 0xAAAAAA44, 0xBBBBBB55, false);
    word({0x66, 0xF0, 0x0F, 0xB1, 0x0E}, 0x11223344, 0xAAAA3344, 0xBBBB5566, 0x11225566, 0xAAAA3344, 0xBBBB5566, true);
    word({0x66, 0xF0, 0x0F, 0xB1, 0x0E}, 0x11223344, 0xAAAA0000, 0xBBBB5566, 0x11223344, 0xAAAA3344, 0xBBBB5566, false);
    word({0xF0, 0x0F, 0xB1, 0x0E}, 0x11223344, 0x11223344, 0xBBBB5566, 0xBBBB5566, 0x11223344, 0xBBBB5566, true);
    word({0xF0, 0x0F, 0xC0, 0x0E}, 0x112233FF, 0, 0xBBBB5501, 0x11223300, 0, 0xBBBB55FF, true);
    word({0x66, 0xF0, 0x0F, 0xC1, 0x0E}, 0x11223344, 0, 0xBBBB0001, 0x11223345, 0, 0xBBBB3344, false);
    word({0xF0, 0x0F, 0xC1, 0x0E}, 0x11223344, 0, 1, 0x11223345, 0, 0x11223344, false);
    word({0xF0, 0x0F, 0xC7, 0x0E}, 0x11223344, 0x11223344, 0x55667788, 0x55667788, 0x11223344, 0x55667788, true);
    word({0xF0, 0x0F, 0xC7, 0x0E}, 0x11223344, 1, 0x55667788, 0x11223344, 0x11223344, 0x55667788, false);
    said = run(leaves, standard);
    check("stdcall for a caller of cdecl", said.find("4 bytes") != said.npos && said.find("pointer: 00002000") != said.npos, said);
    // mov dword [esp], 5; ret
    said = run(takes, {0xC7, 0x04, 0x24, 5, 0, 0, 0, 0xC3});
    check("a return address that was written over", said.find("written over") != said.npos, said);

    // MMX: saturation, a switch between two instructions, and the x87 before emms
    std::vector<u8> memory(0x10000);
    const auto go = [&](Cpu& cpu, const std::vector<u8>& code) -> std::string {
        std::copy(code.begin(), code.end(), memory.begin() + kCaller);
        cpu.memory = memory.data(), cpu.r[EBX] = 0x4000, cpu.ip = kCaller;
        try {
            while (cpu.ip < kCaller + code.size()) cpu.step();
        } catch (const Fault& fault) {
            return fault.what();
        }
        return "";
    };
    const float in[4] = {-3.5f, 254.5f, 70000.0f, 12.6f};
    std::copy_n(reinterpret_cast<const u8*>(in), 16, memory.begin() + 0x4000);
    Cpu one, two;
    // cvtps2pi mm0, [ebx]; cvtps2pi mm1, [ebx + 8]; fxsave [ebx + 0x100]
    said = go(one, {0x0F, 0x2D, 0x03, 0x0F, 0x2D, 0x4B, 8, 0x0F, 0xAE, 0x83, 0, 1, 0, 0});
    // fxrstor [ebx + 0x100]; packssdw mm0, mm1; packuswb mm0, mm0; movd eax, mm0; movq [ebx + 0x20], mm0; emms; fldz
    if (said.empty()) said = go(two, {0x0F, 0xAE, 0x8B, 0, 1, 0, 0, 0x0F, 0x6B, 0xC1, 0x0F, 0x67, 0xC0, 0x0F, 0x7E, 0xC0, 0x0F, 0x7F, 0x43, 0x20, 0x0F, 0x77, 0xD9, 0xEE});
    check("MMX over a switch", said.empty() && two.r[EAX] == 0x0DFFFE00 && two.load<u32>(0x4024) == 0x0DFFFE00, said);
    said = go(two, {0x0F, 0x6E, 0xC0, 0xD9, 0xEE});
    check("the x87 without emms", said.find("emms is missing") != said.npos, said);
    // What is still in the cache
    Cache cache(1 << 16);
    const auto there = [&cache](std::initializer_list<u32> lines) {
        for (u32 at = 0; at < 1 << 16; at += Cache::kLine) {
            if ((cache.find(at, 4) != 0) != (std::find(lines.begin(), lines.end(), at) != lines.end())) return false;
        }
        return true;
    };
    cache.wrote(0x80000000, 4, 1), cache.wrote(0x8000003E, 4, 0);
    check("lines in the cache", there({0, 0x20, 0x40}) && cache.find(0x10, 0x100) == 1 && !cache.find(0x60, 0x100) && !cache.find(0, 0), "");
    cache.replaced(0x80000020, 0x20);
    check("what the disk writes over isn't", there({0, 0x40}), "");
    cache.write_back(), cache.wrote(0x80000020, 1, 2);
    check("wbinvd", there({0x20}), "");
    cache.combined[1] = true;
    cache.wrote(0x80001000, 64, 3), cache.wrote(0xF0000000, 64, 3), cache.wrote(0x7FFFFFFC, 4, 3);
    check("only what goes through the cache", there({0x20}), "");
    return problems != 0;
}

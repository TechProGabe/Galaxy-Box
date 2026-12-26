// SPDX-License-Identifier: GPL-3.0-or-later
//
// The interpreter's second stack (cpu.h): does it see a callback with the wrong calling convention, and only that?
#include <algorithm>
#include <cstdio>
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
    said = run(leaves, standard);
    check("stdcall for a caller of cdecl", said.find("4 bytes") != said.npos && said.find("pointer: 00002000") != said.npos, said);
    // mov dword [esp], 5; ret
    said = run(takes, {0xC7, 0x04, 0x24, 5, 0, 0, 0, 0xC3});
    check("a return address that was written over", said.find("written over") != said.npos, said);
    return problems != 0;
}

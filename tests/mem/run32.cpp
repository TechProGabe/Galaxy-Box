// SPDX-License-Identifier: GPL-3.0-only
//
// Runs a 32-bit Linux program (heaps_test) on a computer that can't: its own code goes through the interpreter of the made-up console
// (tests/console/xbox/cpu.h), and the few functions of the C library that it calls are the ones below. Any other stops with its name.
//
//     run32 <program> [arguments]
//
// Not here: threads, files, signals, and the C library's own allocator. Memory that nobody asked for stops the program, as on Linux.
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

#include "../console/xbox/cpu.h"

namespace {

constexpr u32 kNatives = 0xF0000000, kReturn = 0xF1000000;                      // no memory there: the loop below sees these addresses first
constexpr u32 kStackLow = 0x70000000, kStackHigh = 0x70100000;
constexpr u32 kBlocks = 0x10000000, kBlocksEnd = 0x18000000;                    // posix_memalign: never used twice, so a late reader finds 0xDD

u8* memory;
Cpu cpu;
std::vector<std::string> natives;
u32 next_block = kBlocks;
std::unordered_map<u32, u32> blocks;

[[noreturn]] void stop(const std::string& why) {
    fflush(stdout);
    fprintf(stderr, "FAILED: run32: %s\n", why.c_str());
    _exit(2);
}

void open_pages(u32 at, u32 bytes, int how) {
    const u64 page = static_cast<u64>(getpagesize()), low = at / page * page, high = (at + u64{bytes} + page - 1) / page * page;
    if (mprotect(memory + low, high - low, how)) stop(text("no memory at %08x", at));
}

u32 arg(int i) { return cpu.load<u32>(cpu.r[ESP] + 4 + 4 * static_cast<u32>(i)); }
const char* chars(u32 at) { return reinterpret_cast<const char*>(memory + at); }

std::string format(u32 at, u32 args) {
    std::string out;
    const auto next = [&] { return args += 4, cpu.load<u32>(args - 4); };
    for (; memory[at]; ++at) {
        if (memory[at] != '%') {
            out += static_cast<char>(memory[at]);
            continue;
        }
        std::string spec = "%";
        for (++at; memory[at] && strchr("-+ #0123456789.l", memory[at]); ++at) {
            if (memory[at] != 'l') spec += static_cast<char>(memory[at]);
            else if (memory[at + 1] == 'l') stop("a 64-bit number in a format");
        }
        const char kind = static_cast<char>(memory[at]);
        if (kind == '%') {
            out += '%';
            continue;
        }
        spec += kind;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#pragma GCC diagnostic ignored "-Wformat-security"
        char piece[1024];
        if (kind && strchr("diuxXc", kind)) snprintf(piece, sizeof piece, spec.c_str(), next());
        else if (kind == 's') snprintf(piece, sizeof piece, spec.c_str(), chars(next()));
        else if (kind == 'p') snprintf(piece, sizeof piece, "0x%x", next());
        else stop(text("a format with %%%c", kind));
#pragma GCC diagnostic pop
        out += piece;
    }
    return out;
}

u32 print_to(u32 to, u32 room, const std::string& said) {
    if (room) {
        const u32 n = std::min<u32>(room - 1, static_cast<u32>(said.size()));
        memcpy(memory + to, said.data(), n);
        memory[to + n] = 0;
    }
    return static_cast<u32>(said.size());
}

void run(u32 at, std::vector<u32> args);

u32 call(const std::string& name) {
    if (name == "snprintf") return print_to(arg(0), arg(1), format(arg(2), cpu.r[ESP] + 16));
    if (name == "vsnprintf") return print_to(arg(0), arg(1), format(arg(2), arg(3)));
    if (name == "puts") return puts(chars(arg(0))) < 0 ? ~0u : 1;
    if (name == "fflush") return static_cast<u32>(fflush(stdout));
    if (name == "strcmp") return static_cast<u32>(strcmp(chars(arg(0)), chars(arg(1))));
    if (name == "memset") return memset(memory + arg(0), static_cast<int>(arg(1)), arg(2)), arg(0);
    if (name == "pthread_mutex_lock" || name == "pthread_mutex_unlock") return 0;  // there is one thread
    if (name == "_exit") {
        fflush(stdout);
        _exit(static_cast<int>(arg(0)));
    }
    if (name == "mmap") {  // the two arenas, at addresses of our choice
        if (!arg(0) || (arg(0) & 4095)) stop("mmap without an address");
        open_pages(arg(0), arg(1), PROT_READ | PROT_WRITE);
        memset(memory + arg(0), 0, arg(1));
        return arg(0);
    }
    if (name == "munmap") return open_pages(arg(0), arg(1), PROT_NONE), 0;
    if (name == "posix_memalign") {
        const u32 at = (next_block + arg(1) - 1) / arg(1) * arg(1), bytes = arg(2);
        if (at + u64{bytes} > kBlocksEnd) return 12;  // ENOMEM
        next_block = at + bytes + 16;
        blocks[at] = bytes;
        return cpu.store<u32>(arg(0), at), 0;
    }
    if (name == "free") {
        const auto block = blocks.find(arg(0));
        if (!arg(0)) return 0;
        if (block == blocks.end()) stop(text("free(%08x), which isn't a block", arg(0)));
        memset(memory + block->first, 0xDD, block->second);
        blocks.erase(block);
        return 0;
    }
    stop("the program calls " + name + ", which isn't here");
}

// Calls a function of the program, and comes back when it returns.
void run(u32 at, std::vector<u32> args) {
    const u32 sp = cpu.r[ESP];
    cpu.r[ESP] = ((sp - 4 * static_cast<u32>(args.size())) & ~15u);
    for (size_t i = 0; i < args.size(); ++i) cpu.store<u32>(cpu.r[ESP] + 4 * static_cast<u32>(i), args[i]);
    cpu.push(kReturn);
    cpu.called(at);
    for (cpu.ip = at; cpu.ip != kReturn;) {
        if (cpu.ip >> 24 != kNatives >> 24) {
            cpu.step();
            continue;
        }
        const u32 result = call(natives.at((cpu.ip - kNatives) / 16));
        cpu.r[EAX] = result;
        cpu.ip = cpu.pop();
        cpu.returned();
    }
    cpu.r[ESP] = sp;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) stop("which program?");
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<u8> file((std::istreambuf_iterator<char>(in)), {});
    const auto word = [&](u32 at) { u32 v; return memcpy(&v, &file.at(at + 3) - 3, 4), v; };
    const auto half = [&](u32 at) { return word(at) & 0xFFFF; };
    if (file.size() < 64 || word(0) != 0x464C457F || file[4] != 1 || half(18) != 3) stop("not a 32-bit x86 program for Linux");

    void* const all = mmap(nullptr, (1ull << 32) + (1 << 16), PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (all == MAP_FAILED) stop("no room for 4 GB of addresses");
    memory = cpu.memory = static_cast<u8*>(all);
    open_pages(kStackLow, kStackHigh - kStackLow, PROT_READ | PROT_WRITE);
    open_pages(kBlocks, kBlocksEnd - kBlocks, PROT_READ | PROT_WRITE);

    u32 dynamic = 0;
    for (u32 i = 0, header = word(28); i < half(44); ++i, header += half(42)) {
        const u32 kind = word(header), from = word(header + 4), at = word(header + 8), bytes = word(header + 16);
        if (kind == 2) dynamic = at;
        if (kind != 1) continue;
        open_pages(at, word(header + 20), PROT_READ | PROT_WRITE);
        if (from + u64{bytes} > file.size()) stop("the file is cut off");
        std::copy_n(file.begin() + from, bytes, memory + at);
    }
    std::unordered_map<u32, u32> table;
    for (; dynamic && cpu.load<u32>(dynamic); dynamic += 8) table[cpu.load<u32>(dynamic)] = cpu.load<u32>(dynamic + 4);
    const auto link = [&](u32 from, u32 bytes) {
        for (u32 at = from; at < from + bytes; at += 8) {
            const u32 where = cpu.load<u32>(at), info = cpu.load<u32>(at + 4), symbol = table[6] + 16 * (info >> 8);
            if ((info & 255) != 6 && (info & 255) != 7) stop(text("a relocation of kind %u", info & 255));
            const bool weak = memory[symbol + 12] >> 4 == 2;
            cpu.store<u32>(where, weak ? 0 : kNatives + 16 * static_cast<u32>(natives.size()));
            if (!weak) natives.push_back(chars(table[5] + cpu.load<u32>(symbol)));
        }
    };
    link(table[17], table[18]);  // DT_REL, DT_JMPREL
    link(table[23], table[2]);

    cpu.r[ESP] = kStackHigh - 256;
    std::vector<u32> words;
    for (int i = 1; i < argc; ++i) {
        const u32 bytes = static_cast<u32>(strlen(argv[i])) + 1;
        cpu.r[ESP] -= bytes;
        memcpy(memory + cpu.r[ESP], argv[i], bytes);
        words.push_back(cpu.r[ESP]);
    }
    words.push_back(0);
    cpu.r[ESP] &= ~15u;
    for (size_t i = words.size(); i-- > 0;) cpu.push(words[i]);
    const u32 list = cpu.r[ESP];

    // As the C library starts a program: the objects made before main, then main, whose address _start hands over
    try {
        for (u32 i = 0; i < table[27]; i += 4) run(cpu.load<u32>(table[25] + i), {});
        const auto start = std::find(natives.begin(), natives.end(), "__libc_start_main");
        if (start == natives.end()) stop("the program doesn't start as others do");
        const u32 begins = kNatives + 16 * static_cast<u32>(start - natives.begin());
        const u32 sp = cpu.r[ESP];
        for (cpu.ip = word(24); cpu.ip != begins;) cpu.step();
        const u32 main_at = arg(0);
        cpu.r[ESP] = sp;
        run(main_at, {static_cast<u32>(argc - 1), list, 0});
    } catch (const std::exception& fault) {
        stop(fault.what());
    }
    fflush(stdout);
    _exit(static_cast<int>(cpu.r[EAX]));
}

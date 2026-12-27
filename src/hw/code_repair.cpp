// Undoes what a BIOS changed in our code after loading it (S02, docs/boot-safety.md).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Adapted from Prime-X's xbox/src/hw/xhw_code_repair.c (429ece07, GPL-3.0-or-later), itself from OpenCrossing-Xbox (MIT):
// the comparison with the file, the limit, the way to write to code. Changed: the libraries' own code sections are checked
// too, the section hashes decide whether the file is the running build, and no memory is kept.
//
// BIOSes for upgraded CPUs look for code that counts CPU cycles and rewrite it while loading a program. Seen so far: `rdtsc`
// (0f 31) turned into an interrupt (cd 2e, cd 2a), and five bytes turned into a jump into the kernel. They go by byte
// patterns, so they also hit code that only looks alike.
//
// tests/clock includes this file with GXB_CODE_REPAIR_SIM set and its own hw_ functions.
#include "gxb/clock.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace {

constexpr uint32_t kChunk = 64 * 1024;
constexpr uint32_t kMaxFixes = 1024;   // bytes in one section. More than that is no BIOS patch
constexpr uint32_t kMaxLogged = 24;    // places in one section
constexpr uint32_t kLongestPatch = 8;  // bytes, in sections that hold variables too

struct Fix {
    uint32_t address;
    uint8_t memory, file;
    bool undo;
};

// Borrowed while the check runs.
struct Work {
    uint8_t chunk[kChunk];
    Fix fixes[kMaxFixes];
};

}  // namespace

#ifndef GXB_CODE_REPAIR_SIM
#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

namespace {

HANDLE hw_file = INVALID_HANDLE_VALUE;

// XAPI makes D: the folder the program was started from. The kernel knows the file's name.
bool hw_open(char* name, uint32_t size) {
    const char* path = XeImageFileName->Buffer;
    uint32_t start = 0, length = XeImageFileName->Length;
    for (uint32_t i = 0; i < length; ++i) {
        if (path[i] == '\\') start = i + 1;
    }
    snprintf(name, size, "D:\\%.*s", static_cast<int>(length - start), path + start);
    hw_file = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    return hw_file != INVALID_HANDLE_VALUE;
}

void hw_close() { CloseHandle(hw_file); }

bool hw_read(uint32_t at, void* to, uint32_t bytes) {
    DWORD got;
    return SetFilePointer(hw_file, static_cast<LONG>(at), nullptr, FILE_BEGIN) == at &&
           ReadFile(hw_file, to, bytes, &got, nullptr) && got == bytes;
}

// GXB_NOT_A_POOL: 73,728 bytes, given back before the check returns and before anything else is allocated
Work* hw_borrow() { return static_cast<Work*>(VirtualAlloc(nullptr, sizeof(Work), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)); }
void hw_return(Work* work) { VirtualFree(work, 0, MEM_RELEASE); }

inline uint8_t* hw_memory(uint32_t address) { return reinterpret_cast<uint8_t*>(address); }

// Code pages are read-only, for the kernel too, until the CPU's write-protect bit is off. All bytes go in with interrupts
// off, so no interrupt runs half an instruction. Writing cr0 back also makes the CPU fetch the new code.
void hw_write(const Fix* fixes, uint32_t count, bool to_file) {
    uint32_t flags, cr0;
    __asm__ volatile("pushfl\n\tpopl %0\n\tcli\n\tmovl %%cr0, %1" : "=r"(flags), "=r"(cr0) : : "memory");
    __asm__ volatile("movl %0, %%cr0" : : "r"(cr0 & ~0x10000u) : "memory");
    for (uint32_t i = 0; i < count; ++i) {
        *reinterpret_cast<volatile uint8_t*>(fixes[i].address) = to_file ? fixes[i].file : fixes[i].memory;
    }
    __asm__ volatile("movl %1, %%cr0\n\tpushl %0\n\tpopfl" : : "r"(flags), "r"(cr0) : "memory", "cc");
}

}  // namespace
#endif

namespace {

constexpr uint32_t kBase = 0x10000;   // where every XBE is loaded, header first
constexpr uint32_t kKernel = 0x80000000u;
constexpr uint32_t kInMemory = 2;     // a section's flag: loaded with the program, and stays

// Places in the XBE header and in a section's entry.
enum : uint32_t {
    kImageBase = 0x104, kHeaderSize = 0x108, kImageSize = 0x10C, kMadeAt = 0x114, kSectionCount = 0x11C, kSections = 0x120,
    kExeMadeAt = 0x150, kHeaderEnd = 0x178,
    kEntrySize = 56, kFlags = 0, kAddress = 4, kFileAt = 12, kFileSize = 16, kName = 20, kHash = 36, kHashSize = 20,
};

uint32_t word(const uint8_t* at) {
    uint32_t value;
    memcpy(&value, at, sizeof value);
    return value;
}

struct Section {
    char name[9];
    uint32_t address, file_at, size;
    bool in_memory;
};

// The same build: same sizes and times, and the same hash for every section.
bool same_build(const uint8_t* file, const uint8_t* memory, uint32_t header) {
    static const uint32_t kSame[] = {kImageBase, kHeaderSize, kImageSize, kMadeAt, kSectionCount, kSections, kExeMadeAt};
    for (uint32_t at : kSame) {
        if (word(file + at) != word(memory + at)) return false;
    }
    uint32_t table = word(memory + kSections) - kBase, count = word(memory + kSectionCount);
    if (word(memory + kImageBase) != kBase || count > 64 || table > header || header - table < count * kEntrySize) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entry = table + i * kEntrySize;
        // The fields between these two are counters the kernel changes.
        if (memcmp(file + entry, memory + entry, kName + 4) || memcmp(file + entry + kHash, memory + entry + kHash, kHashSize)) return false;
    }
    return true;
}

Section section(uint32_t index, uint32_t header) {
    const uint8_t* entry = hw_memory(word(hw_memory(kBase + kSections)) + index * kEntrySize);
    Section s = {{}, word(entry + kAddress), word(entry + kFileAt), word(entry + kFileSize), (word(entry + kFlags) & kInMemory) != 0};
    uint32_t name = word(entry + kName);
    for (uint32_t i = 0; i < 8 && name + i - kBase < header; ++i) {
        s.name[i] = static_cast<char>(*hw_memory(name + i));
        if (!s.name[i]) break;
    }
    return s;
}

// The file's byte at an address near fixes[i]: from the list, or from memory where the two don't differ.
uint8_t file_byte(const Fix* fixes, uint32_t count, uint32_t i, uint32_t address) {
    while (i > 0 && fixes[i].address > address) --i;
    while (i + 1 < count && fixes[i].address < address) ++i;
    return fixes[i].address == address ? fixes[i].file : *hw_memory(address);
}

// Whether the changed bytes from fixes[i] on, `length` in a row, are the work of a BIOS and not a variable: they replace a
// cycle counter, or belong to a jump or call into the kernel.
bool looks_patched(const Section& s, const Fix* fixes, uint32_t count, uint32_t i, uint32_t length) {
    if (length > kLongestPatch) return false;
    const uint32_t first = fixes[i].address, last = first + length - 1, end = s.address + s.size;
    for (uint32_t at = first > s.address ? first - 1 : first; at <= last && end - at >= 2; ++at) {
        if (file_byte(fixes, count, i, at) == 0x0F && file_byte(fixes, count, i, at + 1) == 0x31) return true;
    }
    for (uint32_t at = first - s.address > 4 ? first - 4 : s.address; at <= first && end - at >= 5; ++at) {
        const uint8_t* code = hw_memory(at);
        if ((code[0] == 0xE9 || code[0] == 0xE8) && at + 4 >= last && at + 5 + word(code + 1) >= kKernel) return true;
    }
    return false;
}

void hex(char* out, uint32_t size, const Fix* fixes, uint32_t length, bool file) {
    uint32_t used = 0;
    out[0] = '\0';
    for (uint32_t i = 0; i < length && i < kLongestPatch; ++i) {
        used += static_cast<uint32_t>(snprintf(out + used, size - used, i ? " %02x" : "%02x", file ? fixes[i].file : fixes[i].memory));
    }
    if (length > kLongestPatch) snprintf(out + used, size - used, " ...");
}

// Checks one section. `all_code`: nothing in it may ever change, so every difference is undone. Otherwise it holds the
// library's variables too, and only what looks like a patch is.
int check_section(const Section& s, bool all_code, Work* work, GxbLog log) {
    Fix* fixes = work->fixes;
    uint32_t count = 0, first = 0;
    for (uint32_t done = 0; done < s.size; done += kChunk) {
        uint32_t bytes = s.size - done < kChunk ? s.size - done : kChunk;
        const uint8_t* memory = hw_memory(s.address + done);
        if (!hw_read(s.file_at + done, work->chunk, bytes)) {
            log("code: can't read %s from the file, not checked", s.name);
            return GXB_CODE_UNCHECKED;
        }
        if (!memcmp(memory, work->chunk, bytes)) continue;
        for (uint32_t i = 0; i < bytes; ++i) {
            if (memory[i] == work->chunk[i]) continue;
            if (!count) first = s.address + done + i;
            if (count < kMaxFixes) fixes[count] = {s.address + done + i, memory[i], work->chunk[i], all_code};
            ++count;
        }
    }
    if (!count) return GXB_CODE_SAME;
    if (count > kMaxFixes) {
        log("code: %u bytes of %s differ from the file, from %08x on. Too many for a BIOS patch, left as they are",
            static_cast<unsigned>(count), s.name, static_cast<unsigned>(first));
        return GXB_CODE_CHANGED;
    }

    // Decide about every place before writing to any: the bytes around one are part of the decision.
    auto place_length = [&](uint32_t i) {
        uint32_t length = 1;
        while (i + length < count && fixes[i + length].address == fixes[i].address + length) ++length;
        return length;
    };
    if (!all_code) {
        for (uint32_t i = 0, length; i < count; i += length) {
            length = place_length(i);
            const bool undo = looks_patched(s, fixes, count, i, length);
            for (uint32_t k = 0; k < length; ++k) fixes[i + k].undo = undo;
        }
    }
    uint32_t undone = 0, places = 0;
    for (uint32_t i = 0, length; i < count; i += length) {
        length = place_length(i);
        if (!fixes[i].undo) continue;
        if (++places <= kMaxLogged) {
            char memory[32], file[32];
            hex(memory, sizeof memory, fixes + i, length, false);
            hex(file, sizeof file, fixes + i, length, true);
            log("code:   %s %08x is %s, the file has %s", s.name, static_cast<unsigned>(fixes[i].address), memory, file);
        }
        undone += length;
    }
    if (count - undone) {
        log("code: %u bytes of %s differ but don't look like a BIOS patch: variables, left as they are",
            static_cast<unsigned>(count - undone), s.name);
    }
    if (!undone) return GXB_CODE_SAME;

    uint32_t stuck = 0;
    for (uint32_t i = 0, length; i < count; i += length) {
        length = place_length(i);
        if (!fixes[i].undo) continue;
        hw_write(fixes + i, length, true);
        for (uint32_t k = 0; k < length; ++k) {
            if (*const_cast<volatile uint8_t*>(hw_memory(fixes[i + k].address)) != fixes[i + k].file) ++stuck;
        }
    }
    log("code: a BIOS changed %u bytes of %s in %u places; %s", static_cast<unsigned>(undone), s.name,
        static_cast<unsigned>(places), stuck ? "undoing it FAILED" : "undone");
    return stuck ? GXB_CODE_CHANGED : GXB_CODE_REPAIRED;
}

int check_sections(uint32_t header, Work* work, GxbLog log) {
    static const char* const kNames[] = {"no changes", "repaired", "changes are still there", "not checked"};
    int result = GXB_CODE_SAME;
    uint32_t bytes = 0;
    const uint32_t sections = word(hw_memory(kBase + kSectionCount));
    for (uint32_t i = 0; i < sections; ++i) {
        const Section s = section(i, header);
        if (!s.in_memory) continue;  // the picture for the dashboard: reading there is a crash
        // .text is all code. Names that start otherwise are RXDK's libraries (D3D, XPP, DSOUND): code and variables.
        const bool text = !strcmp(s.name, ".text");
        if (!text && (s.name[0] == '.' || !s.name[0])) continue;
        const int one = check_section(s, text, work, log);
        if (one > result) result = one;
        bytes += s.size;
    }
    log("code: compared %u KB with the file: %s", static_cast<unsigned>(bytes / 1024), kNames[result]);
    return result;
}

}  // namespace

extern "C" {

int gxb_code_repair(GxbLog log) {
    char name[64] = "";
    if (!hw_open(name, sizeof name)) {
        log("code: can't open %s, not checked", name);
        return GXB_CODE_UNCHECKED;
    }
    int result = GXB_CODE_UNCHECKED;
    Work* work = hw_borrow();
    const uint8_t* memory = hw_memory(kBase);
    const uint32_t header = word(memory + kHeaderSize);
    if (!work) {
        log("code: no memory for the check, not checked");
    } else if (header < kHeaderEnd || header > kChunk || !hw_read(0, work->chunk, header)) {
        log("code: can't read the header of %s, not checked", name);
    } else if (!same_build(work->chunk, memory, header)) {
        log("code: %s is not the build that is running, not checked", name);
    } else {
        result = check_sections(header, work, log);
    }
    if (work) hw_return(work);
    hw_close();
    return result;
}

#if GXB_DEBUG
// Never runs. Its first bytes stand in for code that a BIOS replaces with a jump.
__attribute__((used, noinline)) void gxb_code_test_target(void) { __asm__ volatile(".fill 8, 1, 0x90"); }

void gxb_code_test_patch(GxbLog log) {
    const uint32_t header = word(hw_memory(kBase + kHeaderSize));
    const uint32_t sections = word(hw_memory(kBase + kSectionCount));
    static const uint8_t kTrap[] = {0xCD, 0x2E}, kJump[] = {0xE9, 0x18, 0x7B, 0xE2, 0x7F};
    auto patch = [&](uint32_t address, const uint8_t* bytes, uint32_t count) {
        Fix fixes[sizeof kJump];
        for (uint32_t i = 0; i < count; ++i) fixes[i] = {address + i, bytes[i], 0, true};
        hw_write(fixes, count, false);
        log("code: TEST, changed %u bytes at %08x like a BIOS would", static_cast<unsigned>(count), static_cast<unsigned>(address));
    };
    patch(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&gxb_code_test_target)), kJump, sizeof kJump);
    // Direct3D's own cycle counter reading.
    for (uint32_t i = 0; i < sections; ++i) {
        const Section s = section(i, header);
        if (strcmp(s.name, "D3D")) continue;
        for (uint32_t at = 0; at + 2 <= s.size; ++at) {
            const uint8_t* code = hw_memory(s.address + at);
            if (code[0] != 0x0F || code[1] != 0x31) continue;
            patch(s.address + at, kTrap, sizeof kTrap);
            return;
        }
    }
}
#endif

}  // extern "C"

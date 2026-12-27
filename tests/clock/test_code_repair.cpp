// Runs src/hw/code_repair.cpp on programs in ordinary memory: a made-up one, and default.xbe if its path is given.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <functional>
#include <vector>

#include "sim.h"

namespace {

std::vector<uint8_t> memory, file;  // memory starts at the address 0x10000
bool can_open = true, can_write = true;
uint32_t reads_left = ~0u;

inline uint8_t* hw_memory(uint32_t address) { return &memory.at(address - 0x10000); }
bool hw_open(char* name, uint32_t size) {
    snprintf(name, size, "D:\\default.xbe");
    return can_open;
}
void hw_close() {}
bool hw_read(uint32_t at, void* to, uint32_t bytes) {
    if (!reads_left || at + bytes > file.size()) return false;
    --reads_left;
    memcpy(to, &file[at], bytes);
    return true;
}

}  // namespace




#define GXB_CODE_REPAIR_SIM
#define hw_borrow() (new Work)
#define hw_return(work) delete (work)
namespace {
template <class T>
void hw_write(const T* fixes, uint32_t count, bool to_file) {
    for (uint32_t i = 0; can_write && i < count; ++i) *hw_memory(fixes[i].address) = to_file ? fixes[i].file : fixes[i].memory;
}
}  // namespace
#include "../../src/hw/code_repair.cpp"

namespace {

void put(std::vector<uint8_t>& to, uint32_t at, uint32_t value) { memcpy(&to[at], &value, 4); }

// What the kernel does: the header and every section to its address.
void load() {
    memory.assign(word(&file[kImageSize]) + 0x1000, 0);
    memcpy(memory.data(), file.data(), word(&file[kHeaderSize]));
    uint32_t table = word(&file[kSections]) - kBase;
    for (uint32_t i = 0; i < word(&file[kSectionCount]); ++i) {
        const uint8_t* entry = &file[table + i * kEntrySize];
        if (!(word(entry + kFlags) & kInMemory)) continue;  // the picture for the dashboard
        memcpy(hw_memory(word(entry + kAddress)), &file[word(entry + kFileAt)], word(entry + kFileSize));
        put(memory, table + i * kEntrySize + 24, 1);  // how often it is in use
    }
    can_open = can_write = true;
    reads_left = ~0u;
    log_text.clear();
}

constexpr uint32_t kText = 0x11000, kTextSize = 0x25000, kD3d = 0x40000, kD3dSize = 0x3000, kData = 0x50000, kPicture = 0x70000;

void make_program() {
    file.assign(0x40000, 0);
    const struct {
        const char* name;
        uint32_t address, at, size, flags;
    } sections[] = {{".text", kText, 0x1000, kTextSize, 6}, {"D3D", kD3d, 0x30000, kD3dSize, 7}, {".data", kData, 0x38000, 0x1000, 7},
                  {"$$XTIMAGE", kPicture, 0x39000, 0x2800, 8}};  // not in memory: hw_memory() throws there
    put(file, kImageBase, kBase);
    put(file, kHeaderSize, 0x400);
    put(file, kImageSize, 0x50000);
    put(file, kMadeAt, 0x12345678);
    put(file, kSectionCount, 4);
    put(file, kSections, kBase + 0x200);
    uint32_t noise = 1;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t entry = 0x200 + i * kEntrySize, name = 0x300 + i * 16;
        put(file, entry + kFlags, sections[i].flags);
        put(file, entry + kAddress, sections[i].address);
        put(file, entry + 8, sections[i].size);
        put(file, entry + kFileAt, sections[i].at);
        put(file, entry + kFileSize, sections[i].size);
        put(file, entry + kName, kBase + name);
        put(file, entry + kHash, 0xABCD0000 + i);
        strcpy(reinterpret_cast<char*>(&file[name]), sections[i].name);
        for (uint32_t k = 0; k < sections[i].size; ++k) {
            noise = noise * 1103515245 + 12345;
            file[sections[i].at + k] = static_cast<uint8_t>((noise >> 16) | 0x40);  // never 0f, 31 or 00
        }
    }
    file[0x30100] = 0x0F, file[0x30101] = 0x31;
    file[0x30000 + kD3dSize - 2] = 0x0F, file[0x30000 + kD3dSize - 1] = 0x31;
}

void change(uint32_t address, std::initializer_list<int> bytes) {
    for (int byte : bytes) *hw_memory(address++) = static_cast<uint8_t>(byte);
}

// Loads, lets `spoil` change things, repairs. `undone`: memory must then be as it was before; if not, as `spoil` left it.
void expect(int want, bool undone, const std::function<void()>& spoil) {
    load();
    std::vector<uint8_t> clean = memory;
    spoil();
    std::vector<uint8_t> spoiled = memory;
    int got = gxb_code_repair(log_line);
    CHECK(got == want);
    CHECK(memory == (undone ? clean : spoiled));
    CHECK(!log_text.empty());  // never silent
}

void test_made_up() {
    make_program();
    expect(GXB_CODE_SAME, true, [] {});
    // Traps and jumps, as seen on consoles.
    expect(GXB_CODE_REPAIRED, true, [] { change(kD3d + 0x100, {0xCD, 0x2E}); });
    expect(GXB_CODE_REPAIRED, true, [] { change(kD3d + 0x100, {0xE9, 0x18, 0x7B, 0xE2, 0x7F}); });
    expect(GXB_CODE_REPAIRED, true, [] { change(kD3d + kD3dSize - 2, {0xCD, 0x2A}); });
    expect(GXB_CODE_REPAIRED, true, [] { change(kD3d + 0x200, {0xE9, 0x18, 0x7B, 0x00, 0x80}); });
    expect(GXB_CODE_REPAIRED, true, [] { change(kD3d, {0xE8, 0x18, 0x7B, 0x00, 0x80}); });
    expect(GXB_CODE_REPAIRED, true, [] { change(kText, {1}), change(kText + kTextSize - 1, {2}); });
    expect(GXB_CODE_REPAIRED, true, [] { change(kText + kChunk - 2, {0xE9, 1, 2, 3, 4}); });  // over two reads
    // A jump whose middle byte happens to be the old one.
    for (int same = 1; same < 5; ++same) {
        expect(GXB_CODE_REPAIRED, true, [&] {
            uint8_t old = *hw_memory(kD3d + 0x300 + same);
            change(kD3d + 0x300, {0xE9, 0x18, 0x7B, 0x00, 0x80 | 0x40});
            *hw_memory(kD3d + 0x300 + same) = same == 4 ? 0x90 : old;
        });
    }
    expect(GXB_CODE_REPAIRED, true, [] {
        for (uint32_t i = 0; i < 40; ++i) change(kText + 1000 + i * 3000, {0xCD, 0x2E});
    });
    // Variables of ours and of a library stay.
    expect(GXB_CODE_SAME, false, [] { change(kData + 5, {1, 2, 3}); });
    expect(GXB_CODE_SAME, false, [] { change(kD3d + 0x500, {1, 2, 3, 4}); });
    CHECK(log_text.find("variables") != std::string::npos);
    expect(GXB_CODE_SAME, false, [] { change(kD3d + 0x500, {0xE9, 1, 0, 0, 0}); });  // a jump to nowhere special
    // Both at once: only the patch goes.
    load();
    change(kD3d + 0x500, {1, 2, 3, 4});
    std::vector<uint8_t> want = memory;
    change(kD3d + 0x100, {0xCD, 0x2E});
    CHECK(gxb_code_repair(log_line) == GXB_CODE_REPAIRED && memory == want);
    // The limit.
    auto many = [](uint32_t count) {
        return [count] {
            for (uint32_t i = 0; i < count; ++i) *hw_memory(kText + i * 7) ^= 0xFF;
        };
    };
    expect(GXB_CODE_REPAIRED, true, many(1024));
    expect(GXB_CODE_CHANGED, false, many(1025));
    // Nothing is touched when the file can't be trusted.
    auto trap = [] { change(kText + 9, {0xCD, 0x2E}); };
    expect(GXB_CODE_UNCHECKED, false, [&] { trap(), can_open = false; });
    expect(GXB_CODE_UNCHECKED, false, [&] { trap(), reads_left = 0; });
    expect(GXB_CODE_UNCHECKED, false, [&] { trap(), reads_left = 2; });
    expect(GXB_CODE_CHANGED, false, [&] { trap(), can_write = false; });
    for (uint32_t at : {0x114u, 0x150u, 0x10Cu, 0x200u + kHash, 0x200u + kEntrySize + kHash + 19}) {
        load();
        trap();
        std::vector<uint8_t> before = memory;
        file[at] ^= 1;
        CHECK(gxb_code_repair(log_line) == GXB_CODE_UNCHECKED && memory == before);
        CHECK(log_text.find("not the build") != std::string::npos);
        file[at] ^= 1;
    }
}

// The program we really build: every pair of bytes that reads the cycle counter, patched both ways.
void test_real(const char* path) {
    FILE* in = fopen(path, "rb");
    CHECK(in);
    if (!in) return;
    file.clear();
    uint8_t block[4096];
    for (size_t got; (got = fread(block, 1, sizeof block, in)) > 0;) file.insert(file.end(), block, block + got);
    fclose(in);
    expect(GXB_CODE_SAME, true, [] {});
    uint32_t sites = 0;
    const uint32_t header = word(&file[kHeaderSize]);
    for (int jump = 0; jump < 2; ++jump) {
        expect(GXB_CODE_REPAIRED, true, [&] {
            for (uint32_t i = 0; i < word(&file[kSectionCount]); ++i) {
                Section s = section(i, header);
                if (strcmp(s.name, ".text") && s.name[0] == '.') continue;
                for (uint32_t at = s.address; at + 5 <= s.address + s.size; ++at) {
                    if (*hw_memory(at) != 0x0F || *hw_memory(at + 1) != 0x31) continue;
                    if (jump) change(at, {0xE9, 0x18, 0x7B, 0xE2, 0x7F});
                    else change(at, {0xCD, 0x2E});
                    ++sites;
                }
            }
        });
    }
    CHECK(sites >= 4);  // Direct3D has two of them
    printf("  %s: %u places patched and repaired\n", path, sites);
}

}  // namespace

int main(int argc, char** argv) {
    test_made_up();
    if (argc > 1) test_real(argv[1]);
    return finish_tests("code repair");
}

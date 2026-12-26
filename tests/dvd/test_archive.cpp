// SPDX-License-Identifier: GPL-3.0-only
//
// src/sdk/dvd/archive.h on this computer, with address and undefined-behavior checks (card S06): every archive of a pack is loaded as
// load.cpp does it, then again thousands of times with damage. Damage may load, if nobody can tell, or end in a message. It may never
// touch memory outside.
//
//   test_archive <GALAXY.GXP> <expected> <rounds>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#define GXB_ARC_ADDRESS
#include "sdk/dvd/archive.h"

using namespace gxb::arc;

// Addresses are offsets from here: two blocks more than any archive needs, each from malloc so the checks know its ends.
static std::vector<uint8_t*> blocks;
uint32_t gxb::arc::address_of(const void* p) {
    for (size_t i = 0; i < blocks.size(); ++i) {
        const uintptr_t at = reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(blocks[i]);
        if (at < 1u << 28) return static_cast<uint32_t>((i + 1) << 28 | at);
    }
    return 0;
}
uint8_t* gxb::arc::at_address(uint32_t a) { return (a >> 28) && (a >> 28) <= blocks.size() ? blocks[(a >> 28) - 1] + (a & 0x0FFFFFFF) : nullptr; }

static std::vector<uint8_t> pack;
static uint32_t physical(const void* p) { return address_of(p) & 0x0FFFFFFF; }
static std::mt19937 dice(6);

// Null when it loaded. `damage`: bits to flip in what comes from the disk.
static const char* load(uint32_t at, uint32_t size, int damage) {
    std::vector<uint32_t> flips;
    const auto read = [&](uint8_t* to, uint64_t from, uint32_t bytes) {
        for (uint32_t i = 0; i < bytes; ++i) to[i] = from + i < pack.size() ? pack[from + i] : 0;
        // Most of it in the first 256 bytes of a piece, where the lists have their numbers.
        for (; damage && bytes; --damage) {
            if (dice() % 3 == 0) break;
            to[dice() % (dice() % 2 ? bytes : bytes < 256 ? bytes : 256)] ^= static_cast<uint8_t>(1 << dice() % 8);
        }
    };
    if (size < sizeof(List)) return "short";
    List head;
    read(reinterpret_cast<uint8_t*>(&head), at, sizeof head);
    if (const char* wrong = check_head(head, size)) return wrong;
    if (head.cpu_size > 1u << 24 || head.gpu_size > 1u << 24) return "test: too big to try";
    const uint32_t cpu = round_up(size, kAlignCpu) + head.cpu_size;
    void *c = nullptr, *g = nullptr;
    if (posix_memalign(&c, 128, cpu) || (head.gpu_size && posix_memalign(&g, 128, head.gpu_size))) abort();
    memset(c, 0xCD, cpu);
    blocks = {static_cast<uint8_t*>(c)};
    if (g) blocks.push_back(static_cast<uint8_t*>(g));
    uint8_t *block = static_cast<uint8_t*>(c), *gpu = static_cast<uint8_t*>(g);
    Room room = {block + round_up(size, kAlignCpu), block + cpu, gpu, gpu + head.gpu_size};
    Walk walk;
    Walk::File file = {at / kSector, size, block, true};
    const char* wrong = nullptr;
    for (;;) {
        read(file.to, uint64_t{file.sector} * kSector, file.size);
        if (file.list && !walk.enter(reinterpret_cast<List*>(file.to), file.size, file.sector + sectors_of(file.size))) break;
        if (walk.next(room, file) != Walk::kRead) break;
    }
    wrong = walk.wrong;
    if (!wrong) wrong = fill_archive(reinterpret_cast<List*>(block), physical);
    if (!wrong) wrong = fill_archive(reinterpret_cast<List*>(block), physical);  // a second time changes nothing
    free(c);
    free(g);
    return wrong;
}

// Yaz0, every byte of it changed and every shorter length tried. Memory of the exact size, so that the checks see one byte too many.
static bool try_unpack(const std::vector<uint8_t>& packed, const std::vector<uint8_t>& right) {
    const auto unpacked = [](const std::vector<uint8_t>& from, uint32_t size, uint32_t room, bool& good) {
        uint8_t* const in = static_cast<uint8_t*>(malloc(size ? size : 1));
        uint8_t* const out = static_cast<uint8_t*>(malloc(room ? room : 1));
        memcpy(in, from.data(), size);
        const uint32_t written = unpack(in, size, out, room);
        good = written <= room;
        std::vector<uint8_t> result(out, out + (good ? written : 0));
        free(in), free(out);
        return result;
    };
    const uint32_t whole = static_cast<uint32_t>(right.size()), size = static_cast<uint32_t>(packed.size());
    bool good = true;
    if (unpacked(packed, size, whole, good) != right || unpacked(packed, size, whole + 100, good) != right || !good) return false;
    for (uint32_t room = 0; room < whole; ++room) {
        if (unpacked(packed, size, room, good) != std::vector<uint8_t>(right.begin(), right.begin() + room) || !good) return false;
    }
    for (uint32_t cut = 0; cut < size; ++cut) {
        if (!unpacked(packed, cut, whole, good).empty() || !good) return false;
    }
    for (uint32_t at = 0; at < size; ++at) {
        for (int bit = 0; bit < 8; ++bit) {
            std::vector<uint8_t> bad = packed;
            bad[at] ^= static_cast<uint8_t>(1 << bit);
            unpacked(bad, size, whole, good);
            if (!good) return false;
        }
    }
    return true;
}

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    std::ifstream file(argv[1], std::ios::binary), expected(argv[2]);
    pack = {std::istreambuf_iterator<char>(file), {}};
    struct One {
        std::string path;
        uint32_t at, size;
    };
    std::vector<One> all;
    One file_of_archive = {};
    int packed = 0;
    std::string line;
    while (std::getline(expected, line)) {
        std::istringstream words(line);
        std::string kind;
        One one;
        words >> kind >> one.path >> one.at >> one.size;
        if (kind == "A") all.push_back(one);
        if (kind == "F") file_of_archive = one;
        if (kind == "U") {
            std::vector<uint8_t> right;
            for (size_t i = 0; i < one.path.size(); i += 2) right.push_back(static_cast<uint8_t>(std::stoul(one.path.substr(i, 2), nullptr, 16)));
            const auto from = pack.begin() + file_of_archive.at;
            if (!try_unpack({from, from + file_of_archive.size}, right)) return printf("%s: unpacked wrongly\n", file_of_archive.path.c_str()), 1;
            ++packed;
        }
    }
    for (const One& one : all) {
        // Sectors are counted from after the 4 KB at the front of the part, which load() sees as the start.
        if (const char* wrong = load(one.at, one.size, 0)) {
            printf("%s: %s\n", one.path.c_str(), wrong);
            return 1;
        }
    }
    const int rounds = atoi(argv[3]);
    int refused = 0;
    for (int i = 0; i < rounds; ++i) {
        const One& one = all[dice() % all.size()];
        refused += load(one.at, one.size, 1 + static_cast<int>(dice() % 6)) != nullptr;
    }
    if (refused < rounds / 4) return printf("only %d of %d were refused\n", refused, rounds), 1;
    printf("%zu archives loaded, %d of %d damaged ones refused, %d packed files unpacked, none went out of bounds\n", all.size(), refused, rounds, packed);
}

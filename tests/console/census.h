// SPDX-License-Identifier: GPL-3.0-or-later
//
// Watches the game's heaps from outside while it plays on the made-up console (card M01): how full each one is, how full it was at
// most, its largest free piece, and how much of it is files from the disc. tools/owner/measure.py is the front of it.
//
// The program doesn't know, so what is measured is the program as it is. A file is a block that the disc was read into, or that one of
// our functions unpacked something into; everything else is an object. Names, sizes and counts only.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "console.h"

class Census {
  public:
    // more: the game's heaps get far more room than a console has. Call it before power_on(), with Machine::ram at kBigger.
    // less: "stationed.gddr:1000000", another size for one heap, to see what happens when one is too small.
    Census(Console& console, bool more, const std::string& less = "");
    static constexpr u32 kBigger = 208u << 20;

    // Lines for the front, about the time since the last call. scene: whose end this is.
    void print(const std::string& scene);

  private:
    struct Block {
        u32 bytes;
        u64 number;
        bool file;
    };
    struct Heap {
        std::string id;
        s64 has = 0;
        u32 peak = 0, peak_files = 0, files = 0, allocations = 0;
        u64 peak_number = 0;  // of the newest block at that time
    };
    struct Room {
        u32 size, free, piece;
    };
    struct Asked {
        u32 heap, bytes;
    };
    Room room(u32 heap) const;
    void took(u32 heap, u32 at, u32 bytes);
    void gave(u32 from, u32 to);  // every block that begins there
    void filled(u32 at);
    void look();
    u32 in_use(u32 heap) const;
    Heap* around(u32 at);
    void more_room(bool more, const std::string& less);
    s64 on_console(const Heap& heap, u32 size) const;

    Console& k_;
    const u32 solid_;
    std::map<u32, Block> blocks_;  // of every heap, those inside others too
    std::map<u32, Heap> heaps_;    // those that the ledger knows
    std::set<u32> inner_;          // heaps inside a block of those
    bool changed_ = false;         // since the last look()
    std::map<Thread*, std::vector<Asked>> asked_;
    std::set<u32> returns_;
    u64 number_ = 0;
    bool more_ = false;
    std::map<std::string, u32> budgets_;       // as the ledger has them
    std::map<u32, std::string> asked_budget_;  // by where the answer goes to
};

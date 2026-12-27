// SPDX-License-Identifier: GPL-3.0-or-later
//
// Watches the game's heaps from outside while it plays on the made-up console (card M01): how full each one is, how full it was at
// most, its largest free piece, and how much of it is files from the disc. tools/owner/measure.py is the front of it.
//
// The program doesn't know, so what is measured is the program as it is. A file is a block that the disc was read into, or that one of
// our functions unpacked something into; everything else is an object. Names, sizes and counts only.
#pragma once

#include <functional>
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
    // running: a thread of the game calls it. Else the program was stopped somewhere, maybe in the middle of a change to a heap.
    void print(const std::string& scene, bool running = true);
    void print_stages() const;
    // Who asked for memory of a heap that outlives the scenes after the game had shrunk the two always-loaded heaps to what is in them. Such a
    // block needs room that nobody counted, or stays for good.
    void print_late() const;
    // Files that the running thread had to do with: its registers and the innermost part of its stack lead into them.
    void print_near() const;
    // Nobody may use these bytes from now on. For who fills them before the heap hears of it.
    void forget_tables(u32 from, u32 to);

  private:
    struct Block {
        u32 bytes;
        u64 number;
        bool file;
        u32 chain;  // who asked for it: in chains_
    };
    struct Heap {
        std::string id;
        s64 has = 0;
        u32 peak = 0, peak_files = 0, files = 0, allocations = 0;
        u64 peak_number = 0;  // of the newest block at that time
        u32 first_size = 0;   // when it was made
    };
    struct Pool {
        u32 size, peak;
    };
    struct Room {
        u32 size, free, piece;
    };
    struct Asked {
        u32 heap, bytes, chain;
        bool for_heap;
    };
    Room room(u32 heap) const;
    Room read(u32 heap) const;
    void took(const Asked& asked, u32 at);
    u32 chain(const Thread& t);
    void print_callers(const std::string& scene, u32 at, const Heap& heap) const;
    void gave(u32 from, u32 to);  // every block that begins there
    void filled(u32 at);
    void look();
    std::vector<std::string> names_of(const std::vector<u32>& functions) const;  // without the heaps' own at the front
    u32 in_use(u32 heap) const;
    bool runs(const Thread& t, const std::set<u32>& functions) const;  // one of them
    void finished(u32 heap);
    Heap* around(u32 at);
    void note_tables(u32 list, const std::string& path, int depth = 0);
    void look_at_tables(u32 from, u32 to);  // whether they are as they were loaded
    std::string file_at(u32 at) const;  // its path and the byte in it, or nothing
    void watch_pools();
    void more_room(bool more, const std::string& less);
    s64 on_console(const Heap& heap, u32 size) const;

    u32 scenarios_ = 0;
    Console& k_;
    const u32 solid_, exp_, current_;  // current_: where the program keeps the game's thread that runs
    bool running_ = true;
    mutable std::map<u32, Room> known_;  // each heap when it was last seen whole
    mutable std::set<u32> broken_;
    std::map<u32, Block> blocks_;  // of every heap, those inside others too
    std::map<u32, Heap> heaps_;    // those that the ledger knows
    std::map<u32, std::string> files_;  // what gxbLoadFile gave, by address
    std::map<u32, std::pair<std::string, std::string>> tables_;  // path and contents, by address: columns share bytes, so nobody may write there
    // Heaps inside a block of those. Until somebody uses one, its size: it is empty, but its memory doesn't say so before it is finished,
    // and another thread may run in between. After that 0.
    std::map<u32, u32> inner_;
    std::set<u32> makers_, units_;  // the functions that take a block for a heap; for one of equal pieces, that counts as full
    std::map<std::string, std::map<u32, Pool>> pools_;  // by kind and address, since the last print()
    std::map<Thread*, std::vector<Asked>> asked_;
    std::set<u32> returns_;
    std::map<std::vector<u32>, u32> chains_;  // the functions that were running, the innermost first
    u64 number_ = 0;
    struct Late {
        u64 bytes = 0;
        u32 blocks = 0;
    };
    std::map<std::pair<std::string, u32>, Late> late_;  // by heap and chain
    bool shrunk_ = false;
    bool more_ = false;
    std::map<std::string, u32> budgets_;       // as the ledger has them
    std::map<u32, std::string> asked_budget_;  // by where the answer goes to
};

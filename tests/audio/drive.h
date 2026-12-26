// SPDX-License-Identifier: GPL-3.0-or-later
//
// A model of the console's hard disk and of the pack's reader (src/hw/pack.cpp) for the test's files: one read of up to 128 KB after
// the other, streams before loads. What it costs:
//   20 MB/s, docs/boot-safety.md. 5,400 turns a minute, docs/prep-tool.md: 11.1 ms for one.
//   Seeks: ASSUMED, no document of ours has them. 2 ms to the next track, 25 ms across the whole disk, 0.3 ms for a command.
#pragma once

#include <stdint.h>

#include <random>
#include <vector>

#include "gxb/pack.h"

struct DriveModel {
    static constexpr double kBytesPerMs = 20.0 * 1000.0, kTurnMs = 60000.0 / 5400.0, kNextMs = 2.0, kFullMs = 25.0, kCommandMs = 0.3;
    static constexpr uint32_t kStep = 128 * 1024, kEdge = 8 * 1024;

    bool worst = false;            // every read has to cross the whole disk and wait for a whole turn
    double stopped_until = 0.0;    // ms: the drive doesn't answer
    uint32_t bad_from = 0, bad_to = 0;   // sectors that can't be read
    double bad_ms = 1000.0;        // that the reader's four tries take
    bool all_bad = false;
    unsigned reads = 0;            // of the disk
    double busy_ms = 0.0;

    void reset();
    void submit(GxbPackRead* read);
    void cancel(GxbPackRead* read);
    void run(double now_ms);       // everything that has ended by now
    double now() const { return now_; }

private:
    void begin(double at);
    bool finish(double at);        // of the disk read in hand

    std::vector<GxbPackRead*> waiting_;
    GxbPackRead* current_ = nullptr;
    uint32_t bytes_ = 0;
    double end_ = 0.0, now_ = 0.0;
    uint64_t head_ = 0;            // where the last read ended
    std::mt19937 random_{17};
};
extern DriveModel drive;  // behind gxb_pack_read()

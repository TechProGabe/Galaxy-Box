// SPDX-License-Identifier: GPL-3.0-or-later
//
// A model of the console's hard disk: one head that has to go somewhere, a platter that turns, and one request at a time. Used by the
// simulation here and by the sound's (tests/audio/drive.h). It is arithmetic, not a measurement.
//
// kStock: 20 MB/s (docs/boot-safety.md) and 5,400 turns a minute (docs/prep-tool.md). Seeks are the slow end of what the makers of such disks
//   say: 1.2 ms to the next track and 9.9 ms on average for Seagate's U Series 5, 2.0 ms and 28.5 ms across the whole disk for Western
//   Digital's Protege. Which disk is in a console differs, and both are old by now.
// kFast: a later 7,200 rpm disk of 500 GB behind the console's UDMA mode 2, 33 MB/s at most. Chosen so that a stage's loads take about as long as on
//   the owner's Xbox: 36.0 MB in 623 reads and 5.8 s.
#pragma once

#include <math.h>
#include <stdint.h>

#include <algorithm>

struct DiskProfile {
    const char* name;
    double bytes_per_ms, turn_ms, next_ms, full_ms, command_ms, size;
};
constexpr DiskProfile kStock = {"stock", 20e3, 60000.0 / 5400, 2.0, 25.0, 0.3, 8e9};
constexpr DiskProfile kFast = {"fast", 33e3, 60000.0 / 7200, 0.5, 14.0, 0.2, 500e9};

class HardDisk {
public:
    explicit HardDisk(const DiskProfile& profile) : p(profile) {}

    DiskProfile p;
    unsigned requests = 0, seeks = 0;
    double busy_ms = 0, seek_ms = 0, bytes = 0;

    // When a request that comes at `now` is done. `place` is a byte of the disk.
    double access(double now, double place, double length) {
        double ms = p.command_ms + length / p.bytes_per_ms;
        if (place != head_) {
            // The platter's part is a random piece of a turn, always the same ones in the same order
            random_ = random_ * 1664525 + 1013904223;
            const double way = std::min(1.0, fabs(place - head_) / p.size), move = p.next_ms + (p.full_ms - p.next_ms) * sqrt(way) + p.turn_ms * (random_ >> 16) / 65536.0;
            ms += move, seek_ms += move, ++seeks;
        }
        head_ = place + length;
        free_ = std::max(now, free_) + ms;
        busy_ms += ms, bytes += length, ++requests;
        return free_;
    }

private:
    double head_ = 0, free_ = 0;
    uint32_t random_ = 17;
};

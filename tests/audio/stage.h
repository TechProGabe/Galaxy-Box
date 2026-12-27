// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the tests of the game's sound share: checks, time, and listening. A test is one program, so it is all defined here.
#pragma once

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "gxb/mem.h"
#include "bridge.h"
#include "chip.h"
#include "drive.h"
#include "sound_data.h"

extern "C" {
unsigned long long test_now = 5000000000ull;
unsigned test_look_ns;
const TestFile* test_files;
int test_file_count;
unsigned char test_memory[4 << 20];
}
static int failures;
static std::vector<std::string> log_lines;
void test_log(const char* line) { log_lines.push_back(line); }

#define CHECK(ok, ...)                                         \
    do {                                                       \
        if (!(ok)) {                                           \
            ++failures;                                        \
            printf("%s:%d: %s: ", __FILE__, __LINE__, #ok);    \
            printf(__VA_ARGS__);                               \
            printf("\n");                                      \
        }                                                      \
    } while (0)

namespace {

constexpr double kRate = 3202847.0 / 100.0, kStep = 80.0 / kRate;  // a step in seconds
constexpr double kLoudest = 12000.0 / 65536.0 * 0x3999 / 4096.0 * 0.63096;    // the game's loudest voice, of full scale, with kRoom, 4 dB, taken off
constexpr int kLevel = 14000;                                       // of the made-up waves
constexpr double kPi = 3.14159265358979;

[[maybe_unused]] int logged(const char* part) {
    int n = 0;
    for (const std::string& line : log_lines) n += line.find(part) != std::string::npos;
    return n;
}

// --- time: one step after the other, and the chip in between -----------------------------------------------------------------------------
double steps_done, held_seconds;
double chip_ahead;
double crystal = 1.0;  // how much faster the chip's is than the CPU's
void pass(double seconds) {
    chip_ahead += seconds * crystal * 48000.0 / ChipModel::kFrame;
    const int frames = static_cast<int>(chip_ahead);
    chip.run(frames);
    chip_ahead -= frames;
}
void advance(int steps) {
    for (int i = 0; i < steps; ++i) {
        steps_done += 1.0;
        test_now = 5000000000ull + static_cast<unsigned long long>(ceil((steps_done * kStep + held_seconds) * 1e9));
        drive.run(static_cast<double>(test_now) / 1e6);
        game_round();
        pass(kStep);
    }
}
[[maybe_unused]] void seconds(double s) { advance(static_cast<int>(s / kStep)); }
// The program stands still, and only the chip and the drive go on.
[[maybe_unused]] void hold(double s) {
    held_seconds += s;
    pass(s);
}
void listen() { chip.left.clear(), chip.right.clear(), chip.keep = true; }

double loudest(const std::vector<float>& x, size_t from = 0) {
    double most = 0.0;
    for (size_t i = from; i < x.size(); ++i) most = fmax(most, fabs(x[i]));
    return most;
}
// How sharp the sharpest corner is: a click has one that a sine of this size and frequency doesn't.
double sharpest(const std::vector<float>& x, size_t from) {
    double most = 0.0;
    for (size_t i = from + 2; i < x.size(); ++i) most = fmax(most, fabs(x[i] - 2.0 * x[i - 1] + x[i - 2]));
    return most;
}
[[maybe_unused]] bool smooth(const std::vector<float>& x, size_t from, double top, double hz) {
    const double turn = 2.0 * kPi * hz / 48000.0;
    return sharpest(x, from) < top * turn * turn * 1.1 + top * 0.03;
}

// Scene loads: `count` reads at a time, one after another without a pause, all over the disk.
struct Loads {
    struct One {
        GxbPackRead read = {};
        std::vector<uint8_t> to;
        Loads* all = nullptr;
    };
    std::vector<std::unique_ptr<One>> ones;
    std::mt19937 random{5};
    uint32_t size;
    bool on = true;
    double bytes = 0.0;

    Loads(int count, uint32_t each) : size(each) {
        for (int i = 0; i < count; ++i) {
            ones.push_back(std::make_unique<One>());
            One& one = *ones.back();
            one.to.resize(size), one.all = this;
            one.read.user = &one;
            one.read.done = [](GxbPackRead* read) { static_cast<One*>(read->user)->all->again(*static_cast<One*>(read->user)); };
            next(one);
        }
    }
    void next(One& one) {
        one.read.sector = random() % static_cast<uint32_t>(test_file_count) * TEST_FILE_SECTORS;
        one.read.sector += random() % 0x8000;
        one.read.to = one.to.data(), one.read.size = size, one.read.priority = GXB_PACK_LOAD;
        drive.submit(&one.read);
    }
    void again(One& one) {
        bytes += size;
        if (on) next(one);
    }
    ~Loads() {
        on = false;
        for (auto& one : ones) {
            while (one->read.state == GXB_PACK_WAITING) advance(1);
        }
    }
};

int result() {
    if (failures) {
        printf("%d checks failed. The end of the log:\n", failures);
        for (size_t i = log_lines.size() > 12 ? log_lines.size() - 12 : 0; i < log_lines.size(); ++i) printf("    %s\n", log_lines[i].c_str());
    }
    return failures != 0;
}

}  // namespace

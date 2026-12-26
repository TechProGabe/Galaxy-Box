// SPDX-License-Identifier: GPL-3.0-or-later
#include "drive.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

#include "bridge.h"

DriveModel drive;

void DriveModel::reset() {
    if (current_ || !waiting_.empty()) abort();  // somebody still waits for a read
    worst = all_bad = false;
    bad_from = bad_to = 0;
    stopped_until = 0.0;
    reads = 0;
    busy_ms = 0.0;
}

void DriveModel::submit(GxbPackRead* read) {
    read->state = GXB_PACK_WAITING;
    read->cancel = 0;
    read->finished = 0;
    waiting_.push_back(read);
    if (!current_) begin(now_);
}

void DriveModel::cancel(GxbPackRead* read) {
    if (read->state == GXB_PACK_WAITING) read->cancel = 1;
}

void DriveModel::begin(double at) {
    for (size_t i = 0; i < waiting_.size();) {
        if (!waiting_[i]->cancel) {
            ++i;
            continue;
        }
        waiting_[i]->state = GXB_PACK_CANCELLED;
        waiting_.erase(waiting_.begin() + static_cast<int64_t>(i));
    }
    if (waiting_.empty()) return;
    const auto next = std::min_element(waiting_.begin(), waiting_.end(), [](const GxbPackRead* a, const GxbPackRead* b) { return a->priority < b->priority; });
    current_ = *next;
    const uint64_t from = static_cast<uint64_t>(current_->sector) * 2048 + current_->offset + current_->finished;
    // A stream's or a note's read that doesn't begin on a sector goes through a small buffer.
    const bool small = current_->priority == GXB_PACK_STREAM && current_->offset % 2048;
    bytes_ = std::min(current_->size - current_->finished, small ? kEdge : kStep);
    double ms = kCommandMs + bytes_ / kBytesPerMs;
    if (worst) {
        ms += kFullMs + kTurnMs;
    } else if (from / 2048 * 2048 != head_) {
        const double way = std::min(1.0, fabs(static_cast<double>(from) - static_cast<double>(head_)) / 8e9);  // an 8 GB disk
        ms += kNextMs + (kFullMs - kNextMs) * sqrt(way) + kTurnMs * (random_() % 1000) / 1000.0;
    }
    if (all_bad || (current_->sector + current_->offset / 2048 < bad_to && current_->sector + (current_->offset + current_->size - 1) / 2048 >= bad_from)) ms = bad_ms;
    head_ = (from + bytes_ + 2047) / 2048 * 2048;  // whole sectors, so the next stream that begins inside of the last one waits for a turn
    end_ = std::max(at, stopped_until) + ms;
    ++reads;
    busy_ms += ms;
}

bool DriveModel::finish(double at) {
    GxbPackRead& r = *current_;
    current_ = nullptr;
    const uint32_t sector = r.sector + r.offset / 2048;
    int state = GXB_PACK_WAITING;
    if (r.cancel) {
        state = GXB_PACK_CANCELLED;
    } else if (all_bad || (sector < bad_to && r.sector + (r.offset + r.size - 1) / 2048 >= bad_from)) {
        if (!r.may_fail) abort();  // here the program would have ended
        state = GXB_PACK_FAILED;
    } else {
        const uint32_t file = r.sector / TEST_FILE_SECTORS;
        const uint64_t offset = static_cast<uint64_t>(r.sector % TEST_FILE_SECTORS) * 2048 + r.offset + r.finished;
        if (static_cast<int>(file) >= test_file_count) abort();
        const TestFile& from = test_files[file];
        // The pack goes on behind a file. So does the disk.
        const uint64_t there = offset < from.bytes ? std::min<uint64_t>(from.bytes - offset, bytes_) : 0;
        if (there) memcpy(static_cast<uint8_t*>(r.to) + r.finished, from.data + offset, there);
        memset(static_cast<uint8_t*>(r.to) + r.finished + there, 0xEE, bytes_ - there);
        r.finished += bytes_;
        if (r.finished == r.size) state = GXB_PACK_DONE;
    }
    if (state != GXB_PACK_WAITING) {
        waiting_.erase(std::find(waiting_.begin(), waiting_.end(), &r));
        void (*const done)(GxbPackRead*) = r.done;
        r.state = state;
        now_ = at;
        if (done) done(&r);
    }
    return true;
}

void DriveModel::run(double now_ms) {
    while (current_ && std::max(end_, stopped_until) <= now_ms) {
        const double at = std::max(end_, stopped_until);
        finish(at);
        if (!current_) begin(at);
    }
    now_ = now_ms;
}

extern "C" {
void gxb_pack_read(GxbPackRead* read) { drive.submit(read); }
void gxb_pack_cancel(GxbPackRead* read) { drive.cancel(read); }
int gxb_pack_wait(GxbPackRead* read) {
    while (read->state == GXB_PACK_WAITING) drive.run(drive.now() + 1.0);
    return read->state;
}
}

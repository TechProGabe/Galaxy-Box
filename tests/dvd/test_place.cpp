// SPDX-License-Identifier: GPL-3.0-only
//
// Where a scene's files go (src/sdk/dvd/place.h), with made-up stages, each in many random orders: if there is a way to fit them, every
// order has to find one. No console needed.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <random>
#include <vector>

#include "sdk/dvd/place.h"

using namespace gxb::dvd;
using Sizes = std::vector<uint32_t>;

namespace {

constexpr uint32_t kFilesHeap = 14 * 1024 * 1024, kSceneHeap = 5 * 1024 * 1024, kObjectsHeap = 3 * 1024 * 1024 + 512 * 1024, kEach = 12 * 1024;
const Room kEmpty = {kFilesHeap, kSceneHeap, kObjectsHeap, kFilesHeap / 9, kSceneHeap / 9, kEach, 0};

#define CHECK(condition, ...) do { if (!(condition)) { printf("line %d: %s: ", __LINE__, #condition); printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)

struct Result {
    bool fits = true;
    uint32_t objects = 0;   // files among the objects of the scene
    bool strained = false;  // less stays in scene.files than is meant to
};
// guess: what the pack says that each takes, never less than it does
Result load(Room room, const Sizes& sizes, const Sizes& guess, bool look) {
    Result result;
    for (size_t i = 0; i < sizes.size(); ++i) {
        Sizes waiting(guess.begin() + static_cast<long>(look ? i + 1 : sizes.size()), guess.end());
        std::sort(waiting.rbegin(), waiting.rend());
        switch (place(room, sizes[i], sizes[i], waiting.data(), static_cast<uint32_t>(waiting.size()))) {
            case kInFiles:
                CHECK(sizes[i] <= room.files, "%u bytes in %u", sizes[i], room.files);
                room.files -= sizes[i], ++room.files_there;
                break;
            case kInScene:
                CHECK(sizes[i] <= room.scene, "%u bytes in %u", sizes[i], room.scene);
                room.scene -= sizes[i];
                break;
            case kInObjects:
                CHECK(sizes[i] <= room.objects, "%u bytes in %u", sizes[i], room.objects);
                room.objects -= sizes[i], ++result.objects;
                break;
            default:
                result.fits = false;
                return result;
        }
    }
    result.strained = room.files < room.least(0);
    return result;
}

void alone() {  // nothing else waits: the order of the places
    const uint32_t most = kEmpty.files_most, beside = kEmpty.scene_most, big = 1024 * 1024;
    const auto at = [&](uint32_t files, uint32_t scene, uint32_t objects, uint32_t there = 3) {
        return place({files, scene, objects, most, beside, kEach, there}, big, big, nullptr, 0);
    };
    CHECK(at(big + most, big + beside, big) == kInFiles, "a ninth stays");
    CHECK(at(big + most - 1, big + beside, big) == kInScene, "no ninth stays, but there");
    CHECK(at(big + 4 * kEach, big + beside - 1, big) == kInFiles, "12 KB a file stay");
    CHECK(at(big + 4 * kEach - 1, big, big) == kInScene, "less than that");
    CHECK(at(big, big - 1, big) == kInFiles, "nothing stays");
    CHECK(at(big - 1, big - 1, big) == kInObjects, "only among the objects");
    CHECK(at(big - 1, big - 1, big - 1) == kNowhere, "nowhere");
    CHECK(place({big, big / 2, 0, most, beside, kEach, 3}, 2 * big, big / 2, nullptr, 0) == kInScene, "it borrows more there");
}

void split() {  // the stage that this is for: a middling file comes before the largest, and each heap has room for one
    const uint32_t mb = 1024 * 1024;
    const Room room = {2 * mb + mb / 2, 5 * mb, 3 * mb + mb / 2, kEmpty.files_most, kEmpty.scene_most, kEach, 40};
    const uint32_t largest = 4 * mb;
    CHECK(place(room, 2 * mb - 200 * 1024, 2 * mb - 200 * 1024, nullptr, 0) == kInScene, "that is where it goes alone");
    CHECK(place(room, 2 * mb - 200 * 1024, 2 * mb - 200 * 1024, &largest, 1) == kInFiles, "but not before the largest");
    // More waits than there is room for: still the largest is thought of
    const uint32_t many[] = {4 * mb, 4 * mb, 3 * mb};
    CHECK(place(room, 2 * mb - 200 * 1024, 2 * mb - 200 * 1024, many, 3) == kInFiles, "too many");
}

void orders() {
    std::mt19937 dice(11);
    const auto any = [&](double from, double to) { return std::uniform_real_distribution<>(from, to)(dice); };
    for (const double full : {0.9, 0.95, 0.98}) {
        for (const double more : {0.0, 0.3}) {
            uint32_t stages = 0, tries = 0, before = 0, objects = 0, strained = 0;
            for (int stage = 0; stage < 200; ++stage) {
                Sizes sizes = {static_cast<uint32_t>(any(3.0, 4.6) * 1024 * 1024), static_cast<uint32_t>(any(1.2, 2.4) * 1024 * 1024)};
                double sum = std::accumulate(sizes.begin(), sizes.end(), 0.0);
                for (;;) {
                    const uint32_t bytes = static_cast<uint32_t>(std::exp(any(8.5, 14.2)));  // 5 KB to 1.4 MB, most of them small
                    if (sum + bytes > full * (kFilesHeap + kSceneHeap)) break;
                    sum += bytes, sizes.push_back(bytes);
                }
                Sizes sorted = sizes;
                std::sort(sorted.rbegin(), sorted.rend());
                if (!fit(kEmpty, sorted.data(), static_cast<uint32_t>(sorted.size()), kTight)) continue;
                ++stages;
                for (int order = 0; order < 40; ++order, ++tries) {
                    std::shuffle(sizes.begin(), sizes.end(), dice);
                    Sizes guess = sizes;
                    for (uint32_t& bytes : guess) bytes += static_cast<uint32_t>(bytes * any(0, more) + any(0, 4096));
                    before += !load(kEmpty, sizes, guess, false).fits;
                    const Result now = load(kEmpty, sizes, guess, true);
                    CHECK(now.fits, "a stage that fills %.0f%% fits, but not in every order", full * 100);
                    objects += now.objects != 0, strained += now.strained;
                }
            }
            CHECK(stages > 100 && before, "%u stages, %u orders that failed one by one: this shows nothing", stages, before);
            if (full < 0.95) CHECK(!objects && (more > 0 || !strained), "a stage with room is strained in %u orders, %u with files among the objects", strained, objects);
            printf("place: %.0f%% full, sizes up to %.0f%% too high: %u stages in %u orders, all fit; one by one %u didn't; %u with a file in scene.napa, %u with less for objects\n",
                   full * 100, more * 100, stages, tries, before, objects, strained);
        }
    }
}

}  // namespace

int main() {
    alone();
    split();
    orders();
}

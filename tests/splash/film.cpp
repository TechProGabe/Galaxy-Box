// SPDX-License-Identifier: GPL-3.0-only
//
// The whole loading screen (U05) on this computer: src/hw/splash.cpp and src/port/splash/ as they are, with an even display of 60 Hz, a disk
// that always reads at the same speed, and the made-up console's graphics chip. tests/splash/test_splash.py builds it.
//
//   film                    short starts, long ones, and B at several moments: nothing jumps
//   film OUT SECONDS        every picture of a first start with a check of so many seconds, and of the quick one after it, as OUT/first/00001.raw
//                           and so on
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "gxb/clock.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/video.h"
#include "gxb/watchdog.h"
#include "hw/loading_music.h"
#include "hw/splash.h"
#include "hw/video.h"
#include "painter.h"
#include "port/splash/scene.h"

namespace {

using gxb::splash::kMemory;

// The chip's addresses are the low 28 bits of a pointer, as on the console
constexpr uint32_t kBytes = 4u << 20, kColors[2] = {0x10000, 0x150000}, kDepth = 0x290000, kTaken = 0x300000, kArena = 0x3F0000;
uint8_t* const memory = static_cast<uint8_t*>(aligned_alloc(1u << 28, 1u << 28));
painter::Painter* chip;

uint64_t clock_ns;
constexpr uint64_t kBlank = 1000000000u / 60;
uint32_t swaps;
std::function<void(const uint32_t* pixels, double seconds)> shown;
int failed;

void later(uint64_t ns) { clock_ns += ns; }

}  // namespace

// --- Direct3D ---

static IDirect3DDevice8 the_device;
static DWORD room[512];

void IDirect3DDevice8::BlockUntilVerticalBlank() { clock_ns = (clock_ns / kBlank + 1) * kBlank; }
D3DSurface* D3DDevice_GetDepthStencilSurface2() {
    static D3DSurface s;
    s.Data = kDepth;
    return &s;
}
D3DSurface* D3DDevice_GetBackBuffer2(int) {
    static D3DSurface s;
    s.Data = kColors[swaps & 1];
    return &s;
}
void D3DResource_Release(D3DResource*) {}
DWORD* D3DDevice_BeginPush(DWORD words) {
    if (words > 512) printf("%u words at once\n", words), exit(1);
    return room;
}
void D3DDevice_EndPush(DWORD* end) {
    for (const DWORD* at = room; at < end;) {
        const DWORD head = *at++, method = head & 0x1FFC;
        for (DWORD i = 0, each = head >> 18 & 0x7FF; i < each; ++i) chip->method(head >> 30 == 1 ? method : method + i * 4, *at++, false);
    }
}
DWORD D3DDevice_InsertFence() { return 0; }
bool D3DDevice_IsFencePending(DWORD) { return false; }
void D3DDevice_BlockUntilIdle() {}
void D3DDevice_Swap(DWORD) {
    if (shown) shown(reinterpret_cast<const uint32_t*>(memory + kColors[swaps & 1]), static_cast<double>(clock_ns) * 1e-9);
    ++swaps;
}

// --- the rest of the port ---

namespace gxb::video {
IDirect3DDevice8* device = &the_device;
Picture pictures[2];
Picture begin() { return pictures[0] = {reinterpret_cast<uint32_t*>(memory + kColors[swaps & 1]), 2560}; }
}  // namespace gxb::video
namespace gxb::splash::music {
void play() {}
void work(float) {}
void fade_out() {}
bool playing() { return false; }
void close() {}
}  // namespace gxb::splash::music
extern "C" {
unsigned long long gxb_time_ns(void) { return clock_ns; }
unsigned gxb_video_blanks(void) { return static_cast<unsigned>(clock_ns / kBlank); }
const GxbVideo* gxb_video(void) {
    static const GxbVideo v = {640, 480, 60, 0, 0};
    return &v;
}
void gxb_watchdog_frame(void) {}
void gxb_log(const char*, ...) {}
int gxb_mem_arena_open(void) { return 1; }
void gxb_mem_arena(int, void** low, void** high) { *low = memory + kTaken + kMemory, *high = memory + kArena; }
void* gxb_mem_take(const char*, const char*, uint32_t, uint32_t, int) { return memory + kTaken; }
void gxb_mem_give(void*) {}
}

// --- a start ---

namespace {

double pressed_at;  // seconds since the start, for B
uint64_t begun;
bool pressed() { return static_cast<double>(clock_ns - begun) * 1e-9 >= pressed_at; }

// As src/port/boot_check.cpp and main.cpp call it. seconds: of the check, 0: none
void start(double seconds, double press) {
    begun = clock_ns, pressed_at = press;
    gxb::splash::open(false, nullptr);
    if (seconds > 0) {
        constexpr uint64_t kRead = 11000000;  // 128 KB at the slowest place of a disk
        const uint64_t all = static_cast<uint64_t>(seconds * 1e9 / static_cast<double>(kRead)) + 1;
        static char text[96];
        uint64_t next = 0;
        for (uint64_t done = 1; done <= all && !pressed(); ++done) {
            later(kRead);
            if (clock_ns - begun >= next) {
                next = clock_ns - begun + 500000000u;
                const unsigned past = static_cast<unsigned>((clock_ns - begun) / 1000000000u);
                const unsigned left = past >= 3 ? static_cast<unsigned>((all - done) * past / done) : 0;
                if (left) snprintf(text, sizeof text, "CHECKING THE FILES, %u:%02u LEFT\nB SKIPS IT THIS TIME", left / 60, left % 60);
                else snprintf(text, sizeof text, "CHECKING THE FILES\nB SKIPS IT THIS TIME");
            }
            gxb::splash::show(text, static_cast<int>(done * 1000 / all), nullptr);
        }
    } else {
        later(40000000);  // the pack opens
    }
    pressed_at = pressed() ? 1e9 : pressed_at;  // that press was for the check
    gxb::splash::finish(pressed);
    later(1000000000u);
}

int light(uint32_t v) { return static_cast<int>(std::max(std::max(v >> 16 & 255, v >> 8 & 255), v & 255)); }

void test() {
    constexpr double kNever = 1e9;
    constexpr double kMost[3] = {0.75, 0.75, 0.2};  // a little above what the flash, the fading and the disc as it comes near do
    constexpr double kBurst = 0.7;  // so long after the cube has burst, once in a start, the flash and its ring change everything
    // Seconds of the check, and when B is pressed: under the closed cube, while the words change, in the burst, later
    const double starts[][2] = {{0, kNever}, {0, 0.1}, {0, 1.05}, {0, 1.5}, {0.4, kNever}, {1.5, kNever}, {5, kNever}, {5, 0.5}, {5, 3.1}, {5, 3.6}, {12, 5.6}};
    static const char* const kWhat[3] = {"the words", "the scene", "the disc's outer half"};
    double worst[3] = {}, brightest[3] = {};
    for (const auto& [check, press] : starts) {
        double before[3] = {}, most_words = 0, brightest_here = 0, first = 0, burst = kNever;
        int count = 0, last = 0;
        shown = [&, check = check, press = press](const uint32_t* pixels, double at) {
            double now[3] = {};
            last = 0;
            for (int y = 0; y < 480; ++y) {
                for (int x = 0; x < 640; ++x) {
                    const int v = light(pixels[y * 640 + x]);
                    if (y < 326) now[1] += v, now[2] += std::abs(x - 320) > 215 && v > 40;
                    else if (x >= 60 && x < 580 && y < 440) now[0] += v > 40 ? v : 0;
                    last = std::max(last, v);
                }
            }
            now[0] /= 700000, now[1] /= 4000000, now[2] /= 6000;  // the words alone are about 1, the scene up to 2.2, the outer half about 1
            if (!count) first = at;
            if (count >= 2 && burst == kNever && now[1] - before[1] > kMost[1]) burst = at;
            const bool bursting = at >= burst && at < burst + kBurst;
            for (int i = 0; i < 3; ++i) {
                const double change = std::abs(now[i] - before[i]);
                // Not in a short start, where the disc unfolds in half a second, nor when the camera is on its way in and all of it gets large
                if (i == 2 && (check < 2 || brightest_here > 1)) continue;
                if (count >= 2 && !bursting) {
                    worst[i] = std::max(worst[i], change);
                    if (change > kMost[i]) {
                        printf("FAILED: a check of %.1f s, B at %.2f: at %.2f s %s: from %.2f to %.2f in one picture\n", check, press, at - first, kWhat[i], before[i], now[i]);
                        ++failed;
                    }
                }
                before[i] = now[i], brightest[i] = std::max(brightest[i], now[i]);
            }
            brightest_here = std::max(brightest_here, now[2]);
            ++count, most_words = std::max(most_words, now[0]);
        };
        start(check, press);
        if (last > 90) printf("FAILED: a check of %.1f s, B at %.2f: the last picture has light of %d\n", check, press, last), ++failed;
        if (check == 0 && press == kNever && burst == kNever) printf("FAILED: a quick start without a burst\n"), ++failed;
        if (most_words < 0.05) printf("FAILED: a check of %.1f s, B at %.2f: no words at all\n", check, press), ++failed;
    }
    printf("the whole screen: %zu starts, change in one picture at most", std::size(starts));
    for (int i = 0; i < 3; ++i) printf("%s %s %.2f of %.2f", i ? "," : "", kWhat[i], worst[i], brightest[i]);
    printf("\n");
}

void film(const std::string& folder, double seconds) {
    for (const bool quick : {false, true}) {
        const std::filesystem::path to = std::filesystem::path(folder) / (quick ? "quick" : "first");
        std::filesystem::create_directories(to);
        FILE* const times = fopen((to / "times.txt").c_str(), "wb");
        if (!times) printf("can't write to %s\n", to.c_str()), exit(1);
        int count = 0;
        double first = 0;
        shown = [&](const uint32_t* pixels, double at) {
            if (!count++) first = at;
            char name[16];
            snprintf(name, sizeof name, "%05d.raw", count);
            FILE* const f = fopen((to / name).c_str(), "wb");
            if (!f) printf("can't write to %s\n", to.c_str()), exit(1);
            const uint32_t size[2] = {640, 480};
            fwrite(size, 4, 2, f), fwrite(pixels, 4, 640 * 480, f), fclose(f);
            fprintf(times, "%05d %.4f\n", count, at - first);
        };
        start(quick ? 0 : seconds, 1e9);
        fclose(times);
        printf("%s: %d pictures\n", quick ? "quick" : "first", count);
    }
}

}  // namespace

int main(int argc, char** argv) {
    memset(memory, 0, kBytes);
    static painter::Painter the_chip(memory, kBytes, 4);
    chip = &the_chip;
    if (argc > 2) film(argv[1], atof(argv[2]));
    else test();
    for (const auto& [what, times] : chip->notes) printf("FAILED: %s, %u times\n", what.c_str(), times), ++failed;
    return failed != 0;
}

// The host program: what src/hw/main.cpp does on the console, without a console. It logs, checks the parts below it, draws
// the loading screen into memory, does what the options ask, and ends with a code (ExitCode in host.h).
//
// Until D05 there is no game in it. H02 replaces everything after the loading screen with the game's own loop.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gxb/pack.h"
#include "gxb_build_id.h"
#include "host/host.h"
#include "host/linux.h"
#include "math/gxb_math.h"
#include "port/splash_simple.h"

#if !defined(__SSE_MATH__) || defined(__SSE2__)
#error "float must use SSE and double x87, as in the Xbox build: -march=pentium3"
#endif

extern "C" int swprintf(wchar_t*, size_t, const wchar_t*, ...);
extern "C" size_t wcslen(const wchar_t*);

namespace {

using namespace gxb::host;

const char kUsageText[] =
    "galaxybox-host [options], done in the order given:\n"
    "  --root DIR          the folder that holds D/, E/ and so on (default: here)\n"
    "  --read PATH         log a file's size and hash; PATH as the Xbox has it, such as D:\\pack\\a.bin\n"
    "  --pack              start as the console does with D:\\GALAXY.GXP: open it, check all of it, say what is wrong\n"
    "  --pack-file PATH    log the size and hash of a file in the pack\n"
    "  --take POOL BYTES   take memory from a line of port/ledger.toml\n"
    "  --use-stack BYTES   use that much of the main stack\n"
    "  --overrun POOL      write one byte past a block, which the --asan build must catch\n"
    "  --exit CODE         end with this code\n";

int arg_count;
char** arg_values;

uint32_t hash(uint32_t so_far, const void* data, uint32_t bytes) {  // FNV-1a
    for (uint32_t i = 0; i < bytes; ++i) so_far = (so_far ^ static_cast<const uint8_t*>(data)[i]) * 16777619u;
    return so_far;
}
constexpr uint32_t kHashStart = 2166136261u;

// The console's settings (docs/toolchain.md, "Building Petari for x86"): doubles rounded to 53 bits after every x87
// operation, where Linux starts with 64; SSE as it starts on both, with denormals kept.
void set_float_mode() {
    uint16_t x87 = 0x027F;
    uint32_t sse = 0x1F80;
    __asm__ volatile("fldcw %0\n\tldmxcsr %1" : : "m"(x87), "m"(sse));
    volatile double one = 1.0, tiny = 0x1.002p-53;  // rounding to 64 bits first loses the end of `tiny`, then the tie goes down
    volatile double sum = one + tiny;
    if (sum != 0x1.0000000000001p0) {
        log_line("fpu: doubles are not rounded to 53 bits");
        quit(kFailed);
    }
    log_line("fpu: x87 %04x, mxcsr %04x", x87, static_cast<unsigned>(sse));
}

// src/math, built with Petari's own header here, called through ours.
void check_math() {
    const Vec v = {3.0f, 4.0f, 12.0f};
    Mtx m, inverse;
    PSMTXScale(m, 2.0f, 4.0f, 8.0f);
    if (PSVECMag(&v) != 13.0f || !PSMTXInverse(m, inverse) || inverse[0][0] != 0.5f || inverse[2][2] != 0.125f) {
        log_line("src/math is broken");
        quit(kFailed);
    }
    log_line("math works");
}

// One formatted text against what it must be, in 12 characters of room.
template <typename... Args>
void check_wide(int length, const wchar_t* expected, const wchar_t* format, Args... args) {
    wchar_t text[12];
    int got = swprintf(text, 12, format, args...);
    size_t i = 0;
    while (text[i] && text[i] == expected[i]) ++i;
    if (got == length && text[i] == expected[i] && wcslen(text) == i) return;
    log_line("16-bit text: got length %d, expected %d; first difference at %u", got, length, static_cast<unsigned>(i));
    quit(kFailed);
}

void check_wide_text() {
    check_wide(6, L"\x30DE\x30EA\x30AA 07", L"%ls %02d", L"\x30DE\x30EA\x30AA", 7);
    check_wide(10, L"ab  |  ab|", L"%-4s|%4ls|", "ab", L"ab");
    check_wide(7, L"-00042%", L"%06d%%", -42);
    check_wide(8, L"ff 1.50A", L"%x %.2f%c", 255u, 1.5, 'A');
    check_wide(-1, L"\x3042\x3042\x3042\x3042\x3042\x3042\x3042\x3042\x3042\x3042\x3042", L"%ls",
               L"\x3042\x3042\x3042\x3042\x3042\x3042\x3042\x3042\x3042\x3042\x3042\x3042");
    log_line("16-bit text works");
}

void draw_loading_screen() {
    constexpr uint32_t kWidth = 640, kHeight = 480, kBytes = kWidth * kHeight * 4;
    uint32_t* pixels = static_cast<uint32_t*>(pool_take("video", kBytes));
    gxb::splash_draw({pixels, kWidth, kHeight, kWidth * 4}, {"HOST BUILD", 1000, "v" GXB_BUILD_ID, 0, 64, nullptr});
    uint32_t drawn = 0;
    for (uint32_t i = 0; i < kWidth * kHeight; ++i) drawn += pixels[i] != 0xCDCDCDCD;
    log_line("loading screen: %u of %u pixels drawn", drawn, kWidth * kHeight);
    pool_give(pixels);
    if (drawn != kWidth * kHeight) quit(kFailed);
}

void read_file(const char* path) {
    int file = file_open(path);
    if (file < 0) {
        log_line("no file %s", path);
        quit(kNoFile);
    }
    uint32_t size = file_size(file), sum = kHashStart;
    constexpr uint32_t kChunk = 64 * 1024;
    void* buffer = pool_take("files", kChunk);
    for (uint32_t at = 0; at < size;) {
        int32_t got = file_read(file, buffer, at, kChunk);
        if (got <= 0) {
            log_line("can't read %s at %u", path, at);
            quit(kFailed);
        }
        sum = hash(sum, buffer, static_cast<uint32_t>(got));
        at += static_cast<uint32_t>(got);
    }
    pool_give(buffer);
    file_close(file);
    log_line("file %s: %u bytes, hash %08x", path, size, sum);
}

// The boot check without a screen: an error text is logged, and nobody is there to press A.
bool boot_failed;
void show_boot(const char*, int, const char* error) {
    if (!error) return;
    log_line("screen: %s", error);
    boot_failed = true;
}
unsigned press_quit() { return boot_failed ? GXB_BOOT_QUIT : 0; }

void check_pack() {
    const GxbBootScreen screen = {show_boot, press_quit, 1, 0, nullptr, nullptr};
    if (!gxb_boot_check(&screen)) quit(kFailed);
}

void read_pack_file(const char* path) {
    GxbPackFile file;
    if (!gxb_pack_is_open()) check_pack();
    if (!gxb_pack_find(path, &file)) {
        log_line("no file %s in the pack", path);
        quit(kNoFile);
    }
    void* buffer = pool_take("scene", file.size);
    gxb_pack_read_now(file.sector, 0, buffer, file.size);
    log_line("pack file %s: kind %u, %u bytes, hash %08x", path, file.kind, file.size, hash(kHashStart, buffer, file.size));
    pool_give(buffer);
}

// Goes down until `bytes` are used below `top`, and returns how many that were.
__attribute__((noinline)) uint32_t use_stack(const char* top, uint32_t bytes) {
    volatile char here[512];
    here[0] = 0;
    uint32_t used = static_cast<uint32_t>(top - const_cast<const char*>(here));
    if (used < bytes) used = use_stack(top, bytes);
    return used + static_cast<uint32_t>(here[0]);  // work left to do, so this can't become a loop
}

uint32_t number(const char* text) {
    char* end;
    unsigned long value = strtoul(text, &end, 0);
    if (!*text || *end) {
        log_line("not a number: %s", text);
        quit(kUsage);
    }
    return static_cast<uint32_t>(value);
}

void run() {
    log_open();
    set_float_mode();
    check_wide_text();
    check_math();
    draw_loading_screen();
    for (int i = 1; i < arg_count; ++i) {
        const char* option = arg_values[i];
        int left = arg_count - i - 1;
        if (!strcmp(option, "--root") && left >= 1) {
            ++i;  // done before the log was opened
        } else if (!strcmp(option, "--read") && left >= 1) {
            read_file(arg_values[++i]);
        } else if (!strcmp(option, "--pack")) {
            check_pack();
        } else if (!strcmp(option, "--pack-file") && left >= 1) {
            read_pack_file(arg_values[++i]);
        } else if (!strcmp(option, "--take") && left >= 2) {
            const char* id = arg_values[++i];
            uint32_t bytes = number(arg_values[++i]);
            pool_take(id, bytes);
            log_line("pool %s: %u of %u bytes used", id, pool_used(id), pool_budget(id));
        } else if (!strcmp(option, "--use-stack") && left >= 1) {
            uint32_t bytes = number(arg_values[++i]);
            char top = 0;
            log_line("stack: used %u bytes", use_stack(&top, bytes));
        } else if (!strcmp(option, "--overrun") && left >= 1) {
            volatile uint8_t* block = static_cast<uint8_t*>(pool_take(arg_values[++i], 100));
            block[100] = 1;
            log_line("the write past the block was not caught");
        } else if (!strcmp(option, "--exit") && left >= 1) {
            quit(static_cast<int>(number(arg_values[++i])));
        } else {
            log_line("bad option: %s", option);
            linux_write(1, kUsageText, sizeof kUsageText - 1);
            quit(kUsage);
        }
    }
    quit(kOk);
}

}  // namespace

int main(int argc, char** argv) {
    arg_count = argc;
    arg_values = argv;
    for (int i = 1; i + 1 < argc; ++i) {
        if (!strcmp(argv[i], "--root")) files_open(argv[i + 1]);
    }
#if __has_feature(address_sanitizer)
    run();  // it knows only the stack Linux gave us, and needs more of it
#else
    // The console's main stack is committed whole at this size, so running out has to show up here too.
    uint32_t stack = pool_budget("system.stack_main");
    char message[96];
    snprintf(message, sizeof message, "out of memory: stack system.stack_main, more than %u bytes used\n", stack);
    linux_run_on_stack(run, stack, message, kOutOfMemory);
#endif
    return kFailed;  // run() never returns
}

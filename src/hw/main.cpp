// First program (F02): boots, writes boot.log, sets 640x480, shows the U01 loading screen, answers the first pad.
//
// Everything here is a stand-in, kept small on purpose. Each "SEAM" names the card that replaces the block under it.
// Memory: two 640x480x32 color buffers (2,457,600 bytes) and a 512 KB push buffer, both allocated by Direct3D; no heap
// use of our own and no static array over 1 KB. Runs on the main thread only.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/pack.h"
#include "gxb/watchdog.h"
#include "gxb_build_id.h"
#include "nv2a/device.h"
#include "nv2a/gfx_test.h"
#include "port/splash_simple.h"

#ifndef GXB_GFX_TEST
#define GXB_GFX_TEST 0
#endif
constexpr bool kDraws = GXB_GFX_TEST || GXB_START_GAME;  // the GX layer's driver runs, so it gets its buffers

namespace {

uint32_t time_ms() { return static_cast<uint32_t>(gxb_time_ns() / 1000000u); }

}  // namespace

// Every stub in src/sdk/stubs.cpp calls this the first time it runs.
extern "C" void gxb_log_stub(const char* name) { gxb_log("stub: %s", name); }

namespace {

// --- memory --------------------------------------------------------------------------------------
// The kernel's own figures. On a 128 MB console they include what gxb_mem_hold() took; gxb_mem_report() leaves that out.
void log_memory(const char* when) {
    MM_STATISTICS stats = {};
    stats.Length = sizeof stats;
    if (MmQueryStatistics(&stats) < 0) return;
    gxb_log("memory %s: %lu KB total, %lu KB free, image %lu KB, stacks %lu KB, pool %lu KB, cache %lu KB", when,
             stats.TotalPhysicalPages * 4, stats.AvailablePages * 4, stats.ImagePagesCommitted * 4,
             stats.StackPagesCommitted * 4, stats.PoolPagesCommitted * 4, stats.CachePagesCommitted * 4);
}

// --- SEAM S08: video -----------------------------------------------------------------------------
IDirect3DDevice8* device;
char video_text[32] = "NO VIDEO";
UINT refresh_hz;

// Runs in the vertical blank interrupt: no floating point, no file access.
void __cdecl on_vertical_blank(D3DVBLANKDATA* data) { gxb_clock_vblank(data->VBlank); }

// The best 640x480 mode this cable and these dashboard settings allow: progressive over interlaced, then 60 Hz.
// Never a bigger size. Widescreen output is S08's.
bool pick_mode(IDirect3D8* d3d, D3DDISPLAYMODE& best) {
    int best_score = -1;
    UINT count = d3d->GetAdapterModeCount(D3DADAPTER_DEFAULT);
    for (UINT i = 0; i < count; ++i) {
        D3DDISPLAYMODE mode;
        if (FAILED(d3d->EnumAdapterModes(D3DADAPTER_DEFAULT, i, &mode)) || mode.Width != 640 || mode.Height != 480) continue;
        if (mode.Flags & (D3DPRESENTFLAG_WIDESCREEN | D3DPRESENTFLAG_FIELD | D3DPRESENTFLAG_10X11PIXELASPECTRATIO)) continue;
        int score = (mode.Flags & D3DPRESENTFLAG_PROGRESSIVE ? 2 : 0) + (mode.RefreshRate == 60 ? 1 : 0);
        if (score <= best_score) continue;
        best_score = score;
        best = mode;
    }
    return best_score >= 0;
}

bool open_video() {
    gxb_log("video: cable %lu, standard %lu, dashboard flags %02lx", XGetAVPack(), XGetVideoStandard(), XGetVideoFlags());
    // Direct3D's defaults, written out so the ledger can see them. nv2a::device_wanted() has the real size.
    // GXB_POOL("push", 512 * 1024)
    Direct3D_SetPushBufferSize(512 * 1024, 32 * 1024);
    IDirect3D8* d3d = Direct3DCreate8(D3D_SDK_VERSION);
    D3DDISPLAYMODE mode;
    if (!d3d || !pick_mode(d3d, mode)) {
        gxb_log("video: no 640x480 mode");
        return false;
    }
    D3DPRESENT_PARAMETERS want = {};
    want.BackBufferWidth = mode.Width;
    want.BackBufferHeight = mode.Height;
    want.BackBufferFormat = D3DFMT_LIN_X8R8G8B8;
    want.BackBufferCount = 1;
    want.SwapEffect = D3DSWAPEFFECT_DISCARD;
    want.FullScreen_RefreshRateInHz = mode.RefreshRate;
    want.FullScreen_PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    want.Flags = mode.Flags;
    if (kDraws) gxb::nv2a::device_wanted(&want);
    // GXB_POOL("video", 2 * 640 * 480 * 4)
    HRESULT result = d3d->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, D3DCREATE_HARDWARE_VERTEXPROCESSING, &want, &device);
    if (FAILED(result)) {
        gxb_log("video: CreateDevice failed, %08lx", static_cast<ULONG>(result));
        device = nullptr;
        return false;
    }
    gxb_mem_note("push", "push buffer", kDraws ? gxb::nv2a::kPushBytes : 512 * 1024);
    gxb_mem_note("video", kDraws ? "two color buffers and depth" : "two color buffers", (kDraws ? 3 : 2) * 640 * 480 * 4);
    snprintf(video_text, sizeof video_text, "480%c %u Hz", mode.Flags & D3DPRESENTFLAG_PROGRESSIVE ? 'p' : 'i',
             mode.RefreshRate);
    refresh_hz = mode.RefreshRate;
    device->SetVerticalBlankCallback(on_vertical_blank);
    gxb_log("video: 640x%s, 32-bit, mode flags %03lx", video_text, mode.Flags);
    return true;
}

gxb::SplashState screen = {"", 0, "v" GXB_BUILD_ID, 0, 0, nullptr};

gxb::SplashTarget pictures[2];  // where Direct3D's two color buffers are

// Draws the loading screen and waits until it is showing. Returns the CPU time spent drawing, in microseconds.
uint32_t show_screen() {
    IDirect3DSurface8* back = nullptr;
    device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back);
    D3DLOCKED_RECT locked;
    back->LockRect(&locked, nullptr, 0);
    uint64_t start = gxb_time_ns();
    gxb::SplashTarget picture = {static_cast<uint32_t*>(locked.pBits), 640, 480, static_cast<uint32_t>(locked.Pitch)};
    if (picture.pixels != pictures[0].pixels) {
        pictures[1] = pictures[0];
        pictures[0] = picture;
    }
    gxb::splash_draw(picture, screen);
    uint32_t took = static_cast<uint32_t>((gxb_time_ns() - start) / 1000u);
    back->UnlockRect();
    back->Release();
    device->Present(nullptr, nullptr, nullptr, nullptr);
    // The CPU draws the next picture, so wait until this buffer swap has really happened.
    device->BlockUntilVerticalBlank();
    gxb_watchdog_frame();
    gxb_clock_check_display(refresh_hz, gxb_log);
    return took;
}

// Memory ran out, maybe in the middle of a Direct3D call: writes the message into both buffers with the CPU, so whichever is
// showing has it, and calls nothing.
void show_error(const char* text) {
    screen.error = text;
    for (const gxb::SplashTarget& picture : pictures) {
        if (picture.pixels) gxb::splash_draw(picture, screen);
    }
}

// Shows a boot step long enough to read, with the bar moving up to it.
void show_step(const char* text, int32_t progress) {
    int32_t from = screen.progress;
    screen.step = text;
    uint32_t start = time_ms(), passed;
    while ((passed = time_ms() - start) < 800) {
        screen.progress = from + (progress - from) * static_cast<int32_t>(passed < 400 ? passed : 400) / 400;
        show_screen();
    }
    screen.progress = progress;
}

// --- SEAM I01: pad -------------------------------------------------------------------------------
enum : uint32_t {
    PAD_A = 1u << 16, PAD_BLACK = PAD_A << XINPUT_GAMEPAD_BLACK, PAD_L = PAD_A << XINPUT_GAMEPAD_LEFT_TRIGGER,
    PAD_R = PAD_A << XINPUT_GAMEPAD_RIGHT_TRIGGER, PAD_QUIT = PAD_L | PAD_R | PAD_BLACK | XINPUT_GAMEPAD_BACK,
};
const char* const kButtonNames[24] = {
    "UP", "DOWN", "LEFT", "RIGHT", "START", "BACK", "L-STICK", "R-STICK", "", "", "", "", "", "", "", "",
    "A", "B", "X", "Y", "BLACK", "WHITE", "L", "R",
};

HANDLE pad;
DWORD pad_port;

// Buttons held on the first pad found: the pad's own bits, then the eight pressure buttons from bit 16.
// False when there is no pad.
bool read_pad(uint32_t& held, XINPUT_GAMEPAD& state) {
    held = 0;
    DWORD ports = XGetDevices(XDEVICE_TYPE_GAMEPAD);
    XINPUT_STATE now;
    if (pad && (!(ports & (1u << pad_port)) || XInputGetState(pad, &now) != ERROR_SUCCESS)) {
        XInputClose(pad);
        pad = nullptr;
        gxb_log("pad: port %lu unplugged", pad_port + 1);
        return false;
    }
    if (!pad) {
        for (pad_port = 0; pad_port < 4 && !(ports & (1u << pad_port)); ++pad_port) {}
        if (pad_port == 4) return false;
        pad = XInputOpen(XDEVICE_TYPE_GAMEPAD, pad_port, XDEVICE_NO_SLOT, nullptr);
        if (!pad) return false;
        gxb_log("pad: found in port %lu", pad_port + 1);
        if (XInputGetState(pad, &now) != ERROR_SUCCESS) return false;
    }
    state = now.Gamepad;
    held = state.wButtons & 0xFFu;
    for (int i = 0; i < 8; ++i) {
        if (state.bAnalogButtons[i] > 64) held |= PAD_A << i;
    }
    return true;
}

// Asked by the watchdog after a hang or a crash, so it only reads what is there.
int quit_held() {
    XINPUT_STATE now;
    if (!pad || XInputGetState(pad, &now) != ERROR_SUCCESS) return 0;
    const BYTE* analog = now.Gamepad.bAnalogButtons;
    return (now.Gamepad.wButtons & XINPUT_GAMEPAD_BACK) && analog[XINPUT_GAMEPAD_LEFT_TRIGGER] > 64 &&
           analog[XINPUT_GAMEPAD_RIGHT_TRIGGER] > 64 && analog[XINPUT_GAMEPAD_BLACK] > 64;
}

void name_buttons(uint32_t held, char* out, size_t size) {
    out[0] = '\0';
    for (int i = 0; i < 24; ++i) {
        if (!(held & (1u << i))) continue;
        size_t used = strlen(out);
        snprintf(out + used, size - used, used ? " %s" : "%s", kButtonNames[i]);
    }
}

// --- the pack: the screen and buttons of src/port/boot_check.cpp ---
void show_boot(const char* step, int progress, const char* error) {
    screen.step = step;
    screen.progress = progress;
    screen.error = error;
    show_screen();
}

unsigned boot_buttons() {
    uint32_t held;
    XINPUT_GAMEPAD state;
    if (!read_pad(held, state)) return 0;
    const uint32_t check = PAD_L | PAD_R | PAD_A << XINPUT_GAMEPAD_Y;
    return (held & PAD_A ? GXB_BOOT_A : 0) | (held & PAD_A << XINPUT_GAMEPAD_B ? GXB_BOOT_B : 0) |
           ((held & check) == check ? GXB_BOOT_CHECK : 0) | ((held & PAD_QUIT) == PAD_QUIT ? GXB_BOOT_QUIT : 0);
}

[[noreturn]] void quit_to_dashboard(const char* why) {
    gxb_log("quit: %s", why);
    gxb_watchdog_stop();
    XLaunchNewImageA(nullptr, nullptr);
    HalReturnToFirmware(HalQuickRebootRoutine);  // only if the line above failed
}

// The graphics test asks once a frame how many pages to move by.
int test_input() {
    static uint32_t seen;
    uint32_t held;
    XINPUT_GAMEPAD state;
    read_pad(held, state);
    if ((held & PAD_QUIT) == PAD_QUIT) quit_to_dashboard("L + R + Back + Black");
    uint32_t pressed = held & ~seen;
    seen = held;
    return pressed & (PAD_A | XINPUT_GAMEPAD_DPAD_RIGHT) ? 1 : pressed & XINPUT_GAMEPAD_DPAD_LEFT ? -1 : 0;
}

// The screen Gabe looks at. The bar fills once every 10 seconds by our clock, so a wrong clock can be seen with a watch.
[[noreturn]] void live_screen() {
    char text[160];
    uint32_t seen = 0, logged = 0, frames = 0, slowest = 0;
    uint32_t start = time_ms();
    screen.step = text;
    for (;;) {
        uint32_t held;
        XINPUT_GAMEPAD state;
        bool found = read_pad(held, state);
        if ((held & PAD_QUIT) == PAD_QUIT) quit_to_dashboard("L + R + Back + Black");
#if GXB_CRASH_TEST
        // Hold WHITE and press another button. In the order of kButtonNames, without the sticks.
        static const uint32_t tests[] = {PAD_A, PAD_A << XINPUT_GAMEPAD_B, PAD_A << XINPUT_GAMEPAD_X, PAD_A << XINPUT_GAMEPAD_Y,
                                         PAD_BLACK, XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_DOWN,
                                         XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT, XINPUT_GAMEPAD_BACK};
        for (int i = 0; i < 11; ++i) {
            if ((held & PAD_A << XINPUT_GAMEPAD_WHITE) && (held & tests[i])) gxb_crash_test(i);
        }
#endif
        name_buttons(held, text, sizeof text);
        if ((held & ~seen) && logged < 100) {
            ++logged;
            gxb_log("pad: %s, sticks %d %d %d %d", text, state.sThumbLX, state.sThumbLY, state.sThumbRX, state.sThumbRY);
        }
        seen = held;
        if (!found) {
            snprintf(text, sizeof text, "PLUG IN A CONTROLLER");
        } else if (!held) {
            snprintf(text, sizeof text, "IT WORKS. PRESS ANY BUTTON.\nL + R + BACK + BLACK QUITS");
        }
        uint32_t passed = time_ms() - start;
        screen.progress = static_cast<int32_t>(passed % 10000 / 10);
        uint32_t took = show_screen();
        if (took > slowest) slowest = took;
        // The display runs from its own crystal, so frames against our clock says whether the clock is right.
        if (++frames == 600) {
            passed = time_ms() - start;
            gxb_log("clock: 600 frames in %lu ms, slowest draw %lu us", static_cast<ULONG>(passed), static_cast<ULONG>(slowest));
            log_memory("running");
        }
    }
}

}  // namespace

// The game's main(), from Petari, and its constructors, from cmake/ctors.cpp.
void gxbGameMain();
extern "C" void gxb_run_game_ctors();

static void run(void*) {
    gxb_float_mode_set();
    const bool logging = gxb_log_open();
    gxb_watchdog_start();
    gxb_watchdog_reset_buttons(quit_held);
    // Before anything else allocates. The code repair right after borrows 72 KB, which then comes from below 64 MB as well.
    gxb_mem_show(show_error);
    screen.memory_mb = gxb_mem_hold();
    gxb_mem_note("system.stack_watchdog", "watchdog", 16 * 1024);
#if GXB_DEBUG
    const bool clock_test = GetFileAttributesA("D:\\clocktest.txt") != INVALID_FILE_ATTRIBUTES;
    if (clock_test) gxb_code_test_patch(gxb_log);
#endif
    gxb_code_repair(gxb_log);
    GxbSpeed speed;
    gxb_clock_start(gxb_log, &speed);
    screen.cpu_mhz = (speed.cpu_khz + 500) / 1000;
#if GXB_DEBUG
    if (clock_test) {
        gxb_clock_test_skew(120);
        gxb_log("clock: TEST, made to run 20%% fast");
    }
#endif
    gxb_log("kernel %u.%u.%u.%u, hardware flags %08lx, GPU revision %02x", XboxKrnlVersion.Major, XboxKrnlVersion.Minor,
             XboxKrnlVersion.Build, XboxKrnlVersion.Qfe & 0x7FFFu, XboxHardwareInfo.Flags, XboxHardwareInfo.GpuRevision);
    log_memory("at start");

    XDEVICE_PREALLOC_TYPE pads = {XDEVICE_TYPE_GAMEPAD, 4};
    XInitDevices(1, &pads);

    if (!open_video()) {
        Sleep(3000);
        quit_to_dashboard("no video mode");
    }
    log_memory("with video");
    if (!gxb_float_mode_ok()) {
        gxb_log("fpu: Direct3D changed the rounding mode, set back");
        gxb_float_mode_set();
    }

    char text[64];
    show_step(logging ? "LOG FILE OPEN" : "NO LOG FILE: DISK NOT WRITABLE", 200);
    snprintf(text, sizeof text, "KERNEL %u.%u.%u", XboxKrnlVersion.Major, XboxKrnlVersion.Minor, XboxKrnlVersion.Build);
    show_step(text, 400);
    snprintf(text, sizeof text, "VIDEO %s", video_text);
    show_step(text, 600);
    uint32_t held;
    XINPUT_GAMEPAD state;
    show_step(read_pad(held, state) ? "CONTROLLER FOUND" : "NO CONTROLLER YET", 800);
    show_step("READY", 1000);
    if (GXB_CACHE_TEST) {
        gxb_watchdog_loading(1);  // it draws without telling the watchdog
        gxb_mem_cache_test(device, gxb_time_ns);
        gxb_watchdog_loading(0);
    }
    if (GXB_GFX_TEST) {  // after the cache test, which borrows the memory of the vertex ring
        gxb_mem_note("system.stack_log", "log writer", 16 * 1024);
        gxb_log_start_writer();
        gxb::nv2a::test_run(test_input);
        quit_to_dashboard("the graphics test could not start");
    }
    if (!gxb_mem_arena_open()) gxb_log("the game's memory isn't there: it can't be started");
    const GxbBootScreen boot = {show_boot, boot_buttons, GXB_START_GAME};
    if (!gxb_boot_check(&boot)) quit_to_dashboard("the pack can't be used");
    screen.error = nullptr;
    gxb_mem_report();
    gxb_log("boot steps done");
    if (GXB_START_GAME) {
        // Not in normal builds: most of the SDK is still stubs (src/sdk/stubs.cpp). See CMakeLists.txt.
        // Lines go on waiting for the disk, so the last one before a freeze is there. Until S08 counts the game's pictures,
        // 60 seconds after this the watchdog writes down where every thread is.
        gxb_watchdog_loading(1);
        gxb_log("starting the game");
        gxb::nv2a::device_start(gxb::nv2a::kCopiesMost);
        gxb_run_game_ctors();
        gxbGameMain();
        quit_to_dashboard("the game ended");
    }
    gxb_mem_note("system.stack_log", "log writer", 16 * 1024);
    gxb_log_start_writer();
    live_screen();
}

int main() { gxb_crash_guard(run, nullptr, "main"); }

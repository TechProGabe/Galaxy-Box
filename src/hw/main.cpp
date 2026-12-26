// First program (F02): boots, writes boot.log, sets 640x480, shows the U01 loading screen, answers the first pad.
//
// Everything here is a stand-in, kept small on purpose. Each "SEAM" names the card that replaces the block under it.
// Memory: two 640x480x32 color buffers (2,457,600 bytes) and a 512 KB push buffer, both allocated by Direct3D; no heap
// use of our own and no static array over 1 KB. Runs on the main thread only.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <xtl.h>
#include <xboxkrnl/xboxkrnl.h>

#include "gxb/clock.h"
#include "gxb_build_id.h"
#include "port/splash_simple.h"

namespace {

uint32_t time_ms() { return static_cast<uint32_t>(gxb_time_ns() / 1000000u); }

// --- SEAM S01: log -------------------------------------------------------------------------------
// S01 also adds the crash and hang handlers. Until then a crash leaves boot.log ending at the last step reached.
#define GXB_DATA_DIR "E:\\UDATA\\" GXB_TITLE_ID_TEXT

HANDLE log_file = INVALID_HANDLE_VALUE;
uint32_t log_start_ms;

// One line, on the disk before this returns, so it survives a crash right after.
__attribute__((format(printf, 1, 2))) void log_line(const char* format, ...) {
    char line[256];
    uint32_t ms = time_ms() - log_start_ms;
    int used = snprintf(line, sizeof line, "%6u.%03u ", static_cast<unsigned>(ms / 1000), static_cast<unsigned>(ms % 1000));
    va_list args;
    va_start(args, format);
    int text = vsnprintf(line + used, sizeof line - used - 2, format, args);
    va_end(args);
    int room = static_cast<int>(sizeof line) - used - 3;
    used += text < 0 ? 0 : text > room ? room : text;
    line[used++] = '\r';
    line[used++] = '\n';
    if (log_file == INVALID_HANDLE_VALUE) return;
    DWORD written;
    WriteFile(log_file, line, static_cast<DWORD>(used), &written, nullptr);
    FlushFileBuffers(log_file);
}

}  // namespace

// Every stub in src/sdk/stubs.cpp calls this the first time it runs.
extern "C" void gxb_log_stub(const char* name) { log_line("stub: %s", name); }

namespace {

NTSTATUS mount_e() {
    char link[] = "\\??\\E:", device[] = "\\Device\\Harddisk0\\Partition1";
    OBJECT_STRING link_name, device_name;
    RtlInitAnsiString(&link_name, link);
    RtlInitAnsiString(&device_name, device);
    return IoCreateSymbolicLink(&link_name, &device_name);
}

// Opens boot.log in our folder on E:, or beside default.xbe if that can't be written.
void open_log() {
    log_start_ms = time_ms();
    NTSTATUS mounted = mount_e();
    CreateDirectoryA("E:\\UDATA", nullptr);
    CreateDirectoryA(GXB_DATA_DIR, nullptr);
    DeleteFileA(GXB_DATA_DIR "\\boot_prev.log");
    MoveFileA(GXB_DATA_DIR "\\boot.log", GXB_DATA_DIR "\\boot_prev.log");
    log_file = CreateFileA(GXB_DATA_DIR "\\boot.log", GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD error = GetLastError();
    bool on_e = log_file != INVALID_HANDLE_VALUE;
    if (!on_e) {
        log_file = CreateFileA("D:\\boot.log", GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    log_line("Galaxy-Box %s, title %s", GXB_BUILD_ID, GXB_TITLE_ID_TEXT);
    SYSTEMTIME now;
    GetLocalTime(&now);
    log_line("console date %04u-%02u-%02u %02u:%02u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute);
    if (!on_e) log_line("can't write to " GXB_DATA_DIR ": error %lu, mount %08lx", error, static_cast<ULONG>(mounted));
}

// --- SEAM S03: memory ----------------------------------------------------------------------------
// S03 takes and holds everything above 64 MB. This only reports what the kernel gives us.
uint32_t log_memory(const char* when) {
    MM_STATISTICS stats = {};
    stats.Length = sizeof stats;
    if (MmQueryStatistics(&stats) < 0) return 0;
    log_line("memory %s: %lu KB total, %lu KB free, image %lu KB, stacks %lu KB, pool %lu KB, cache %lu KB", when,
             stats.TotalPhysicalPages * 4, stats.AvailablePages * 4, stats.ImagePagesCommitted * 4,
             stats.StackPagesCommitted * 4, stats.PoolPagesCommitted * 4, stats.CachePagesCommitted * 4);
    return stats.TotalPhysicalPages / 256;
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
    log_line("video: cable %lu, standard %lu, dashboard flags %02lx", XGetAVPack(), XGetVideoStandard(), XGetVideoFlags());
    // Direct3D's defaults, written out so the ledger can see them. G03 sets the real size.
    // GXB_POOL("push", 512 * 1024)
    Direct3D_SetPushBufferSize(512 * 1024, 32 * 1024);
    IDirect3D8* d3d = Direct3DCreate8(D3D_SDK_VERSION);
    D3DDISPLAYMODE mode;
    if (!d3d || !pick_mode(d3d, mode)) {
        log_line("video: no 640x480 mode");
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
    // GXB_POOL("video", 2 * 640 * 480 * 4)
    HRESULT result = d3d->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, D3DCREATE_HARDWARE_VERTEXPROCESSING, &want, &device);
    if (FAILED(result)) {
        log_line("video: CreateDevice failed, %08lx", static_cast<ULONG>(result));
        device = nullptr;
        return false;
    }
    snprintf(video_text, sizeof video_text, "480%c %u Hz", mode.Flags & D3DPRESENTFLAG_PROGRESSIVE ? 'p' : 'i',
             mode.RefreshRate);
    refresh_hz = mode.RefreshRate;
    device->SetVerticalBlankCallback(on_vertical_blank);
    log_line("video: 640x%s, 32-bit, mode flags %03lx", video_text, mode.Flags);
    return true;
}

gxb::SplashState screen = {"", 0, "v" GXB_BUILD_ID, 0, 0, nullptr};

// Draws the loading screen and waits until it is showing. Returns the CPU time spent drawing, in microseconds.
uint32_t show_screen() {
    IDirect3DSurface8* back = nullptr;
    device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back);
    D3DLOCKED_RECT locked;
    back->LockRect(&locked, nullptr, 0);
    uint64_t start = gxb_time_ns();
    gxb::splash_draw({static_cast<uint32_t*>(locked.pBits), 640, 480, static_cast<uint32_t>(locked.Pitch)}, screen);
    uint32_t took = static_cast<uint32_t>((gxb_time_ns() - start) / 1000u);
    back->UnlockRect();
    back->Release();
    device->Present(nullptr, nullptr, nullptr, nullptr);
    // The CPU draws the next picture, so wait until this buffer swap has really happened.
    device->BlockUntilVerticalBlank();
    gxb_clock_check_display(refresh_hz, log_line);
    return took;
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
        log_line("pad: port %lu unplugged", pad_port + 1);
        return false;
    }
    if (!pad) {
        for (pad_port = 0; pad_port < 4 && !(ports & (1u << pad_port)); ++pad_port) {}
        if (pad_port == 4) return false;
        pad = XInputOpen(XDEVICE_TYPE_GAMEPAD, pad_port, XDEVICE_NO_SLOT, nullptr);
        if (!pad) return false;
        log_line("pad: found in port %lu", pad_port + 1);
        if (XInputGetState(pad, &now) != ERROR_SUCCESS) return false;
    }
    state = now.Gamepad;
    held = state.wButtons & 0xFFu;
    for (int i = 0; i < 8; ++i) {
        if (state.bAnalogButtons[i] > 64) held |= PAD_A << i;
    }
    return true;
}

void name_buttons(uint32_t held, char* out, size_t size) {
    out[0] = '\0';
    for (int i = 0; i < 24; ++i) {
        if (!(held & (1u << i))) continue;
        size_t used = strlen(out);
        snprintf(out + used, size - used, used ? " %s" : "%s", kButtonNames[i]);
    }
}

[[noreturn]] void quit_to_dashboard(const char* why) {
    log_line("quit: %s", why);
    if (log_file != INVALID_HANDLE_VALUE) CloseHandle(log_file);
    XLaunchNewImageA(nullptr, nullptr);
    HalReturnToFirmware(HalQuickRebootRoutine);  // only if the line above failed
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
        name_buttons(held, text, sizeof text);
        if ((held & ~seen) && logged < 100) {
            ++logged;
            log_line("pad: %s, sticks %d %d %d %d", text, state.sThumbLX, state.sThumbLY, state.sThumbRX, state.sThumbRY);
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
            log_line("clock: 600 frames in %lu ms, slowest draw %lu us", static_cast<ULONG>(passed), static_cast<ULONG>(slowest));
            log_memory("running");
        }
    }
}

}  // namespace

// The game's main(), from Petari, and its constructors, from cmake/ctors.cpp.
void gxbGameMain();
extern "C" void gxb_run_game_ctors();

int main() {
    gxb_float_mode_set();
    open_log();
#if GXB_DEBUG
    const bool clock_test = GetFileAttributesA("D:\\clocktest.txt") != INVALID_FILE_ATTRIBUTES;
    if (clock_test) gxb_code_test_patch(log_line);
#endif
    gxb_code_repair(log_line);
    GxbSpeed speed;
    gxb_clock_start(log_line, &speed);
    screen.cpu_mhz = (speed.cpu_khz + 500) / 1000;
#if GXB_DEBUG
    if (clock_test) {
        gxb_clock_test_skew(120);
        log_line("clock: TEST, made to run 20%% fast");
    }
#endif
    log_line("kernel %u.%u.%u.%u, hardware flags %08lx, GPU revision %02x", XboxKrnlVersion.Major, XboxKrnlVersion.Minor,
             XboxKrnlVersion.Build, XboxKrnlVersion.Qfe & 0x7FFFu, XboxHardwareInfo.Flags, XboxHardwareInfo.GpuRevision);
    screen.memory_mb = log_memory("at start");

    XDEVICE_PREALLOC_TYPE pads = {XDEVICE_TYPE_GAMEPAD, 4};
    XInitDevices(1, &pads);

    if (!open_video()) {
        Sleep(3000);
        quit_to_dashboard("no video mode");
    }
    log_memory("with video");
    if (!gxb_float_mode_ok()) {
        log_line("fpu: Direct3D changed the rounding mode, set back");
        gxb_float_mode_set();
    }

    char text[64];
    show_step(log_file != INVALID_HANDLE_VALUE ? "LOG FILE OPEN" : "NO LOG FILE: DISK NOT WRITABLE", 200);
    snprintf(text, sizeof text, "KERNEL %u.%u.%u", XboxKrnlVersion.Major, XboxKrnlVersion.Minor, XboxKrnlVersion.Build);
    show_step(text, 400);
    snprintf(text, sizeof text, "VIDEO %s", video_text);
    show_step(text, 600);
    uint32_t held;
    XINPUT_GAMEPAD state;
    show_step(read_pad(held, state) ? "CONTROLLER FOUND" : "NO CONTROLLER YET", 800);
    show_step("READY", 1000);
    log_line("boot steps done");
    if (GXB_START_GAME) {
        // Not in normal builds: most of the SDK is still stubs (src/sdk/stubs.cpp). See CMakeLists.txt.
        log_line("starting the game");
        gxb_run_game_ctors();
        gxbGameMain();
        quit_to_dashboard("the game ended");
    }
    live_screen();
}

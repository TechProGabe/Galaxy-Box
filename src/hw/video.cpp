// The screen (S08): picks the mode, makes the one Direct3D device, counts vertical blanks, and hands the screen from the loading
// screen to the game. The game's pictures are flipped by src/nv2a/, and src/port/frame.cpp says when.
//
// The device is made once. The loading screen draws into its color buffers with the CPU, the game with the GPU, and the
// loading screen stays up until the game's first picture replaces it.
//
// Memory: two 640x480x32 color buffers, with `draws` a depth buffer of the same size, and the push buffer; all from Direct3D.
#include "hw/video.h"

#include <stdio.h>
#include <string.h>

#include <xboxkrnl/xboxkrnl.h>

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/settings.h"
#include "gxb/video.h"
#include "gxb/video_core.h"
#include "gxb/watchdog.h"
#include "hw/gpu_error.h"
#include "nv2a/device.h"
#include "sdk/gx/backend.h"

namespace gxb::video {

IDirect3DDevice8* device;
char text[32] = "NO VIDEO";
Picture pictures[2];

namespace {

constexpr int kWidth = 640, kHeight = 480;

GxbVideo screen = {kWidth, kHeight, 0, 0, 0};
core::Wish wish;
int game_width = kWidth, game_height = 456;
core::Area area = {0, 12, kWidth, 456};  // where the game's picture goes
bool placed, borders = true;             // the game said its size; what is beside the picture has to be made black
bool game_shown, black;
bool focus;                              // the TV signal comes from the Focus chip

// Written by the interrupt.
volatile unsigned blanks;
void (*volatile on_blank)(int);
volatile int on_blank_arg;
unsigned since_flip;
volatile unsigned shown[4];

// Runs in the vertical blank interrupt: it counts, and nothing else. No floating point, no waiting, no OS call.
GXB_INTEGER_ONLY void __cdecl on_vertical_blank(D3DVBLANKDATA* data) {
    gxb_clock_vblank(data->VBlank);
#if GXB_GFX_TEST
    gxb_gpu_error_blank();
#endif
    blanks = blanks + 1;
    ++since_flip;
    if (data->Flags & D3DVBLANK_SWAPDONE) {
        const unsigned kind = since_flip < 4 ? since_flip - 1 : 3;
        shown[kind] = shown[kind] + 1;
        since_flip = 0;
    }
    if (on_blank) on_blank(on_blank_arg);
}

// Direct3D only offers what the cable and the dashboard's settings allow, so no setting of ours can ask for more.
bool pick_mode(IDirect3D8* d3d, D3DDISPLAYMODE& best, bool wide, bool interlaced) {
    int best_score = -1;
    const UINT count = d3d->GetAdapterModeCount(D3DADAPTER_DEFAULT);
    for (UINT i = 0; i < count; ++i) {
        D3DDISPLAYMODE mode;
        if (FAILED(d3d->EnumAdapterModes(D3DADAPTER_DEFAULT, i, &mode))) continue;
        const int score = core::mode_score({mode.Width, mode.Height, mode.RefreshRate, (mode.Flags & D3DPRESENTFLAG_PROGRESSIVE) != 0,
                                            (mode.Flags & D3DPRESENTFLAG_WIDESCREEN) != 0,
                                            (mode.Flags & (D3DPRESENTFLAG_FIELD | D3DPRESENTFLAG_10X11PIXELASPECTRATIO)) != 0},
                                           wide, interlaced);
        if (score <= best_score) continue;
        best_score = score;
        best = mode;
    }
    return best_score >= 0;
}

void place() {
    area = core::picture_area(game_width, game_height, wish, screen.progressive, screen.wide, focus);
    borders = true;
    if (!placed) return;
    gxb::gx::gx_set_target(gxb::gx::Target{static_cast<float>(area.x), static_cast<float>(area.y), static_cast<float>(area.width) / game_width,
                                           static_cast<float>(area.height) / game_height, kWidth, kHeight, 16777215.0f, 0});
    gxb_log("video: the game's %d x %d at %d, %d in %d x %d", game_width, game_height, area.x, area.y, area.width, area.height);
}

// The GPU may be drawing, but never there.
void blacken_borders() {
    for (const Picture& picture : pictures) {
        if (!picture.pixels) continue;
        for (int y = 0; y < kHeight; ++y) {
            uint32_t* const row = reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(picture.pixels) + static_cast<uint32_t>(y) * picture.pitch);
            const bool beside = y >= area.y && y < area.y + area.height;
            const int left = beside ? area.x : kWidth, right = beside ? area.x + area.width : kWidth;
            memset(row, 0, static_cast<size_t>(left) * 4);
            memset(row + right, 0, static_cast<size_t>(kWidth - right) * 4);
        }
    }
}

// Which chip makes the TV's signal: the picture's width there depends on it (gxb/video_core.h). An address where nothing answers is an
// error and no more. The 1.6's chip is not asked.
const char* encoder() {
    ULONG value;
    focus = false;
    if (HalReadSMBusValue(0x8A, 0, FALSE, &value) >= 0) return "Conexant";
    if (HalReadSMBusValue(0xD4, 0, FALSE, &value) >= 0) return focus = true, "Focus";
    return "neither Conexant nor Focus";
}

bool make_device(IDirect3D8* d3d, const D3DDISPLAYMODE& mode, bool draws) {
    D3DPRESENT_PARAMETERS want = {};
    want.BackBufferWidth = mode.Width;
    want.BackBufferHeight = mode.Height;
    want.BackBufferFormat = D3DFMT_LIN_X8R8G8B8;
    want.BackBufferCount = 1;
    want.SwapEffect = D3DSWAPEFFECT_DISCARD;
    want.FullScreen_RefreshRateInHz = mode.RefreshRate;
    want.FullScreen_PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    want.Flags = mode.Flags;
    if (draws) nv2a::device_wanted(&want);
    // GXB_POOL("video", 2 * 640 * 480 * 4)
    const HRESULT result = d3d->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, D3DCREATE_HARDWARE_VERTEXPROCESSING, &want, &device);
    if (SUCCEEDED(result)) return true;
    gxb_log("video: CreateDevice failed, %08lx, mode flags %03lx", static_cast<ULONG>(result), mode.Flags);
    device = nullptr;
    return false;
}

void ramp(DWORD flags, bool dark) {
    D3DGAMMARAMP colors;
    for (int i = 0; i < 256; ++i) colors.red[i] = colors.green[i] = colors.blue[i] = static_cast<BYTE>(dark ? 0 : i);
    D3DDevice_SetGammaRamp(flags, &colors);
}

}  // namespace

// The table turns 0 to 255 of red, green and blue into what goes to the TV's chip. VGA's registers for it are in the chip's own at 0x6813C0:
// 3C7 takes the number to read from, 3C9 gives red, green and blue in turn (nouveau's NV_PRMDIO_*). 0x680600 says how the table is used.
void describe_table(char (&to)[80]) {
    volatile uint8_t* const dac = reinterpret_cast<volatile uint8_t*>(0xFD6813C0u);
    dac[7] = 0;
    int differ = 0, most = 0, quarter[3] = {};
    for (int i = 0; i < 256; ++i) {
        for (int c = 0; c < 3; ++c) {
            const int v = dac[9], off = v > i ? v - i : i - v;
            differ += off != 0;
            if (off > most) most = off;
            if (c == 1 && i && i % 64 == 0) quarter[i / 64 - 1] = v;
        }
    }
    const ULONG control = *reinterpret_cast<volatile ULONG*>(0xFD680600u);
    if (!differ) snprintf(to, sizeof to, "straight (%08lx)", control);
    else snprintf(to, sizeof to, "NOT straight, %d differ by up to %d, 64 128 192 are %d %d %d (%08lx)", differ, most, quarter[0], quarter[1], quarter[2], control);
}

bool open(bool draws) {
    char before[80], after[80];
    describe_table(before);
    gxb_log("video: cable %lu, standard %lu, dashboard flags %02lx, encoder %s", XGetAVPack(), XGetVideoStandard(), XGetVideoFlags(), encoder());
    const int wide_wanted = gxb_setting(GXB_SET_WIDESCREEN);  // auto, on, off
    const bool wide_dashboard = (XGetVideoFlags() & XC_VIDEO_FLAGS_WIDESCREEN) != 0;
    screen.wide = wide_wanted ? wide_wanted == 1 : wide_dashboard;
    // Direct3D's defaults, written out so the ledger can see them. nv2a::device_wanted() has the real size.
    // GXB_POOL("push", 512 * 1024)
    Direct3D_SetPushBufferSize(512 * 1024, 32 * 1024);
    IDirect3D8* d3d = Direct3DCreate8(D3D_SDK_VERSION);
    D3DDISPLAYMODE mode;
    if (!d3d || !pick_mode(d3d, mode, screen.wide, gxb_setting(GXB_SET_OUTPUT) == 1)) {
        gxb_log("video: no 640x480 mode");
        return false;
    }
    // Should the device refuse the chosen mode, the plainest one is next.
    if (!make_device(d3d, mode, draws) && !(pick_mode(d3d, mode, false, true) && make_device(d3d, mode, draws))) return false;
    gxb_mem_note("push", "push buffer", draws ? nv2a::kPushBytes : 512 * 1024);
    gxb_mem_note("video", draws ? "two color buffers and depth" : "two color buffers", (draws ? 3 : 2) * kWidth * kHeight * 4);
    // Nobody promises that the table is straight: the program before this one may have left its own
    describe_table(after);
    gxb_log("video: color table %s, with Direct3D %s", before, after);
    ramp(D3DSGR_IMMEDIATE, false);
    screen.refresh_hz = static_cast<int>(mode.RefreshRate);
    screen.progressive = (mode.Flags & D3DPRESENTFLAG_PROGRESSIVE) != 0;
    place();
    snprintf(text, sizeof text, "480%c %u Hz", screen.progressive ? 'p' : 'i', mode.RefreshRate);
    device->SetVerticalBlankCallback(on_vertical_blank);
    gxb_log("video: 640x%s, 32-bit, mode flags %03lx, for a %s TV", text, mode.Flags, screen.wide ? "16:9" : "4:3");
    return true;
}

static Picture buffer(int number) {
    IDirect3DSurface8* back = nullptr;
    device->GetBackBuffer(number, D3DBACKBUFFER_TYPE_MONO, &back);
    if (!back) return {};
    D3DLOCKED_RECT locked;
    back->LockRect(&locked, nullptr, 0);
    back->UnlockRect();
    back->Release();
    return {static_cast<uint32_t*>(locked.pBits), static_cast<uint32_t>(locked.Pitch)};
}

Picture on_screen() { return buffer(-1); }

Picture begin() {
    const Picture picture = buffer(0);
    if (picture.pixels != pictures[0].pixels) {
        pictures[1] = pictures[0];
        pictures[0] = picture;
    }
    return picture;
}

void show() {
    device->Present(nullptr, nullptr, nullptr, nullptr);
    // The CPU draws the next picture, so wait until this buffer swap has really happened.
    device->BlockUntilVerticalBlank();
    gxb_watchdog_frame();
    gxb_clock_check_display(static_cast<unsigned>(screen.refresh_hz), gxb_log);
}

}  // namespace gxb::video

using namespace gxb::video;

extern "C" {

const GxbVideo* gxb_video(void) { return &screen; }
unsigned gxb_video_blanks(void) { return blanks; }

void gxb_video_on_blank(void (*fn)(int), int arg) {
    on_blank_arg = arg;
    on_blank = fn;
}

// The game draws 640x456 and the Wii centers that in its 480 lines.
void gxb_video_place(int width, int height) {
    if (width > kWidth || height > kHeight) gxb_fatal("a picture of %d x %d doesn't fit the screen", width, height);
    game_width = width, game_height = height;
    placed = true;
    place();
}

GxbVideoArea gxb_video_area(void) { return {area.x, area.y, area.width, area.height}; }

void gxb_video_adjust(int width, int height, int across, int down) {
    if (wish.width == width && wish.height == height && wish.across == across && wish.down == down) return;
    wish = {width, height, across, down};
    place();
}

void gxb_video_borders(void) { borders = true; }

void gxb_video_black(void) {
    if (!game_shown || black) return;
    black = true;
    ramp(D3DSGR_IMMEDIATE, true);
}

void gxb_video_next(void) {
    gxb_clock_check_display(static_cast<unsigned>(screen.refresh_hz), gxb_log);
    if (black) ramp(0, false);  // takes effect with the flip
    black = false;
    game_shown = true;
    if (borders) blacken_borders();  // what is left of the loading screen, the options or a larger picture
    borders = false;
}

unsigned gxb_video_gpu_wait_us(void) {
    unsigned us = 0;
    for (uint32_t one : gxb::nv2a::last.wait_us) us += one;
    return us;
}

void gxb_video_shown(unsigned out[4]) {
    // An interrupt in between is one picture too few in a line of the log.
    for (int i = 0; i < 4; ++i) out[i] = shown[i], shown[i] = 0;
}

}  // extern "C"

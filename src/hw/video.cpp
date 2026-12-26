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

#include "gxb/clock.h"
#include "gxb/crash.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/video.h"
#include "gxb/video_core.h"
#include "gxb/watchdog.h"
#include "nv2a/device.h"
#include "sdk/gx/backend.h"

#if GXB_GFX_TEST
void gxb_gpu_error_blank();  // src/hw/gpu_error.cpp
#endif

namespace gxb::video {

IDirect3DDevice8* device;
char text[32] = "NO VIDEO";
Picture pictures[2];

namespace {

constexpr int kWidth = 640, kHeight = 480;

GxbVideo screen = {kWidth, kHeight, 0, 0, 0};
int top, bottom = kHeight;   // the rows of the game's picture
bool game_shown, black;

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

// SEAM U03: whoever lets the player choose, or adds a safe mode for a button held at the start, does it here.
bool pick_mode(IDirect3D8* d3d, D3DDISPLAYMODE& best) {
    const bool wide = XGetVideoFlags() & XC_VIDEO_FLAGS_WIDESCREEN;
    int best_score = -1;
    const UINT count = d3d->GetAdapterModeCount(D3DADAPTER_DEFAULT);
    for (UINT i = 0; i < count; ++i) {
        D3DDISPLAYMODE mode;
        if (FAILED(d3d->EnumAdapterModes(D3DADAPTER_DEFAULT, i, &mode))) continue;
        const int score = core::mode_score({mode.Width, mode.Height, mode.RefreshRate, (mode.Flags & D3DPRESENTFLAG_PROGRESSIVE) != 0,
                                            (mode.Flags & D3DPRESENTFLAG_WIDESCREEN) != 0,
                                            (mode.Flags & (D3DPRESENTFLAG_FIELD | D3DPRESENTFLAG_10X11PIXELASPECTRATIO)) != 0},
                                           wide);
        if (score <= best_score) continue;
        best_score = score;
        best = mode;
    }
    return best_score >= 0;
}

void ramp(DWORD flags, bool dark) {
    D3DGAMMARAMP colors;
    for (int i = 0; i < 256; ++i) colors.red[i] = colors.green[i] = colors.blue[i] = static_cast<BYTE>(dark ? 0 : i);
    D3DDevice_SetGammaRamp(flags, &colors);
}

}  // namespace

bool open(bool draws) {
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
    if (draws) nv2a::device_wanted(&want);
    // GXB_POOL("video", 2 * 640 * 480 * 4)
    HRESULT result = d3d->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, D3DCREATE_HARDWARE_VERTEXPROCESSING, &want, &device);
    if (FAILED(result)) {
        gxb_log("video: CreateDevice failed, %08lx", static_cast<ULONG>(result));
        device = nullptr;
        return false;
    }
    gxb_mem_note("push", "push buffer", draws ? nv2a::kPushBytes : 512 * 1024);
    gxb_mem_note("video", draws ? "two color buffers and depth" : "two color buffers", (draws ? 3 : 2) * kWidth * kHeight * 4);
    screen.refresh_hz = static_cast<int>(mode.RefreshRate);
    screen.progressive = (mode.Flags & D3DPRESENTFLAG_PROGRESSIVE) != 0;
    screen.wide = (XGetVideoFlags() & XC_VIDEO_FLAGS_WIDESCREEN) != 0;
    snprintf(text, sizeof text, "480%c %u Hz", screen.progressive ? 'p' : 'i', mode.RefreshRate);
    device->SetVerticalBlankCallback(on_vertical_blank);
    gxb_log("video: 640x%s, 32-bit, mode flags %03lx", text, mode.Flags);
    return true;
}

Picture begin() {
    IDirect3DSurface8* back = nullptr;
    device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back);
    D3DLOCKED_RECT locked;
    back->LockRect(&locked, nullptr, 0);
    back->UnlockRect();
    back->Release();
    const Picture picture = {static_cast<uint32_t*>(locked.pBits), static_cast<uint32_t>(locked.Pitch)};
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

// The game draws 640x456 and the Wii centers that in its 480 lines. The two strips are never drawn to again.
void gxb_video_place(int width, int height) {
    if (width > kWidth || height > kHeight) gxb_fatal("a picture of %d x %d doesn't fit the screen", width, height);
    top = (kHeight - height) / 2;
    bottom = top + height;
    gxb::gx::gx_set_target(gxb::gx::Target{static_cast<float>((kWidth - width) / 2), static_cast<float>(top), 1, 1, kWidth, kHeight,
                                           16777215.0f, 0});
}

void gxb_video_black(void) {
    if (!game_shown || black) return;
    black = true;
    ramp(D3DSGR_IMMEDIATE, true);
}

void gxb_video_next(void) {
    gxb_clock_check_display(static_cast<unsigned>(screen.refresh_hz), gxb_log);
    if (black) ramp(0, false);  // takes effect with the flip
    black = false;
    if (game_shown) return;
    game_shown = true;
    // What is left of the loading screen above and below. The GPU is drawing, but never there.
    for (const Picture& picture : pictures) {
        if (!picture.pixels) continue;
        for (int y = 0; y < kHeight; ++y) {
            if (y >= top && y < bottom) continue;
            memset(reinterpret_cast<uint8_t*>(picture.pixels) + static_cast<uint32_t>(y) * picture.pitch, 0, kWidth * 4);
        }
    }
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

// SPDX-License-Identifier: GPL-3.0-or-later
//
// Everything the driver needs of Direct3D and the kernel. After device_start() these are the only Direct3D calls left:
//   every draw   BeginPush, EndPush
//   some draws   KickPushBuffer, InsertFence, IsFencePending
//   every frame  Swap, GetBackBuffer
//   some draws   BeginVisibilityTest, EndVisibilityTest, and GetVisibilityTestResult two frames later
// None of them sends a state word that the GX layer keeps a shadow of. Anything that does (SetRenderTarget, Clear, Draw..,
// SetRenderState) must stand between GXFlush() and gx_state_lost().
#include "nv2a/device.h"

#include <xboxkrnl/xboxkrnl.h>

#include "gxb/clock.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#include "gxb/watchdog.h"

namespace gxb {
namespace nv2a {

bool tiled;

namespace {

constexpr uint32_t kKickBytes = 32 * 1024;
constexpr uint32_t kRingBytes = gx::kRingSize;
constexpr uint32_t kBendBytes = 64 * 1024;       // for textures that are drawn and bend others, too. The bubble of the first stage has two of 4 KB
constexpr uint32_t kPhysical = 0x0FFFFFFF;

uint32_t read_register(uint32_t offset) { return *reinterpret_cast<volatile uint32_t*>(0xFD000000u + offset); }

// --- Gpu ---------------------------------------------------------------------------------------------
uint32_t* begin(uint32_t words) { return reinterpret_cast<uint32_t*>(D3DDevice_BeginPush(words)); }
void end(uint32_t* p) { D3DDevice_EndPush(reinterpret_cast<DWORD*>(p)); }
void kick() { D3DDevice_KickPushBuffer(); }
uint32_t fence() { return D3DDevice_InsertFence(); }
bool pending(uint32_t f) { return D3DDevice_IsFencePending(f) != FALSE; }
void swap() {
    D3DDevice_Swap(0);
    gxb_watchdog_frame();
}
uint64_t now() { return gxb_time_ns(); }
void (*rest)();
void relax() {
    if (rest) return rest();
    for (int i = 0; i < 32; i++) __asm__ volatile("pause");
    SwitchToThread();
}

uint32_t surface_address(D3DSurface* s) {
    const uint32_t at = s ? s->Data & kPhysical : 0;
    if (s) D3DResource_Release(reinterpret_cast<D3DResource*>(s));
    return at;
}
D3DSURFACE_DESC color_desc, depth_desc;
uint32_t depth_address;
void surfaces(Surfaces* s) {
    s->color = surface_address(D3DDevice_GetBackBuffer2(0));   // Swap changes it
    s->depth = depth_address;
    s->color_pitch = color_desc.Width * 4, s->depth_pitch = depth_desc.Width * 4;
    s->width = static_cast<uint16_t>(color_desc.Width), s->height = static_cast<uint16_t>(color_desc.Height);
    s->format = 0x0128;                                        // by rows, Z24S8, A8R8G8B8
}

// stdcall, whatever d3d8.h says: the library leaves the argument to us (D3D::BlockOnTime)
void __stdcall on_wait(DWORD flags) {
    wait_began(flags & D3DWAIT_PUSHBUFFER ? WAIT_PUSH : flags & D3DWAIT_PRESENT ? WAIT_FLIP : WAIT_OTHER);
}

// Direct3D doesn't tell where its push buffer is. The next word's place is inside it, and the kernel knows where that
// block of memory ends.
void find_push_buffer(Gpu* g) {
    uint32_t* const p = begin(2);
    end(p);
    const uint32_t at = reinterpret_cast<uint32_t>(p), physical = at & kPhysical, page = physical & ~4095u;
    const uint32_t left = MmQueryAllocationSize(gxb_gpu_cached(page));
    if (!left || left > kPushBytes || page + left < kPushBytes) return log_line("gpu: push buffer not found; a hang dump will lack its words");
    g->push_gpu = page + left - kPushBytes;
    g->push_bytes = kPushBytes;
    g->push = static_cast<const uint32_t*>(gxb_gpu_combined(g->push_gpu));
}

// Asks for the same tiles again, with the GPU idle
void set_tiles(const Surfaces& s) {
    const uint32_t front = surface_address(D3DDevice_GetBackBuffer2(-1));
    const uint32_t bytes = s.color_pitch * s.height, first = front && front < s.color ? front : s.color;
    D3DTILE color = {}, depth = {};
    color.pMemory = gxb_gpu_cached(first);
    color.Size = front && (front + bytes == s.color || s.color + bytes == front) ? bytes * 2 : bytes;
    color.Pitch = s.color_pitch;
    depth.Flags = D3DTILE_FLAGS_ZBUFFER | D3DTILE_FLAGS_ZCOMPRESS | D3DTILE_FLAGS_Z32BITS;
    depth.pMemory = gxb_gpu_cached(s.depth);
    depth.Size = s.depth_pitch * s.height;
    depth.Pitch = s.depth_pitch;
    D3DDevice_BlockUntilIdle();
    for (DWORD i = 0; i < 8; i++) D3DDevice_SetTile(i, nullptr);
    D3DDevice_SetTile(0, &color);
    D3DDevice_SetTile(1, &depth);
}

void change(uint32_t from, uint32_t to, uint32_t bytes, void (*f)(uint8_t*, uint32_t, unsigned), unsigned how) {
    uint8_t* const p = static_cast<uint8_t*>(gxb_gpu_cached(to));
    if (to != from) memcpy(p, gxb_gpu_cached(from), bytes);
    f(p, bytes, how);
    gxb_mem_cpu_wrote(p, bytes);
}

// The layer has pushed its draws, and Direct3D writes its words after them. The end also kicks.
void count_begin() { D3DDevice_BeginVisibilityTest(); }
void count_end(unsigned place) { D3DDevice_EndVisibilityTest(place); }
bool counted(unsigned place, uint32_t* pixels) {
    UINT n = 0;
    if (D3DDevice_GetVisibilityTestResult(place, &n, nullptr) != D3D_OK) return false;
    *pixels = n;
    return true;
}

}  // namespace

void device_wanted(D3DPRESENT_PARAMETERS* want) {
    // GXB_POOL("push", 1024 * 1024)
    Direct3D_SetPushBufferSize(kPushBytes, kKickBytes);
    // GXB_POOL("video", 640 * 480 * 4): the depth buffer. The color buffers are the caller's
    want->BackBufferFormat = D3DFMT_LIN_A8R8G8B8;
    want->EnableAutoDepthStencil = TRUE;
    want->AutoDepthStencilFormat = D3DFMT_LIN_D24S8;
}

bool device_start(uint32_t copies_bytes) {
    Config c = {};
    c.log = [](const char* line) { gxb_log("%s", line); };
    config = c;
    D3DSurface* const back = D3DDevice_GetBackBuffer2(0);
    D3DSurface* const depth = D3DDevice_GetDepthStencilSurface2();
    if (!back || !depth) return log_line("gpu: Direct3D made no depth buffer"), false;
    D3DSurface_GetDesc(back, &color_desc);
    D3DSurface_GetDesc(depth, &depth_desc);
    surface_address(back), depth_address = surface_address(depth);

    c.ring_bytes = kRingBytes;
    c.ring = static_cast<uint8_t*>(gxb_mem_take("frame.ring", "vertex ring", GXB_POOL("frame.ring", kRingBytes), 0x4000, GXB_MEM_COMBINED));
    c.ring_gpu = gxb_gpu_address(c.ring);
    if (copies_bytes) {
        c.copies = static_cast<uint8_t*>(gxb_mem_take("copies", "screen copies", copies_bytes, 0x4000, GXB_MEM_COMBINED));   // GXB_POOL("copies", 1740 * 1024) at most
        c.copies_gpu = gxb_gpu_address(c.copies), c.copies_bytes = copies_bytes;
    }

    c.bends_bytes = kBendBytes;
    c.bends_gpu = gxb_gpu_address(gxb_mem_take("frame.bends", "textures that also bend", GXB_POOL("frame.bends", kBendBytes), 0, GXB_MEM_CACHED));

    Surfaces s;
    surfaces(&s);
    log_line("gpu: %u x %u, push buffer %u bytes, ring %u at %08x, copies %u", s.width, s.height, static_cast<unsigned>(kPushBytes),
             static_cast<unsigned>(c.ring_bytes), static_cast<unsigned>(c.ring_gpu), static_cast<unsigned>(c.copies_bytes));
    tiled = check_tiles(read_register, s);
    if (!tiled) {
        log_line("gpu: setting the tiles again");
        set_tiles(s);
        tiled = check_tiles(read_register, s);
        if (!tiled) log_line("gpu: going on without; expect a lower frame rate");
    }

    // Direct3D allocates the memory for the answers, 256 at once, with the first test. That happens here and not in play
    static_assert(gx::kCounts <= 256, "more than one block of answers");
    D3DDevice_BeginVisibilityTest();
    D3DDevice_EndVisibilityTest(0);
    D3DDevice_SetWaitCallback(reinterpret_cast<D3DWAITCALLBACK>(on_wait));
    c.gpu = {begin, end, kick, fence, pending, swap, surfaces, now, relax, gxb_mem_gpu_sync, read_register, nullptr, 0, 0, change,
             count_begin, count_end, counted};
    find_push_buffer(&c.gpu);
    start(c);
    return true;
}

void device_rest(void (*fn)()) { rest = fn; }

}  // namespace nv2a
}  // namespace gxb

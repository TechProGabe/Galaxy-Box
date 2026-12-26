// SPDX-License-Identifier: GPL-3.0-or-later
//
// Everything the driver needs of Direct3D and the kernel. After device_start() these are the only Direct3D calls left:
//   every draw   BeginPush, EndPush
//   some draws   KickPushBuffer, InsertFence, IsFencePending
//   every frame  Swap, GetBackBuffer
//   G14          BeginVisibilityTest, EndVisibilityTest, GetVisibilityTestResult
// None of them sends a state word that the GX layer keeps a shadow of. Anything that does (SetRenderTarget, Clear, Draw..,
// SetRenderState) must stand between GXFlush() and gx_state_lost().
#include "nv2a/device.h"

#include <xboxkrnl/xboxkrnl.h>

#include "gxb/clock.h"

extern "C" void GXFlush(void);

namespace gxb {
namespace nv2a {

namespace {

constexpr uint32_t kPushBytes = 1024 * 1024, kKickBytes = 32 * 1024;
constexpr uint32_t kRingBytes = gx::kRingSize;
constexpr uint32_t kPhysical = 0x0FFFFFFF;   // the kernel maps all memory at 0x80000000, and again write-combined

uint32_t read_register(uint32_t offset) { return *reinterpret_cast<volatile uint32_t*>(0xFD000000u + offset); }

// The one place where the driver gets memory. SEAM S03: becomes a call of include/gxb/mem.h, with the same line names.
uint8_t* take(const char* line, uint32_t bytes, void (*log)(const char*)) {
    // GXB_POOL("frame.ring", kRingBytes)
    // GXB_POOL("copies", 1740 * 1024): at most; device_start's caller decides
    void* p = MmAllocateContiguousMemoryEx(bytes, 0, 0x03FFFFFF, 0x4000, PAGE_READWRITE | PAGE_WRITECOMBINE);
    if (!p) {
        config.log = log;
        log_line("gpu: no memory for %s, %u bytes", line, static_cast<unsigned>(bytes));
    }
    return static_cast<uint8_t*>(p);
}

// --- Gpu ---------------------------------------------------------------------------------------------
uint32_t* begin(uint32_t words) { return reinterpret_cast<uint32_t*>(D3DDevice_BeginPush(words)); }
void end(uint32_t* p) { D3DDevice_EndPush(reinterpret_cast<DWORD*>(p)); }
void kick() { D3DDevice_KickPushBuffer(); }
uint32_t fence() { return D3DDevice_InsertFence(); }
bool pending(uint32_t f) { return D3DDevice_IsFencePending(f) != FALSE; }
void swap() { D3DDevice_Swap(0); }
uint64_t now() { return gxb_time_ns(); }
void relax() {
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

void __cdecl on_wait(DWORD flags) {
    wait_began(flags & D3DWAIT_PUSHBUFFER ? WAIT_PUSH : flags & D3DWAIT_PRESENT ? WAIT_FLIP : WAIT_OTHER);
}

// Direct3D doesn't tell where its push buffer is. The next word's place is inside it, and the kernel knows where that
// block of memory ends.
void find_push_buffer(Gpu* g) {
    uint32_t* const p = begin(2);
    end(p);
    const uint32_t at = reinterpret_cast<uint32_t>(p), physical = at & kPhysical, page = physical & ~4095u;
    const uint32_t left = MmQueryAllocationSize(reinterpret_cast<void*>(0x80000000u | page));
    if (!left || left > kPushBytes || page + left < kPushBytes) return log_line("gpu: push buffer not found; a hang dump will lack its words");
    g->push_gpu = page + left - kPushBytes;
    g->push_bytes = kPushBytes;
    g->push = reinterpret_cast<const uint32_t*>((at & ~kPhysical) | g->push_gpu);
}

// Asks for the same tiles again, with the GPU idle
void set_tiles(const Surfaces& s) {
    const uint32_t front = surface_address(D3DDevice_GetBackBuffer2(-1));
    const uint32_t bytes = s.color_pitch * s.height, first = front && front < s.color ? front : s.color;
    D3DTILE color = {}, depth = {};
    color.pMemory = reinterpret_cast<void*>(0x80000000u | first);
    color.Size = front && (front + bytes == s.color || s.color + bytes == front) ? bytes * 2 : bytes;
    color.Pitch = s.color_pitch;
    depth.Flags = D3DTILE_FLAGS_ZBUFFER | D3DTILE_FLAGS_ZCOMPRESS | D3DTILE_FLAGS_Z32BITS;
    depth.pMemory = reinterpret_cast<void*>(0x80000000u | s.depth);
    depth.Size = s.depth_pitch * s.height;
    depth.Pitch = s.depth_pitch;
    D3DDevice_BlockUntilIdle();
    for (DWORD i = 0; i < 8; i++) D3DDevice_SetTile(i, nullptr);
    D3DDevice_SetTile(0, &color);
    D3DDevice_SetTile(1, &depth);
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

bool device_start(void (*log)(const char* line), uint32_t copies_bytes) {
    Config c = {};
    c.log = log;
    config = c;
    D3DSurface* const back = D3DDevice_GetBackBuffer2(0);
    D3DSurface* const depth = D3DDevice_GetDepthStencilSurface2();
    if (!back || !depth) return log_line("gpu: Direct3D made no depth buffer"), false;
    D3DSurface_GetDesc(back, &color_desc);
    D3DSurface_GetDesc(depth, &depth_desc);
    surface_address(back), depth_address = surface_address(depth);

    c.ring_bytes = kRingBytes;
    c.ring = take("the vertex ring", c.ring_bytes, log);
    if (!c.ring) return false;
    c.ring_gpu = MmGetPhysicalAddress(c.ring);
    if (copies_bytes > kCopiesMost) copies_bytes = kCopiesMost;
    if (copies_bytes && (c.copies = take("screen copies", copies_bytes, log)) != nullptr) {
        c.copies_bytes = copies_bytes;
        c.copies_gpu = MmGetPhysicalAddress(c.copies);
    }

    Surfaces s;
    surfaces(&s);
    log_line("gpu: %u x %u, push buffer %u bytes, ring %u at %08x, copies %u", s.width, s.height, static_cast<unsigned>(kPushBytes),
             static_cast<unsigned>(c.ring_bytes), static_cast<unsigned>(c.ring_gpu), static_cast<unsigned>(c.copies_bytes));
    if (!check_tiles(read_register, s)) {
        log_line("gpu: setting the tiles again");
        set_tiles(s);
        if (!check_tiles(read_register, s)) log_line("gpu: going on without; expect a lower frame rate");
    }

    // Direct3D allocates the memory for the answers with the first test, so that happens here and not in play
    D3DDevice_BeginVisibilityTest();
    D3DDevice_EndVisibilityTest(0);
    D3DDevice_SetWaitCallback(on_wait);
    c.gpu = {begin, end, kick, fence, pending, swap, surfaces, now, relax, read_register, nullptr, 0, 0};
    find_push_buffer(&c.gpu);
    start(c);
    return true;
}

void query_begin() {
    GXFlush();
    D3DDevice_BeginVisibilityTest();
}
void query_end(unsigned slot) {
    GXFlush();
    D3DDevice_EndVisibilityTest(slot % kQueries);
}
bool query_result(unsigned slot, uint32_t* pixels) {
    UINT n = 0;
    if (D3DDevice_GetVisibilityTestResult(slot % kQueries, &n, nullptr) != D3D_OK) return false;
    *pixels = n;
    return true;
}

}  // namespace nv2a
}  // namespace gxb

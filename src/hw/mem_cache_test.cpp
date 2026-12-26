// The cache-mode test: which kind of memory the CPU fills fastest, and which the GPU reads correctly. Runs only in a build
// made with GXB_CACHE_TEST=1, once, and writes a table to boot.log; nothing in a normal build calls it, so the linker drops
// it. docs/memory.md, "Cache modes", says how to read the table.
//
// Memory: 768 KB from the "frame" line, given back at the end.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define __MM_MALLOC_H  // clang's header asks for functions that RXDK doesn't have
#include <xmmintrin.h>

#include <xtl.h>
#include <xgraphics.h>

#include "gxb/mem.h"
#include "sdk/mem/backend.h"

namespace {

constexpr uint32_t kBuffer = 256 * 1024;      // twice the CPU's second-level cache
constexpr uint32_t kSide = 64;                // the picture: 64 x 64 pixels of 32 bits
constexpr uint32_t kPicture = kSide * kSide * 4;
constexpr uint32_t kCells = 256;              // the vertices: 16 x 16 cells of 4 corners
constexpr uint32_t kSlots = 8;                // each round uses the next of 8 places, so no cache of the GPU has the old one
constexpr uint32_t kRounds = 64;
constexpr uint32_t kMatrices = 1024;          // 48 KB, about what a frame of bones needs

struct Vertex {
    float x, y, z, w;
    uint32_t color;
};
static_assert(sizeof(Vertex) == 20 && kCells * 4 * sizeof(Vertex) * kSlots <= kBuffer, "vertices don't fit");

typedef float Matrix[3][4];

enum Sync { kNothing, kWriteBack, kThroughCombined, kFence };

struct Mode {
    const char* name;
    int memory;
    Sync sync;
    bool streamed;  // movntps
};
const Mode kModes[] = {
    {"cached,nothing", GXB_MEM_CACHED, kNothing, false},
    {"cached,wbinvd", GXB_MEM_CACHED, kWriteBack, false},
    {"cached,copied-to-combined", GXB_MEM_CACHED, kThroughCombined, false},
    {"combined", GXB_MEM_COMBINED, kFence, false},
    {"combined,movntps", GXB_MEM_COMBINED, kFence, true},
    {"uncached", GXB_MEM_UNCACHED, kFence, false},
};

IDirect3DDevice8* device;
uint64_t (*now_ns)(void);
uint8_t* buffers[3];  // by GXB_MEM_ mode

__attribute__((format(printf, 1, 2))) void say(const char* format, ...) {
    char line[224];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    gxb_mem_backend_log(line);
}

// Makes what the CPU wrote at `start` visible to the GPU, or at least tries to.
void sync(Sync how, uint8_t* start, uint32_t bytes) {
    if (how == kWriteBack) gxb_mem_backend_write_back();
    if (how == kThroughCombined) {
        // The same bytes again, through the other view of the same memory.
        uint8_t* view = static_cast<uint8_t*>(gxb_gpu_combined(gxb_gpu_address(start)));
        for (uint32_t i = 0; i < bytes; i += 16) {
            _mm_stream_ps(reinterpret_cast<float*>(view + i), _mm_load_ps(reinterpret_cast<const float*>(start + i)));
        }
    }
    if (how != kNothing) gxb_mem_backend_fence();
}

// --- speed ---
__attribute__((noinline)) void build_matrices(uint8_t* to, const Matrix& view, const Matrix* bones, bool streamed) {
    for (uint32_t i = 0; i < kMatrices; ++i) {
        const Matrix& bone = bones[i % 64];
        alignas(16) Matrix result;
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 4; ++column) {
                float sum = column == 3 ? view[row][3] : 0.0f;
                for (int k = 0; k < 3; ++k) sum += view[row][k] * bone[k][column];
                result[row][column] = sum;
            }
        }
        float* out = reinterpret_cast<float*>(to + i * sizeof(Matrix));
        for (int row = 0; row < 3; ++row) {
            __m128 four = _mm_load_ps(result[row]);
            if (streamed) {
                _mm_stream_ps(out + row * 4, four);
            } else {
                _mm_store_ps(out + row * 4, four);
            }
        }
    }
}

__attribute__((noinline)) void fill(uint8_t* to, uint32_t value, bool streamed) {
    __m128 four = _mm_set1_ps(static_cast<float>(value));
    for (uint32_t i = 0; i < kBuffer; i += 16) {
        float* out = reinterpret_cast<float*>(to + i);
        if (streamed) {
            _mm_stream_ps(out, four);
        } else {
            _mm_store_ps(out, four);
        }
    }
}

// --- what the GPU reads ---
uint32_t color_of(uint32_t index, uint32_t round) { return ((index * 2654435761u) ^ (round * 40503u * 257u)) & 0xFFFFFFu; }

void write_picture(uint8_t* to, uint32_t round, bool streamed) {
    for (uint32_t i = 0; i < kSide * kSide; i += 4) {
        alignas(16) uint32_t four[4];
        for (uint32_t k = 0; k < 4; ++k) four[k] = color_of(i + k, round);
        __m128 value = _mm_load_ps(reinterpret_cast<const float*>(four));
        if (streamed) {
            _mm_stream_ps(reinterpret_cast<float*>(to + i * 4), value);
        } else {
            _mm_store_ps(reinterpret_cast<float*>(to + i * 4), value);
        }
    }
}

void write_vertices(uint8_t* to, uint32_t round) {
    Vertex* out = reinterpret_cast<Vertex*>(to);
    for (uint32_t cell = 0; cell < kCells; ++cell) {
        float x = static_cast<float>(cell % 16 * 8), y = static_cast<float>(cell / 16 * 8);
        for (uint32_t corner = 0; corner < 4; ++corner) {
            *out++ = {x + (corner == 1 || corner == 2 ? 8.0f : 0.0f), y + (corner >= 2 ? 8.0f : 0.0f), 0.0f, 1.0f,
                      0xFF000000u | color_of(cell, round)};
        }
    }
}

// Pixels of the back buffer that aren't what they should be. `scale`: screen pixels for each point, looked at in its middle.
uint32_t count_wrong(uint32_t columns, uint32_t rows, uint32_t scale, uint32_t round) {
    IDirect3DSurface8* back = nullptr;
    device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back);
    D3DLOCKED_RECT locked;
    back->LockRect(&locked, nullptr, 0);  // waits for the GPU; the address is write-combined, so the cache can't lie to us
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < rows; ++y) {
        const uint8_t* line = static_cast<const uint8_t*>(locked.pBits) + (y * scale + scale / 2) * locked.Pitch;
        for (uint32_t x = 0; x < columns; ++x) {
            uint32_t seen = reinterpret_cast<const uint32_t*>(line)[x * scale + scale / 2] & 0xFFFFFFu;
            wrong += seen != color_of(y * columns + x, round);
        }
    }
    back->UnlockRect();
    back->Release();
    return wrong;
}

void plain_state() {
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_DITHERENABLE, FALSE);
    device->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_POINT);
    device->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_POINT);
    device->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
}

uint32_t read_as_texture(uint8_t* picture, uint32_t round) {
    static IDirect3DTexture8 texture;
    memset(&texture, 0, sizeof texture);
    XGSetTextureHeader(kSide, kSide, 1, 0, D3DFMT_LIN_X8R8G8B8, 0, &texture, 0, kSide * 4);
    texture.Register(picture);
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    device->SetTexture(0, &texture);
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_TEX1);
    constexpr float kWide = kSide * 4, kTexels = kSide;  // linear textures count in texels
    const float corners[4][6] = {{0, 0, 0, 1, 0, 0},
                                 {kWide, 0, 0, 1, kTexels, 0},
                                 {kWide, kWide, 0, 1, kTexels, kTexels},
                                 {0, kWide, 0, 1, 0, kTexels}};
    device->DrawPrimitiveUP(D3DPT_QUADLIST, 1, corners, sizeof corners[0]);
    device->BlockUntilIdle();
    device->SetTexture(0, nullptr);
    return count_wrong(kSide, kSide, 4, round);
}

uint32_t read_as_vertices(uint8_t* vertices, uint32_t round) {
    static IDirect3DVertexBuffer8 buffer;
    memset(&buffer, 0, sizeof buffer);
    XGSetVertexBufferHeader(kCells * 4 * sizeof(Vertex), 0, 0, 0, &buffer, 0);
    buffer.Register(vertices);
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    device->SetStreamSource(0, &buffer, sizeof(Vertex));
    device->DrawPrimitive(D3DPT_QUADLIST, 0, kCells);
    device->BlockUntilIdle();
    device->SetStreamSource(0, nullptr, 0);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    return count_wrong(16, 16, 8, round);
}

void copy_picture(uint8_t* from, IDirect3DSurface8* to) {
    static IDirect3DSurface8 source;
    memset(&source, 0, sizeof source);
    XGSetSurfaceHeader(kSide, kSide, D3DFMT_LIN_X8R8G8B8, &source, 0, kSide * 4);
    source.Register(from);
    const RECT all = {0, 0, static_cast<LONG>(kSide), static_cast<LONG>(kSide)};
    const POINT corner = {0, 0};
    device->CopyRects(&source, &all, 1, to, &corner);
    device->BlockUntilIdle();
}

uint32_t read_as_copy(uint8_t* picture, uint32_t round) {
    IDirect3DSurface8* back = nullptr;
    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
    device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &back);
    copy_picture(picture, back);
    back->Release();
    return count_wrong(kSide, kSide, 1, round);
}

// --- the other way: the GPU writes, the CPU reads ---
void test_readback() {
    uint8_t* from = buffers[GXB_MEM_COMBINED];
    uint8_t* cached = buffers[GXB_MEM_CACHED];
    const uint8_t* combined = static_cast<const uint8_t*>(gxb_gpu_combined(gxb_gpu_address(cached)));
    auto wrong = [](const uint8_t* picture, uint32_t round) {
        uint32_t count = 0;
        for (uint32_t i = 0; i < kSide * kSide; ++i) {
            count += (reinterpret_cast<const volatile uint32_t*>(picture)[i] & 0xFFFFFFu) != color_of(i, round);
        }
        return count;
    };
    static IDirect3DSurface8 target;
    uint32_t stale = 0, stale_combined = 0, stale_after = 0;
    for (uint32_t round = 0; round < kRounds; ++round) {
        wrong(cached, round);  // now the old picture is in the CPU's cache
        write_picture(from, round, false);
        gxb_mem_backend_fence();
        memset(&target, 0, sizeof target);
        XGSetSurfaceHeader(kSide, kSide, D3DFMT_LIN_X8R8G8B8, &target, 0, kSide * 4);
        target.Register(cached);
        copy_picture(from, &target);
        stale += wrong(cached, round);
        stale_combined += wrong(combined, round);
        gxb_mem_backend_write_back();
        stale_after += wrong(cached, round);
    }
    say("[cache] readback of %u pixels: cached_bad=%u combined_bad=%u cached_after_wbinvd_bad=%u",
        static_cast<unsigned>(kRounds * kSide * kSide), static_cast<unsigned>(stale), static_cast<unsigned>(stale_combined),
        static_cast<unsigned>(stale_after));
}

void test_mode(const Mode& mode, const Matrix& view, const Matrix* bones) {
    uint8_t* buffer = buffers[mode.memory];
    gxb_mem_backend_write_back();  // nothing left over from the mode before
    constexpr uint32_t kTimes = 200;
    uint64_t start = now_ns();
    for (uint32_t i = 0; i < kTimes; ++i) {
        build_matrices(buffer, view, bones, mode.streamed);
        sync(mode.sync, buffer, kMatrices * sizeof(Matrix));
    }
    uint32_t matrices_us = static_cast<uint32_t>((now_ns() - start) / kTimes / 1000);
    start = now_ns();
    for (uint32_t i = 0; i < kTimes; ++i) {
        fill(buffer, i, mode.streamed);
        sync(mode.sync, buffer, kBuffer);
    }
    uint32_t fill_us = static_cast<uint32_t>((now_ns() - start) / kTimes / 1000);

    uint32_t texture = 0, vertices = 0, copy = 0;
    for (uint32_t round = 1; round <= kRounds; ++round) {
        uint8_t* picture = buffer + round % kSlots * kPicture;
        write_picture(picture, round, mode.streamed);
        sync(mode.sync, picture, kPicture);
        texture += read_as_texture(picture, round);
        write_picture(picture, round + 1000, mode.streamed);
        sync(mode.sync, picture, kPicture);
        copy += read_as_copy(picture, round + 1000);
    }
    for (uint32_t round = 1; round <= kRounds; ++round) {
        uint8_t* corners = buffer + round % kSlots * (kCells * 4 * sizeof(Vertex));
        write_vertices(corners, round);
        sync(mode.sync, corners, kCells * 4 * sizeof(Vertex));
        vertices += read_as_vertices(corners, round);
    }
    say("[cache] mode=%s matrices_us=%u fill_256k_us=%u texture_bad=%u copy_bad=%u vertex_bad=%u", mode.name,
        static_cast<unsigned>(matrices_us), static_cast<unsigned>(fill_us), static_cast<unsigned>(texture),
        static_cast<unsigned>(copy), static_cast<unsigned>(vertices));
}

}  // namespace

extern "C" void gxb_mem_cache_test(void* d3d_device, uint64_t (*time_ns)(void)) {
    device = static_cast<IDirect3DDevice8*>(d3d_device);
    now_ns = time_ns;
    for (int mode = 0; mode < 3; ++mode) {
        buffers[mode] = static_cast<uint8_t*>(gxb_mem_take("frame", "cache test", GXB_POOL("frame", 256 * 1024), 0, mode));
        memset(buffers[mode], 0, kBuffer);
    }
    static Matrix bones[64];
    Matrix view = {};
    for (uint32_t i = 0; i < 64; ++i) {
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 4; ++column) bones[i][row][column] = static_cast<float>(i + 1) * 0.01f + (row == column);
        }
    }
    for (int row = 0; row < 3; ++row) view[row][row] = 1.0f;

    say("[cache] start: %u rounds of %u pixels, %u pixels and %u cells for each mode", static_cast<unsigned>(kRounds),
        static_cast<unsigned>(kSide * kSide), static_cast<unsigned>(kSide * kSide), static_cast<unsigned>(kCells));
    plain_state();
    for (const Mode& mode : kModes) test_mode(mode, view, bones);
    test_readback();
    for (uint8_t* buffer : buffers) gxb_mem_give(buffer);
    say("[cache] done");
}

// SPDX-License-Identifier: GPL-3.0-only
//
// What src/hw/splash.cpp uses of Direct3D, for tests/splash/film.cpp, which has the functions. Names and arguments as in the XDK's.
#pragma once

#include <stdint.h>

using DWORD = uint32_t;
struct D3DResource {
    DWORD Common, Data, Lock;
};
struct D3DSurface : D3DResource {};
struct IDirect3DDevice8 {
    void BlockUntilVerticalBlank();
};
D3DSurface* D3DDevice_GetDepthStencilSurface2();
D3DSurface* D3DDevice_GetBackBuffer2(int which);
void D3DResource_Release(D3DResource* resource);
DWORD* D3DDevice_BeginPush(DWORD words);
void D3DDevice_EndPush(DWORD* end);
DWORD D3DDevice_InsertFence();
bool D3DDevice_IsFencePending(DWORD fence);
void D3DDevice_Swap(DWORD flags);
void D3DDevice_BlockUntilIdle();

// Proves the toolchain: a virtual call, a static constructor, math and a Direct3D 8 device, built with ThinLTO.
// On a console it fades the screen between two colors. F02 replaces this as the program build.py makes.
#include <math.h>
#include <xtl.h>

namespace {

class Shade {
public:
    virtual ~Shade() = default;
    virtual D3DCOLOR at(float t) const = 0;
};

class Blue final : public Shade {
public:
    D3DCOLOR at(float t) const override { return D3DCOLOR_XRGB(0, 0, static_cast<int>(64 + 64 * t)); }
};

class Violet final : public Shade {
public:
    D3DCOLOR at(float t) const override { return D3DCOLOR_XRGB(static_cast<int>(64 * t), 0, 96); }
};

Blue blue;
Violet violet;
const Shade* volatile shades[] = {&blue, &violet};  // volatile keeps the calls virtual

}  // namespace

int main() {
    IDirect3D8* d3d = Direct3DCreate8(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS mode = {};
    mode.BackBufferWidth = 640;
    mode.BackBufferHeight = 480;
    mode.BackBufferFormat = D3DFMT_X8R8G8B8;
    mode.BackBufferCount = 1;
    mode.SwapEffect = D3DSWAPEFFECT_DISCARD;
    mode.FullScreen_RefreshRateInHz = 60;

    IDirect3DDevice8* device = nullptr;
    if (!d3d || FAILED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, D3DCREATE_HARDWARE_VERTEXPROCESSING, &mode, &device))) {
        for (;;) {
            Sleep(1000);
        }
    }
    for (unsigned frame = 0;; ++frame) {
        const Shade* shade = shades[(frame / 256) & 1];
        device->Clear(0, nullptr, D3DCLEAR_TARGET, shade->at(0.5f + 0.5f * sinf(frame * 0.05f)), 1.0f, 0);
        device->Present(nullptr, nullptr, nullptr, nullptr);
    }
}

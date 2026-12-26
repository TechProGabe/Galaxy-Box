// The screen, for src/hw/ only: what needs Direct3D's types. Everyone else uses gxb/video.h. src/hw/video.cpp.
#pragma once

#include <stdint.h>
#include <xtl.h>

namespace gxb::video {

// `draws`: the GX layer's driver will run on this device, so it gets its buffers. False: no 640x480 mode.
bool open(bool draws);

extern IDirect3DDevice8* device;
extern char text[32];  // for the loading screen

struct Picture {
    uint32_t* pixels;
    uint32_t pitch;
};
// The picture that is on the screen, or will be with the next vertical blank. Right after the GPU has finished it
Picture on_screen();
// In words, what the video chip's table makes of the colors on their way out. Reads the chip, in less than a millisecond
void describe_table(char (&to)[80]);

extern Picture pictures[2];  // where Direct3D's two color buffers are, once both have been drawn to

// The loading screen, drawn by the CPU. show() waits in the kernel until the picture is on the screen, so the game's threads
// must not run yet.
Picture begin();
void show();

}  // namespace gxb::video

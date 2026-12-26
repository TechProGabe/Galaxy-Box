// SPDX-License-Identifier: GPL-3.0-only
//
// The loading screen's picture (U05): a dark cube breaks open and its points become a spiral galaxy, which is the progress bar.
//
// This part knows no Direct3D and no clock: it fills a vertex buffer once, and makes the push-buffer words of one picture. So
// tests/splash draws it on the made-up console's graphics chip. Everything is points, lines and a few quads through one vertex
// program. A picture is some hundred words, whatever the number of stars.
//
// Memory: kMemory bytes from the caller, contiguous. Only written, and in order, so write-combined memory is right.
#pragma once

#include <stdint.h>

namespace gxb::splash {

constexpr uint32_t kMemory = 440 * 1024;
constexpr uint32_t kMostWords = 1200;  // of one picture
constexpr uint32_t kMostBad = 32;

struct Look {
    float seconds;      // since the first picture
    float progress;     // 0 to 1: how much of the galaxy is there
    float open;         // 0 to 1: the cube, closed to broken
    float dive;         // 0 to 1: through the core and into the game
    const float* bad;   // damaged pieces of what is being checked, each by its progress: they burn red. At most kMostBad
    uint32_t bad_count;
    bool wide;          // the TV shows the picture 16:9
    const char* first;  // stands where the title and the step will be, until it has faded. May be null
    float first_light;  // 1 to 0. The title and the step come when it is 0
    const char* title;  // may be null
    const char* step;   // two lines of 33 characters, '\n' between them. May be null
    const char* error;  // instead of `step`: the scene stands still and dark, with this in large letters
};

struct Surface {  // the color buffer to draw into, as the chip sees it
    uint32_t color, pitch, depth, depth_pitch;
};

// How many of the words can go to the chip in one block of at most `most`. Never up to the middle of a primitive: whoever is asked for
// room for the next block may first write a state word there, which stops the console.
uint32_t piece(const uint32_t* words, uint32_t n, uint32_t most);

class Scene {
  public:
    // memory: 4-byte aligned, kMemory bytes. gpu: the chip's address of it
    void start(void* memory, uint32_t gpu);
    // The words of one picture. Returns how many, at most kMostWords. Two pictures' vertices are kept, so the chip may still be
    // drawing the one before, but not the one before that
    uint32_t picture(const Look& look, const Surface& to, uint32_t* words);

  private:
    struct Vertex {
        float x, y, z, birth;
        uint32_t color;
        float end;  // 1: the far end of a star's line
    };
    static_assert(sizeof(Vertex) == 24, "Vertex");
    struct Camera {
        float across, down, middle_x, middle_y, distance;
    };
    class Words;
    uint32_t text(Vertex* to, uint32_t room, const char* words, int y, int scale, uint32_t color, int most_lines) const;
    uint32_t burning(Vertex* to, const Look& look) const;
    uint32_t cube(Vertex* to, const Look& look, const Camera& eye) const;

    uint8_t* memory_ = nullptr;
    uint32_t gpu_ = 0;
    uint32_t turn_ = 0;  // which half of what changes from picture to picture
};

}  // namespace gxb::splash

// SPDX-License-Identifier: GPL-3.0-only
//
// The loading screen's picture (U05): a cube bursts, and a black hole opens in its place. The disc around the hole is the progress.
//
// This part knows no Direct3D and no clock: it fills a vertex buffer once, and makes the push-buffer words of one picture. So
// tests/splash draws it on the made-up console's graphics chip. The stars turn in the chip: a picture is some hundred words, whatever
// their number.
//
// Memory: kMemory bytes from the caller, contiguous and on 128 bytes, for the textures. Only written, and in order, so write-combined
// memory is right.
#pragma once

#include <stdint.h>

namespace gxb::splash {

constexpr uint32_t kMemory = 440 * 1024;
constexpr uint32_t kMostWords = 1600;  // of one picture
constexpr uint32_t kMostBad = 32;
constexpr float kFallen = 0.45f;

struct Look {
    float seconds;      // since the first picture
    float progress;     // 0 to 1: how much of the disc is there
    float open;         // 0 to 1: the cube, whole, falling in on itself until kFallen, and from there to eight pieces on their orbits
    float dive;         // 0 to 1: into the hole and into the game
    const float* bad;   // damaged pieces of what is being checked, each by its progress: they burn red. At most kMostBad
    uint32_t bad_count;
    bool wide;          // the TV shows the picture 16:9
    const char* first;  // stands alone under the cube until it has faded, with a small second line behind '\n'. May be null
    float first_light;  // 1 to 0. Then on to -1, while the title and the step come
    const char* title;  // may be null
    const char* step;   // two lines, '\n' between them. Of the first, what is behind ", " stands on the right. May be null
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
    // memory: kMemory bytes on 128. gpu: the chip's address of it
    void start(void* memory, uint32_t gpu);
    // The words of one picture. Returns how many, at most kMostWords. Two pictures' vertices are kept, so the chip may still be
    // drawing the one before, but not the one before that
    uint32_t picture(const Look& look, const Surface& to, uint32_t* words);

  private:
    struct Star {  // distance / kFarthest, angle in whole turns, height, nothing
        int16_t at[4];
        uint32_t color;
    };
    struct Glow {  // the corner of a soft light that goes around like a star
        Star star;
        int16_t corner[2];
    };
    struct Flat {  // in pixels
        float x, y;
        int16_t corner[2];
        uint32_t color;
    };
    struct Dot {  // of a letter in an error's message
        int16_t x, y;
        uint32_t color;
    };
    static_assert(sizeof(Star) == 12 && sizeof(Glow) == 16 && sizeof(Flat) == 16 && sizeof(Dot) == 8, "vertices");
    struct Camera;
    struct Piece;
    struct Memory;  // what lies where
    class Words;
    static Star star(float distance, float turns, float height, uint32_t color);
    static Flat* stroke(Flat* to, float ax, float ay, float bx, float by, float half, uint32_t color, bool ends);
    static float write(Flat*& to, const Flat* end, const char* words, uint32_t length, float x, float y, float high, float half, uint32_t color, bool ends);
    bool news(const char* a, const char* b, const char* c);
    static uint32_t dots(Dot* to, uint32_t room, const char* words, int y, int scale, uint32_t color, int most_lines);
    static int pieces(Piece* to, const Look& look, float opened, float progress, const Camera& eye);
    static Flat* cube(Flat* to, uint32_t& lines, const Piece& piece, const Camera& eye);

    uint8_t* memory_ = nullptr;
    uint32_t gpu_ = 0;
    uint32_t turn_ = 0;               // which half of what changes from picture to picture
    const char* title_ = nullptr;     // the one whose strokes are in the memory
    uint32_t title_count_ = 0;
    uint32_t said_ = 0, said_key_ = 0;  // where the small words are, and which
    uint32_t said_counts_[3] = {}, said_scale_ = 0;
};

}  // namespace gxb::splash

// SPDX-License-Identifier: GPL-3.0-or-later
//
// Draws what the push buffer says into the made-up console's memory (card H02): vertex programs, triangles, lines and points,
// textures, register combiners, fog, tests and blending. The same things as tests/nv2a/picture.h, which is the plainer of the two and
// the one to believe; this one is for whole games: fast, on several threads, with clipping. `play compare` draws a picture with both.
//
// A thing it can't draw doesn't stop the game: it's counted in `notes`, and the draw goes on without it.
// The same words make the same pictures, on any computer and with any number of threads: only +, -, *, / and square roots.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace painter {

using u8 = uint8_t;
using u32 = uint32_t;
using u64 = uint64_t;

typedef float f4 __attribute__((vector_size(16)));

class Workers {
  public:
    explicit Workers(unsigned n);
    ~Workers();
    void each(unsigned jobs, const std::function<void(unsigned)>& f);  // f(0) to f(jobs - 1), and waits

  private:
    void work();
    std::vector<std::thread> threads_;
    std::mutex lock_;
    std::condition_variable start_, done_;
    const std::function<void(unsigned)>* f_ = nullptr;
    unsigned jobs_ = 0, next_ = 0, left_ = 0;
    bool end_ = false;
};

struct Vertex {
    double x, y, z, w;  // place on the screen times w, and w
    float at[7][4];     // D0, D1, fog, T0 to T3
};

struct Texture {
    struct Level {
        int w, h;
        std::vector<u32> texels;  // A8R8G8B8
    };
    std::vector<Level> levels;
    u64 sum = 0;
    u32 used = 0;
};

struct Pipe;  // the registers, made ready for one draw

// Looks at every pixel that is seen, beside the combiners: tests/console/judge.h.
class Judge {
  public:
    struct Pixel {
        int color[4];
        bool pass;      // the alpha compare
        u32 why;        // a bit for each reason that count() tells apart
    };
    struct Count {
        u64 pixels = 0, sum = 0, seen = 0, clear = 0;  // sum: of the largest difference in a pixel. seen: more than 3 off. clear: more than 15
        int64_t brighter = 0;                          // of all three colors, ours less its
        u32 most = 0;
        u32 why[4] = {};                               // pixels more than 3 off with this bit
        u32 other_test = 0;                            // the alpha compare went the other way
    };
    bool draws = false;  // the picture gets this one's colors instead of the combiners'

    virtual ~Judge() = default;
    virtual void reached(u32 number) = 0;          // the number of a draw: src/sdk/gx/told.h
    virtual bool begin(const u32* registers) = 0;  // for one draw. False: it can't be judged
    virtual Pixel pixel(const f4 texels[4], const f4 colors[2]) const = 0;  // before fog. From several threads, as count()
    virtual void count(Count& to, const u8 ours[4], const u8 theirs[4], const Pixel& p, bool other_test) const = 0;
    virtual void end(const std::vector<Count>& counts, u64 pixels) = 0;  // pixels: that this draw changed. After every draw, judged or not
};

class Painter {
  public:
    Painter(u8* memory, u32 bytes, unsigned threads);
    ~Painter();

    // Every method of the 3D class. `library`: Direct3D setting itself up, with methods that the driver never sends.
    void method(u32 at, u32 v, bool library);

    std::function<void(u32 at, u32 bytes, const char* what)> reads;  // told of textures and vertices, before it reads them
    Judge* judge = nullptr;         // for each pixel that is seen
    bool judging = false;           // now
    bool drawing = true;            // false: draws are left out. Clears never are
    bool depths = false;            // while draws are left out: still do what they do to depth and stencil, which can be counted
    u32 draws = 0;                  // since somebody set them to 0, drawn or not
    u64 pixels = 0;
    bool counting = false;          // ZPASS_PIXEL_COUNT_ENABLE
    u64 counted = 0;                // pixels that passed the tests for depth, stencil and alpha since CLEAR_REPORT_VALUE
    std::map<std::string, u32> notes;    // what it couldn't do, and methods or values that the console's list doesn't have
    std::map<u32, u32> methods;          // how often each was sent
    static bool is_library(u32 at);      // one of Direct3D's own

  private:
    struct Instruction;
    void note(const std::string& what) { ++notes[what]; }
    u8* memory(u32 at, u32 bytes);
    u32 reg(u32 at) const { return reg_[at / 4]; }
    float real(u32 at) const;
    void draw(u32 primitive);
    void clear();
    void decode();                       // the vertex program
    void shade(const float in[16][4], Vertex& out);
    bool fetch(u32 index, float in[16][4]);
    bool ready(Pipe& p);
    const Texture* texture(u32 unit);
    void corner(const Vertex& a, const Vertex& b, const Vertex& c, bool cull);
    void flat(const Vertex& a, const Vertex& b, const Vertex& c, bool cull);
    void line(const Vertex& a, const Vertex& b);
    void point(const Vertex& a);

    u8* memory_;
    u32 bytes_;
    Workers workers_;
    u32 reg_[0x2000 / 4] = {};
    float constants_[192][4] = {};
    u32 program_[136][4] = {};
    u32 constant_at_ = 0, constant_word_ = 0, program_at_ = 0, program_word_ = 0;
    std::vector<Instruction> code_;
    bool code_old_ = true;
    u32 inputs_ = 0;                     // vertex slots that the program reads
    float current_[16][4];
    u32 primitive_ = 0;
    std::vector<u32> indices_;
    std::vector<Vertex> immediate_;
    std::vector<Vertex> vertices_;
    std::map<u64, Texture> textures_;
    struct Triangle;
    std::vector<Triangle> triangles_;
    u64 area_ = 0;
    int left_ = 0, top_ = 0, right_ = 0, bottom_ = 0;
    u32 draw_number_ = 0;
};

}  // namespace painter

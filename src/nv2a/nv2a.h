/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The driver under the GX state layer (card G03): push buffer, fences, vertex ring, screen copies, presenting, and
 * what is measured about them. docs/renderer.md, "The driver", says how it fits together.
 *
 * Everything but device.cpp and the test program's loop is plain C++ that sees the graphics chip only through Gpu,
 * so tests/nv2a runs the same code against a model of the chip.
 *
 * Runs on the thread that draws. Exceptions: dump() may be called from anywhere, at any time. */
#ifndef GXB_NV2A_H
#define GXB_NV2A_H

#include "sdk/gx/backend.h"

namespace gxb {
namespace nv2a {

/* What is drawn into now. Addresses as the chip sees them. */
struct Surfaces {
    uint32_t color, depth;
    uint32_t color_pitch, depth_pitch;
    uint32_t format;              /* NV097_SET_SURFACE_FORMAT */
    uint16_t width, height;
};

/* The only way to the hardware. On the console these are Direct3D's own push-buffer calls (device.cpp). */
struct Gpu {
    uint32_t* (*begin)(uint32_t words);   /* contiguous room; may wait, and then calls wait_began(WAIT_PUSH) */
    void (*end)(uint32_t* p);
    void (*kick)();
    uint32_t (*fence)();                  /* also kicks. Never 0 */
    bool (*pending)(uint32_t fence);      /* cheap: reads ordinary memory */
    void (*swap)();                       /* queues the flip and turns to the other color buffer */
    void (*surfaces)(Surfaces* s);
    uint64_t (*now)();                    /* ns; about a microsecond a call, so never per draw */
    void (*relax)();                      /* between two looks at a fence: lets other threads run */
    void (*sync)();                       /* gxb_mem_gpu_sync(): what the CPU wrote to memory is there for the GPU */
    uint32_t (*reg)(uint32_t offset);     /* a register of the chip, from its first */
    const uint32_t* push;                 /* the push buffer, only read by dump() */
    uint32_t push_gpu, push_bytes;
    /* f changes texels, in place or in a copy of them, and the next sync() makes the GPU see them */
    void (*change)(uint32_t from, uint32_t to, uint32_t bytes, void (*f)(uint8_t* p, uint32_t bytes, unsigned how), unsigned how);
    /* Counts the pixels that pass the depth test between the first two calls. Neither waits. counted(): false until the chip has
     * written it. NULL: there are none */
    void (*count_begin)();
    void (*count_end)(unsigned place);
    bool (*counted)(unsigned place, uint32_t* pixels);
};

struct Config {
    Gpu gpu;
    uint8_t* ring;                        /* write-combined, contiguous */
    uint32_t ring_gpu, ring_bytes;
    uint8_t* copies;                      /* the same, 64-byte aligned. NULL: screen copies are dropped and logged */
    uint32_t copies_gpu, copies_bytes;
    uint32_t bends_gpu, bends_bytes;      /* room for gx::Driver's bends_gpu. 0: none */
    void (*log)(const char* line);
};

/* Sets the state the GX layer leaves to the driver, and hands the layer its driver and target. After it the program
 * may call GXInit, and may not call anything of Direct3D's that draws or sets state. */
void start(const Config& c);

/* Shows what was drawn. GXCopyDisp does this; other callers GXFlush() first. Then waits until the GPU is less than a
 * frame behind, so input is never older than that. */
void present();

/* Textures or meshes were written this very frame and are drawn before the next one. Without this they may be drawn with
 * holes: the driver empties the CPU's caches only once a frame, before its first command. */
void data_written();

/* --- waits ------------------------------------------------------------------------------------- */
enum Wait : uint8_t {
    WAIT_NONE,
    WAIT_PUSH,      /* the push buffer is full */
    WAIT_FENCE,     /* the GX layer: a ring segment still being read, or GXDrawDone */
    WAIT_FRAME,     /* the GPU is a whole frame behind */
    WAIT_FLIP,      /* inside the swap */
    WAIT_OTHER,     /* anything else of Direct3D's */
    WAIT_KINDS
};
void wait_began(Wait why);                /* from Direct3D's wait callback */

/* --- measurements ------------------------------------------------------------------------------ */
struct Frame {
    uint32_t number;
    uint32_t frame_us;                    /* from one present to the next */
    uint32_t cpu_us;                      /* of that, not spent waiting */
    uint32_t wait_us[WAIT_KINDS];
    uint32_t waits;
    uint32_t sync_us;                     /* emptying the CPU's caches; part of cpu_us */
    uint32_t push_bytes, ring_bytes;
    uint32_t draws, joined, vertices;
    uint32_t copies, copy_pixels;         /* screen copies, and the pixels drawn for them */
};
extern Frame last;                        /* the frame before the current one */

struct Marks {                            /* the most seen since start() */
    uint32_t push_bytes, ring_bytes;      /* in one frame */
    uint32_t push_behind;                 /* bytes the GPU had not read when a frame was presented */
    uint32_t frame_us, cpu_us;
    uint32_t wait_us;                     /* one wait */
    uint32_t sync_us;
    uint32_t copies_bytes;                /* held at one time */
    uint32_t copies_early;                /* times one had to go in the picture that used it. Not a mark: all since start() */
    uint32_t copy_pixels;                 /* in one frame */
    uint32_t draws, joined;               /* the frame with the most draws, and how many of those were joined to the one before */
};
extern Marks most;

/* Writes the marks and every wait since the last report, with its length and reason. present() does it every
 * kReportFrames, because a line in the log can cost more than the wait it tells of. */
enum { kReportFrames = 600 };
void report();

/* --- when the GPU hangs ------------------------------------------------------------------------- */
/* For the reports in src/hw/crash.cpp: the chip's status, what the driver was doing, and the push-buffer words around the
 * place the GPU has reached. No heap, no lock, no waiting, no Direct3D, 200 bytes of stack; safe before start(). */
void dump(void (*print)(const char* format, ...));

/* --- tiled memory ------------------------------------------------------------------------------ */
/* What the chip's registers say about a surface. */
struct Tile {
    bool valid;                           /* a tile covers the surface's first byte */
    bool whole;                           /* and all the others, and has the surface's pitch */
    bool depth;                           /* the tile is laid out for depth */
    bool compressed;                      /* depth compression is on for it */
    bool drawing_agrees;                  /* the drawing engine's copy says the same as the memory controller's */
    uint8_t index;
};
Tile read_tile(uint32_t (*reg)(uint32_t), uint32_t address, uint32_t bytes, uint32_t pitch);
/* Reads back and logs both surfaces. False: one isn't tiled as it should be, or depth isn't compressed. Drawing is right
 * either way, only slower. */
bool check_tiles(uint32_t (*reg)(uint32_t), const Surfaces& s);
extern bool tiled;                        /* what check_tiles said when the device started */

/* --- between the driver's own files ------------------------------------------------------------- */
extern Config config;
void log_line(const char* format, ...) __attribute__((format(printf, 1, 2)));
/* Copies of depth are taken from the depth buffer's own bytes, instead of reading as near. Nobody knows whether the chip's texture
 * units see what depth compression left there, so only the graphics test sets this, to find out. */
extern bool read_depth;
void count_copy(uint32_t pixels);
void copy_reset();
void copy_texture(const gx::Copy& c);
bool copy_into(const gx::Copy* c);
const GxbTexture* copy_find(const gx::TexQuery& q);
void copy_done(const void* image);
bool copy_bent_far(uint32_t gpu);
/* What a copy that draws bend is kept as. In a linear one the chip's bump matrix ends at 8 pixels, in a swizzled one at 8 pictures.
 * The console has shown BEND_565 as it should be (GB22, page 12). BEND_LINEAR cuts a bend at 8 pixels. */
enum BendCopy : uint8_t { BEND_LINEAR, BEND_565, BEND_8888 };
extern BendCopy bend_copy;
void copy_bends(const void* image, bool yes);     // the same said beforehand, by the game's pointer
void copy_forget(uintptr_t start, uint32_t bytes);

} /* namespace nv2a */
} /* namespace gxb */
#endif

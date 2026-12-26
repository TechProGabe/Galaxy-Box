/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What the GX state layer needs from the graphics card's driver (G03, src/nv2a/), and what the rest of the port may
 * ask of the layer. The layer writes NV097 methods itself; the driver owns the push buffer, memory, targets and
 * presenting. Tests use a recording driver, tests/gx/recorder.h.
 *
 * Nothing here is called per vertex, and nothing allocates. All calls come from the thread that draws, except
 * gx_poll(), which one other context may call. */
#ifndef GXB_GX_BACKEND_H
#define GXB_GX_BACKEND_H

#include "libc.h"

#include <stddef.h>
#include <stdint.h>

#include "gxb/mesh.h"
#include "gxb/texture.h"

namespace gxb {
namespace gx {

/* GXCopyTex or GXCopyDisp. Everything drawn so far has been pushed. The driver makes sure of the rest: that the
 * GPU has finished writing the source before it reads it. Clearing afterwards is the layer's work. */
struct Copy {
    const void* dest;      /* the game's pointer. It is the texture's name from now on: see Driver.texture */
    uint16_t x, y, w, h;   /* source, target pixels */
    uint16_t tex_w, tex_h; /* what the game believes it gets */
    uint16_t full_w, full_h; /* the same in target pixels. x, y, w, h end where the target does, these don't */
    const void* from;      /* not the screen but an earlier copy, all of it, drawn at tex_w x tex_h: gxb_copy_again() */
    uint8_t display;       /* 1: GXCopyDisp, the frame is ready to show */
    uint8_t format;        /* GXTexFmt; bit 4 set: depth, bit 5: GX_CTF_* */
    uint8_t half;          /* averaged down to half size */
    uint8_t gamma;         /* GXGamma */
};

/* A texture the game made itself, so its pointer doesn't lead to a GxbTexture: a copy of the screen, or texels
 * written by the CPU. */
struct TexQuery {
    const void* image;
    const void* palette;   /* NULL without one */
    uint16_t width, height, palette_entries;
    uint8_t format, palette_format;
};

struct Driver {
    /* --- push buffer --- */
    uint32_t* (*room)(uint32_t words); /* where to write next, with contiguous room. At most kMaxRoom */
    void (*pushed)(uint32_t* end);     /* the layer wrote up to here */
    void (*kick)();                    /* let the GPU run what is pushed */

    /* --- fences: numbers of points in the push buffer --- */
    uint32_t (*fence)();               /* after everything pushed so far */
    bool (*passed)(uint32_t fence);
    void (*wait)(uint32_t fence);      /* kicks first */

    /* --- vertices --- */
    uint8_t* ring;                     /* write-combined, only ever written, in order */
    uint32_t ring_gpu;                 /* its address for NV097_SET_VERTEX_DATA_ARRAY_OFFSET */
    uint32_t ring_size;                /* a multiple of 4096; kRingSize is what the game needs. The last kPaletteBytes of it are for the
                                          three palettes of fonts, written once, in gx_set_driver() */

    /* --- textures and copies --- */
    const GxbTexture* (*texture)(const TexQuery& q); /* NULL: don't know it. Filters and wrap modes in the answer
                                                        are replaced by the game's */
    void (*copy)(const Copy& c);
    void (*copy_done)(const void* image);            /* may be NULL. The game won't read this copy again */
    bool (*into)(const Copy* c);                     /* may be NULL. Drawing goes to a texture named c->dest, tex_w x tex_h;
                                                        c NULL: to the screen again. False: no room, nothing changed */

    /* --- may be NULL --- */
    void (*let_go)(const void* start, uint32_t bytes); /* the game's memory there is about to be freed: forget its copies */
    void (*data_written)();                            /* gx_data_written() */
    bool (*peek)(uint16_t x, uint16_t y, uint32_t* depth24, uint32_t* argb);
    /* Copies converted texels, unless `to` is `from`, and runs f on them there: an indirect texture's are written once in the form
     * that the GPU bends with. It has to see to it that the GPU reads the new ones. Without it nothing is bent */
    void (*change_texels)(uint32_t from, uint32_t to, uint32_t bytes, void (*f)(uint8_t* p, uint32_t bytes, unsigned how), unsigned how);
    uint32_t bends_gpu, bends_bytes;                 /* room for the second form of textures that are drawn and also bend; may be 0 */
    /* A draw bends this texture, a copy, farther than the GPU can with coordinates in pixels. From now on copy() makes it with
     * coordinates of 0 to 1. False: it isn't a copy, or it already has them */
    bool (*bent_far)(uint32_t gpu);
    void (*copy_bends)(const void* image, bool yes); /* may be NULL. Said before a copy: draws will bend it, or not */
    void (*log)(const char* line);                   /* without a driver, lines go to gxb_log_stub() */
    /* Visibility counts: all three or none. What passes the depth test between the first two, which don't wait, is counted
     * into a place, 0 to kCounts - 1. Nothing says when it is there but a fence after it; false: not yet */
    void (*count_begin)();
    void (*count_end)(unsigned place);
    bool (*counted)(unsigned place, uint32_t* pixels);
};

enum {
    kMaxRoom = 512,
    /* The game's own drawing is about 1,000 particles of 4 vertices x 24 bytes, ropes, water rings and layouts:
     * under 200 KB a frame by the counts in its source. Two frames can be in flight. To be measured (stats). */
    kRingSize = 512 * 1024,
    kPaletteBytes = 3 * 1024,
    /* Program caches and scratch, taken from the start of the block the game passes to GXInit for the FIFO, which
     * has no other use here */
    kTevCache = 48 * 1024, kVpCache = 40 * 1024, kListSize = 46 * 1024, kWork = 25600,
    kFifoUsed = kTevCache + kVpCache + kListSize + kWork,
    kCounts = 256
};

/* The part of the target that stands for GX's embedded frame buffer. */
struct Target {
    float x, y;            /* where EFB pixel 0, 0 is */
    float sx, sy;          /* target pixels per EFB pixel */
    uint16_t width, height;
    float zmax;            /* 2^24 - 1, or 2^16 - 1 */
    uint8_t dither;        /* 16-bit colors: do what GXSetDither says */
};

/* Counting the pixels that pass the depth test. Every count has a number, one more than the last, and never 0. Its answer can be had
 * once the program has waited for the GPU for other reasons (GXWaitDrawDone, GXDrawDone) at a point after it, so for the game's
 * steps it comes in the same step however fast the GPU was. */
bool gx_count_begin();                 /* false: the driver can't, or a display list is being recorded */
uint32_t gx_count_end();
enum Counted { COUNT_LATER, COUNT_LOST, COUNT_THERE };   /* LOST: kCounts others came after it, or there is no driver */
Counted gx_counted(uint32_t number, uint32_t* pixels);

void gx_set_driver(const Driver* d);   /* before GXInit. NULL: calls keep state, draws are dropped and logged */
void gx_set_target(const Target& t);   /* default: 640 x 480, one to one, Z24 */
/* Display lists hold physical addresses, cut to 29 bits for textures. base holds the rest. Default: that of the
 * block passed to GXInit. */
void gx_set_memory(uintptr_t base);

/* Somebody else used the GPU. Call GXFlush() before they do: a draw may still be waiting for one to join it. */
void gx_kicked();                                /* the GPU may draw all that was pushed so far, while vertices are still being written */
enum { RING_BREAK = 1, RING_GAP = 2, RING_LINE = 128 };
extern uint8_t gx_ring_guard;                    /* what is done about it: the GPU forgets its lines, and the next vertices begin on others. Changed by tests only */
void gx_state_lost();                            /* any state: everything is sent again */
void gx_constants_lost(unsigned row, unsigned n); /* only vertex constants, as D3D8's viewport does (0, 2) */

/* Calls the draw-done and draw-sync callbacks that are due. From the vertical blank, or anywhere outside GX calls. */
void gx_poll();

/* --- converted meshes (G06) ---
 * Draws with GX's current state, but vertices and indices that are ready in GPU memory. */
struct Mesh {
    const GxbMeshLayout* layout;
    uint32_t gx_attrs;       /* GxbMeshShape.gx_attrs */
    uint32_t gpu;            /* address of vertex 0 */
    uint16_t slots;          /* bit n: palette slot n is used. 1 without PNMTXIDX, then GXSetCurrentMtx's matrix */
    const uint32_t* words;   /* push-buffer words that begin, index and end; copied once per pass */
    uint32_t nwords;
    const float* center = nullptr;   /* of a sphere around everything slot 0's matrix (or the current one) places. Null: always draw */
    float radius = 0;
};
/* Palette slots hold 3x4 matrices. Slots 0 to 9 are GX_PNMTX0 to 9; 10 to 15 exist only here. */
void gx_load_slot(unsigned slot, const float pos[3][4], const float nrm[3][3]);
void gx_draw_mesh(const Mesh& m);
/* Fur: until gpu is 0, each vertex of a mesh is moved by one more stream, 8 bytes a vertex: x, y, z over 32767, times length, or
 * times 1 where the fourth number is 1. */
void gx_set_shell(uint32_t gpu, float length);

/* --- memory the game frees (M05) ---
 * src/hw/gpu_free.cpp is the way in, with the waiting. From here on nothing in the layer knows of [start, start + bytes), and
 * nothing drawn later may read it. Call with interrupts off, from a thread that main can't have been stopped by.
 *   LET_GO_FREE  the GPU doesn't read it either
 *   LET_GO_WAIT  it will be done once *fence has passed
 *   LET_GO_BUSY  a call is waiting inside the layer: nothing happened, try again later */
enum LetGo { LET_GO_FREE, LET_GO_WAIT, LET_GO_BUSY };
LetGo gx_let_go(const void* start, uint32_t bytes, uint32_t gpu, uint32_t* fence);
bool gx_passed(uint32_t fence);

/* Textures or meshes were written in the middle of a picture that shows them. The CPU's cache is written back only once a picture, before its
 * first draw: without this call the GPU reads old memory in places (docs/renderer.md). What only the CPU reads needs none:
 * display lists, matrices and the game's vertex arrays. */
void gx_data_written();

/* --- counters and the census --- */
struct Stats {
    uint32_t draws, joined, vertices, dropped;      /* joined: added to the draw before */
    uint32_t words;                                 /* pushed */
    uint32_t tev_hits, tev_misses, tev_evicted;
    uint32_t vp_hits, vp_misses, vp_evicted, vp_uploads;
    uint32_t made_early;                            /* programs of both kinds, by gx_list_make(). Not in the misses */
    uint32_t ring_waits, ring_bytes;
    uint32_t culled;                                /* meshes outside the picture */
    uint32_t alpha_draws;                           /* made on top, for GXSetDstAlpha */
};
extern Stats gx_stats;

/* The shadows' volumes count in the stencil where they are behind the picture. Normally the depth test passes there; with this it
 * fails there, which comes to the same. For a console on which only one of the two works (the graphics test shows both). */
extern bool gx_stencil_on_fail;

/* What is being drawn, for the census and logs: a string that stays valid. */
void gx_name(const char* name);
/* One line per TEV state as tests/tev/run.py --states reads: hex, times used, name. States that fell out of the
 * cache go to the same function when that happens, so set it before drawing; gx_census_flush writes the rest. */
void gx_set_census(void (*line)(const char* text));
void gx_census_flush();

/* --- programs made while a stage loads (G16) ---
 * The layer remembers which programs each stage needed. The list is one block of memory; src/port/shaders.cpp keeps it in a file.
 * All of this is for main, between two pictures. While the block is read or written, none of it may be called. */
void* gx_list(uint32_t* bytes);            /* the block; null before GXInit */
uint32_t gx_list_taken();                  /* the block was filled from a file. Its number, 0: no good, and the list is empty */
void gx_list_seal();                       /* the block goes to a file next */
/* Another stage, by a hash of its name: notes what the last one needed, and starts on what this one did. True: there is news to save */
bool gx_list_stage(uint32_t name);
bool gx_list_note();                       /* the first half of that, in the middle of a stage */
bool gx_list_make(unsigned most);          /* makes up to that many of the stage's programs, fewer if they are long. False: all are there */

/* How often a named note (notes.def, or a stubbed call) came up; only the first is logged. For tests. */
uint32_t gx_note_count(const char* name);

} /* namespace gx */
} /* namespace gxb */
#endif

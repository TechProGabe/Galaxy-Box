/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The GX chip as its command stream sees it: the registers and matrix memory, and what changed since the last draw.
 *
 *   api.cpp, copy.cpp   GX calls: keep the SDK's own shadows and write commands, now or late, as the SDK does
 *   gd.cpp              GD calls: write commands into the game's display lists
 *   stream.cpp          commands from lists and raw FIFO writes, vertices -> hw_* below and the ring
 *   hw.cpp              the registers
 *   draw.cpp            registers -> NV2A, through cache.cpp
 *
 * There is one path for state: whatever its source, it ends in hw_bp, hw_cp or hw_xf. */
#ifndef GXB_GX_HW_H
#define GXB_GX_HW_H

#include "libc.h"

#include "backend.h"
#include "gx/tev/tev.h"
#include "gx/vp/vp.h"
#include "gx_sdk.h"

namespace gxb {
namespace gx {

/* --- notes --- */
enum NoteId {
#define NOTE(name, text) N_##name,
#include "notes.def"
#undef NOTE
    N_COUNT
};
void note(NoteId id, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0);
/* Bytes as hex, over as many lines as it takes, each ending as a note does with what is being drawn. Developer builds only */
void note_bytes(const char* name, uint32_t number, const void* bytes, uint32_t n);
void who_draws(char* to, uint32_t bytes);
/* a call that calls.def lists as a stub */
void stub(const char* call, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0);

/* --- registers --- */
enum : uint32_t {                 /* what changed */
    D_TEV = 1u << 0,              /* stages, alpha compare, blending, depth, masks */
    D_REG = 1u << 1,              /* TEV registers and constants */
    D_RASTER = 1u << 2,           /* culling, scissor, line and point size */
    D_TEXGEN = 1u << 3,           /* texgen registers, coordinate scales, matrix choice */
    D_TEXMTX = 1u << 4,           /* texture and post matrices */
    D_CHAN = 1u << 5,             /* channel control */
    D_COLOR = 1u << 6,            /* material and ambient */
    D_VIEW = 1u << 7,             /* projection, viewport */
    D_FOG = 1u << 8,
    D_VCD = 1u << 9,              /* vertex description or formats */
    D_MTX = 1u << 10,             /* position and normal matrices */
    D_TEX = 1u << 11,             /* textures: tex_dirty says which */
    D_ZTEX = 1u << 12,
    D_LIGHT = 1u << 16,           /* and the 7 above: light n */
    D_ALL = 0x00FF1FFF
};

enum { XF_MTX = 0, XF_NRM = 0x100, XF_POST = 0x160, XF_LIGHT = 0x260, XF_WORDS = 0x2E0 }; /* Hw.xfm, words */
enum { SLOTS = 16 };

struct Fog {
    uint8_t type;
    bool exact;                   /* the four are GXSetFog's; else worked out from the registers */
    float start, end, near, far;
};

struct Palette {                  /* loaded into the chip's texture memory */
    const void* p;
    uint16_t at, entries;         /* at: its place, as registers 0x65 and 0x98 count */
};

struct Hw {
    uint32_t bp[256];             /* values without the register number. E0..E7 are in reg and konst */
    int16_t reg[4][4];            /* PREV, REG0..2 */
    uint8_t konst[4][4];
    uint32_t mtx_index[2], vcd[2], vat[8][3], stride[16];
    const uint8_t* array[16];     /* from GX_VA_POS on */
    uint32_t xf[0x58];            /* 0x1000.. */
    uint32_t xfm[XF_WORDS];
    float extra_pos[6][3][4];     /* palette slots 10..15 */
    float extra_nrm[6][3][3];
    const void* image[8];
    Palette palettes[20];
    Fog fog;
    uint32_t bp_mask;             /* for the next BP write only */
    uint32_t dirty;
    uint8_t tex_dirty;
    uint8_t tex_asked;            /* maps whose texture the driver answered for: only good until its next copy */
    bool inside;                  /* waiting inside a call, so another thread may be running: gx_let_go() */
    uint64_t tex_rows;            /* rows of xfm that texture coordinates read: any other can change without D_TEXMTX */
    uint64_t pos_changed;         /* rows of position matrices, and of normal matrices, since the last draw */
    uint32_t nrm_changed;
    uint8_t slot_src[SLOTS];      /* what each palette slot in the constants came from: GX index, 0xFF nothing */
    uintptr_t memory;
    bool memory_set;
    const Driver* drv;
    Target target;
    Target screen;                /* the target while drawing goes into a texture (away) */
    bool away;
};
extern Hw hw;

void hw_reset();
void hw_bp(uint32_t v);           /* register number in the top byte */
/* Most writes of a material's list repeat what is there. Registers that do more than hold a value have ~0 in bp and never match. */
inline bool hw_bp_same(uint32_t v) { return hw.bp[v >> 24] == (v & 0xFFFFFF) && hw.bp_mask == 0xFFFFFF; }
void hw_cp(unsigned reg, uint32_t v);
void hw_xf(unsigned addr, const uint32_t* v, unsigned n);
void hw_matrices(unsigned slot, const float pos[3][4], const float nrm[3][3]);   /* GX_PNMTX0 + 3 * slot, both kinds */
void hw_array(unsigned i, const void* p);    /* exact pointers, where the caller has them */
void hw_image(unsigned map, const void* p);
void hw_palette(const void* p, unsigned at, unsigned entries);
const Palette* hw_palette_of(unsigned map);
void hw_let_go(uintptr_t start, uint32_t bytes);   /* forgets pointers into it */
void hw_fog(uint8_t type, float start, float end, float near, float far);
const Fog& hw_fog_now();
void fog_registers(unsigned type, float start, float end, float near, float far, uint32_t w[4]);   /* 0xEE.. */
const char* current_name();
const void* from_physical(uint32_t v);

inline uint32_t bits(uint32_t v, unsigned at, unsigned n) { return v >> at & ((1u << n) - 1); }
inline float as_float(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
inline uint32_t as_word(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
inline uint32_t swap32(uint32_t v) { return __builtin_bswap32(v); }

/* --- commands --- */
/* From memory: big-endian, as the GX chip reads them. */
void run_list(const void* list, uint32_t bytes);
/* One write to the FIFO */
void fifo(uint32_t v, unsigned bytes);

/* --- recording (GXBeginDisplayList) --- */
struct Recorder {
    uint8_t *start, *p, *end;     /* p past end: overflowed */
    bool on;
};
extern Recorder rec;
void rec_put(uint32_t v, unsigned bytes);
void bp(uint32_t v);              /* hw_bp or the recorder */
void cp(unsigned reg, uint32_t v);
void xf(unsigned addr, const uint32_t* v, unsigned n);

/* The SDK's side: registers it writes late, and its own copies */
void sdk_flush();
void sdk_reset();

/* --- vertices --- */
struct Layout {                   /* how the draw's vertices lie in the ring */
    uint8_t stride;
    uint8_t format[16], offset[16];
    uint32_t attrs;               /* GXB_GX_* */
};
void vtx_begin(unsigned prim, unsigned format, unsigned count);
void vtx_abandon();               /* a draw that never got all its vertices */
bool vtx_open();
void vtx_forget();                /* the ring or its driver changed */

/* --- drawing --- */
struct Source {                   /* one draw, whoever made it */
    const uint8_t* format;        /* per slot, GXB_NV_* */
    const uint8_t* offset;
    uint32_t stride;
    uint32_t attrs;
    uint32_t gpu;                 /* address of vertex 0 */
    uint16_t slots;
    uint8_t pos_frac;
    const uint8_t* tex_frac;      /* NULL: floats */
    uint8_t prim;                 /* GX primitive, 0: words */
    uint32_t count;
    const uint32_t* words;
    uint32_t nwords;
    uint32_t shell;               /* fur: address of vertex 0's way, 8 bytes each. 0: none */
    float shell_length;
};
bool draw_ready();
bool draw_outside(const float center[3], float radius, unsigned row);   /* with the matrix at that row: nothing of the sphere can show */                /* false: nothing would come of a draw now */
void draw(const Source& s);
void draw_flush();                /* push the draw that is being joined */
void draw_reset();                /* all GPU state unknown */
void draw_palettes();             /* writes the fonts' palettes for a new driver */
uint32_t draw_fence();            /* after everything drawn so far; draw_flush() first */
void draw_clear(const Copy& c, uint32_t rgba, uint32_t depth);
void draw_clear_alpha(uint8_t value);   /* all of the target's */
bool draw_stencil(uint8_t use);   /* GXB_STENCIL_*. Is there anything in it? */
void draw_stencil_clean();        /* there is nothing in it any more */
void draw_shown();                /* the frame buffer is another one now: nobody knows its alpha */
bool draw_setup(uint8_t* mem, uint32_t size);

/* --- the ring --- */
struct RingSpan { uint8_t* cpu; uint32_t gpu; };
bool ring_get(uint32_t bytes, uint32_t stride, RingSpan* out);

} /* namespace gx */
} /* namespace gxb */
#endif

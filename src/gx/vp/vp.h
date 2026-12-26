/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * NV2A vertex programs made from GX transform, lighting, texgen and fog
 * state (card G04). Started from Prime-X's xbox/src/hw/nv2a_vp.c and
 * nv2a_fog.c (429ece07, GPL-3.0-or-later, same owner).
 *
 * Use:  vp_resolve(state, &key, units)   GX state -> what the code depends on
 *       vp_hash(key)                     look it up in the cache
 *       vp_generate(key, &prog, &work)   only the first time a key is seen
 *       vp_put_*(rows, ...)              GX values -> constant rows
 *
 * docs/renderer.md has the rules, limits and instruction counts. No heap, no
 * platform headers, no static memory beyond the counters in vp_stats. */
#ifndef GXB_GX_VP_H
#define GXB_GX_VP_H

#include <stdint.h>

namespace gxb {

/* ---- constant rows (hardware index, 0..191) ----
 *
 * Fixed for every program, so a value that didn't change is never sent again
 * when the program changes. docs/mesh-format.md's budget, less one of its two
 * scale rows and four of its light rows. */
enum {
    VPC_PROJ = 0,    /* 4: projection with the viewport folded in (vp_put_proj) */
    VPC_K = 4,       /* 0, 1, point size, 2^-pos_frac (vp_put_k) */
    VPC_SHELL = 5,   /* fur: length and 1 - length of this shell, over 32767 (vp_put_shell) */
    VPC_CHAN = 6,    /* 4: material 0, ambient 0, material 1, ambient 1; 0..1 */
    VPC_LIGHT = 10,  /* 8 lights x 3: position, direction, color 0..1 */
    VPC_ATTN = 34,   /* lights 0-3 then 4-7, x 6: a0, a1, a2, k0, k1, k2; light n in lane n & 3 */
    VPC_SIZE = 46,   /* what 1 is in the coordinate that is even on the screen, s and t (vp_put_size) */
    /* 47..49 free */
    VPC_FOG = 50,    /* 3: numerator, denominator, curve (vp_put_fog) */
    /* 53..57 free. 58 and 59 are D3D8's own (D3DVS_XBOX_RESERVEDCONSTANT1, 2:
     * it writes the viewport there unless told D3DSCM_NORESERVEDCONSTANTS) */
    VPC_TEXGEN = 60, /* 4 units x 3 rows: s, t, q (vp_put_unit) */
    VPC_POST = 72,   /* 4 units x 3 rows: post matrix, when it can't be folded in */
    VPC_POS = 84,    /* 16 position matrices x 3 rows, c[A0 + VPC_POS] */
    VPC_NRM = 132,   /* 16 normal matrices x 3 rows, same A0; w ignored */
    VPC_END = 180
};

/* ---- input: GX state, in GX's own numbers ---- */

enum { VP_AF_SPEC = 0, VP_AF_SPOT = 1, VP_AF_NONE = 2 };  /* GXAttnFn */
enum { VP_DF_NONE = 0, VP_DF_SIGN = 1, VP_DF_CLAMP = 2 }; /* GXDiffuseFn */
enum { VP_TG_MTX3x4 = 0, VP_TG_MTX2x4 = 1, VP_TG_BUMP0 = 2, VP_TG_BUMP7 = 9, VP_TG_SRTG = 10 }; /* GXTexGenType */
enum {                                                    /* GXTexGenSrc */
    VP_TG_POS = 0, VP_TG_NRM = 1, VP_TG_BINRM = 2, VP_TG_TANGENT = 3, VP_TG_TEX0 = 4, VP_TG_TEX7 = 11,
    VP_TG_TEXCOORD0 = 12, VP_TG_TEXCOORD6 = 18, VP_TG_COLOR0 = 19, VP_TG_COLOR1 = 20
};

/* VpState.xform */
enum {
    VPX_GX = 0,      /* the vertex's palette matrix if attrs has PNMTXIDX, else palette slot 0 */
    VPX_DIRECT = 1,  /* no position or normal matrix: vertices already in view space (or VPC_PROJ holds
                        projection x model matrix, for unlit, unfogged draws) */
    VPX_SCREEN = 2   /* position is x, y in pixels, z in depth units, w: full-screen passes. No light or fog */
};
/* VpState.point */
enum { VPP_OFF = 0, VPP_PIXELS = 1, VPP_WORLD = 2 };      /* VPP_WORLD: point size / w */

struct VpChanState {     /* GXSetChanCtrl */
    uint8_t enable, amb_vtx, mat_vtx;  /* the two sources: 0 register, 1 vertex */
    uint8_t light_mask, diff_fn, attn_fn;
};

struct VpGenState {      /* GXSetTexCoordGen2; GX_TG_SRTG uses type and src only */
    uint8_t type, src;
    uint8_t normalize;
    uint8_t has_post;    /* post matrix isn't GX_PTIDENTITY */
    uint8_t identity;    /* matrix is GX_IDENTITY */
    uint8_t per_vertex;  /* TEXnMTXIDX in effect: the vertex's own matrix (mesh-format.md) */
    uint8_t post_q;      /* vp_post_q(post): what its third row makes of q */
    uint8_t pad;
};

struct VpState {
    uint32_t attrs;          /* GXB_GX_* bits: GxbMeshShape.gx_attrs */
    uint8_t xform;           /* VPX_* */
    uint8_t pos_scaled;      /* position is s16 with pos_frac != 0 */
    uint8_t nchans;          /* GXSetNumChans */
    uint8_t colors;          /* what this pass reads: bit 0 oD0, bit 1 oD1 */
    VpChanState chan[4];     /* COLOR0, COLOR1, ALPHA0, ALPHA1: GXChannelID's order */
    VpGenState gen[8];
    uint8_t ncoords;         /* texture units this pass feeds, 0..4 (card G01's splitter) */
    uint8_t coord[4];        /* the GX coordinate of each */
    uint8_t divide;          /* bit u: divide s and t by q here (bump-offset units don't) */
    uint8_t fixed;           /* bit u: the unit gets three constants, the fourth numbers of its rows, whatever coord says */
    uint8_t fog_type;        /* GXFogType */
    uint8_t fog_flat;        /* vp_put_fog's answer */
    uint8_t fog_range;       /* GXSetFogRangeAdj is on: approximated */
    uint8_t point;           /* VPP_* */
    uint8_t ang_one;         /* bit n: light n's a is (1, 0, 0) */
    uint8_t dist_one;        /* bit n: light n's k is (1, 0, 0), or (0, 0, 0) */
    uint8_t shell;           /* fur: slot 1 has a way for each vertex, s16 x4. By VPC_SHELL's length, or by 1 where w is 1 */
};

enum { VPQ_KEEP = 0, VPQ_ANY = 1, VPQ_ONE = 2 };          /* VpGenState.post_q */
static inline uint8_t vp_post_q(const float post[3][4]) {
    const float* r = post[2];
    if (r[0] != 0.0f || r[1] != 0.0f) return VPQ_ANY;
    if (r[2] == 1.0f && r[3] == 0.0f) return VPQ_KEEP;
    return r[2] == 0.0f && r[3] == 1.0f ? VPQ_ONE : VPQ_ANY;
}

/* ---- the key: canonical, 40 bytes, no padding ---- */

enum { VPM_PALETTE = 0, VPM_ONE = 1, VPM_DIRECT = 2, VPM_SCREEN = 3 }; /* VpKey.xform */
enum { VPF_OFF = 0, VPF_LIN = 1, VPF_EXP = 2, VPF_EXP2 = 3, VPF_FLAT = 4 }; /* VpKey.fog; FLAT is a bit */
enum { VPT_COPY = 1, VPT_MTX = 2, VPT_PALETTE = 3, VPT_COLOR = 4 };    /* VpUnit.kind */
enum {                                                                 /* VpUnit.flags */
    VPU_Q = 1,          /* q isn't 1 */
    VPU_NORMALIZE = 2,
    VPU_POST = 4,       /* VPC_POST is used */
    VPU_DIVIDE = 8,
    VPU_ST = 16,        /* 2x4 before the post step: its q is 1 */
    VPU_AS_IS = 32      /* the GPU won't divide it by q, so with VpKey.even it isn't made ready for that */
};
enum { VP_NO_SLOT = 0xFF };

struct VpUnit {
    uint8_t kind, slot, flags;   /* slot: vertex input, or color channel for VPT_COLOR */
};
enum { VPH_LIT = 1, VPH_AMB_VTX = 2, VPH_MAT_VTX = 4 };                /* VpHalf.flags */
struct VpHalf {
    uint8_t flags, lights, diff, attn;
};

struct VpKey {
    uint8_t xform, pos_scaled;
    uint8_t colors;              /* bit c: write oDc, bit 2 + c: as 0, because GX has the channel off */
    uint8_t nunits;
    uint8_t fog, point;
    uint8_t atten;               /* bit g: light group g needs its angle terms, bit 2 + g: distance terms */
    uint8_t has_nrm;
    uint8_t col_slot[2];         /* vertex input of each channel's color, VP_NO_SLOT: white */
    uint8_t shell;
    uint8_t even;                /* u + 1: unit u has VPU_DIVIDE, and everything is interpolated so that its s / q comes out right
                                    between vertices too: w is w / |q|, and the other units' s, t and q are over |q| */
    VpHalf half[4];              /* color 0, alpha 0, color 1, alpha 1 */
    VpUnit unit[4];
};
static_assert(sizeof(VpKey) == 40, "VpKey");

/* ---- output ---- */

enum { VP_MAX_INSNS = 136 };

enum VpError {
    VP_OK = 0,
    VP_E_ATTR,     /* no position */
    VP_E_RANGE,    /* a field holds a value GX doesn't have */
    VP_E_COORD,    /* more than 4 coordinates, or one past 7 */
    VP_E_INTERNAL  /* a bug here: the plain program was written instead */
};

/* what was approximated: VpProgram.approx, and vp_resolve's part in VpUnits.approx */
enum {
    VPA_LIGHTS = 1,     /* too long: the highest-numbered lights were left out, see lights_dropped */
    VPA_EMBOSS = 2,     /* GX_TG_BUMPn: the unshifted source coordinate */
    VPA_ATTR = 4,       /* a source the vertex doesn't have; light or fog on VPX_SCREEN vertices */
    VPA_FOG_RANGE = 8,  /* fog without GXSetFogRangeAdj's correction */
    VPA_TEXGEN = 16     /* a type and source that don't go together */
};

struct VpUnits {
    uint8_t gen[4];     /* the GX coordinate whose matrices go to each unit's rows */
    uint8_t approx;
};

struct VpProgram {
    uint16_t n;             /* instructions, 4 words each; send only these */
    uint8_t approx;         /* VPA_LIGHTS or 0 */
    uint8_t lights_dropped; /* mask */
    uint32_t reads[6];      /* bit r of reads[r / 32]: reads constant row r. Of a palette, slot 0's rows
                               stand for all of them */
    uint32_t words[VP_MAX_INSNS * 4];
};

/* Scratch for one vp_generate call; contents don't matter before or after. */
enum { VP_WORK_WORDS = 6400 };
struct VpWork { uint32_t w[VP_WORK_WORDS]; };

/* never silent: read and log these */
struct VpStats {
    uint32_t generated;
    uint32_t lights_dropped;  /* programs with VPA_LIGHTS */
    uint32_t approximated;    /* vp_resolve calls that set VpUnits.approx */
    uint32_t errors;
    uint32_t longest;         /* instructions */
};
extern VpStats vp_stats;

/* On an error the key is still valid: the plain program, which only places the
 * vertices and draws them white. */
VpError vp_resolve(const VpState& s, VpKey* key, VpUnits* units);
VpError vp_generate(const VpKey& key, VpProgram* out, VpWork* work);
uint32_t vp_hash(const VpKey& key);
bool vp_key_ok(const VpKey& key);       /* for one from a file: vp_generate can be called with it */

/* ---- constant rows from GX values ----
 * c is the caller's copy of the 192 rows; compare and send what changed. */

typedef float VpRow[4];

/* proj: GX's 4x4 with clip z/w in -1 (near) .. 0 (far). x, y, w, h: viewport in
 * target pixels; zn, zf: its depth range 0..1; zmax: 2^24 - 1 for Z24. */
void vp_put_proj(VpRow* c, const float proj[4][4], float x, float y, float w, float h, float zn, float zf,
                 float zmax);
void vp_put_shell(VpRow* c, float length);
void vp_put_size(VpRow* c, float s, float t);
void vp_put_k(VpRow* c, int pos_frac, float point_size);
void vp_put_color(VpRow* c, int row, const uint8_t rgba[4]); /* row: VPC_CHAN + 0..3 */

struct VpLight {          /* GXLightObj, decoded */
    float pos[3], dir[3]; /* dir: as GXInitLightDir and GXInitSpecularDir store it */
    float a[3], k[3];
    uint8_t color[4];
};
/* returns bit 0: a is one, bit 1: k is one (VpState.ang_one, dist_one) */
unsigned vp_put_light(VpRow* c, int n, const VpLight& l);

/* m: the coordinate's matrix, ignored for GX_IDENTITY and per-vertex ones;
 * post: its post matrix, NULL for GX_PTIDENTITY; scale: 2^-tex_frac of the
 * source, 2^-pos_frac when the source is the position, 1 for floats, normals. */
void vp_put_unit(VpRow* c, int u, const VpUnit& unit, const float m[3][4], const float post[3][4], float scale);

/* GXSetFog's arguments, after vp_put_proj. zfar: how far the draw's vertices
 * reach (the projection's far plane). Returns what goes in VpState.fog_flat.
 * The fog unit runs in LINEAR mode with FOG_PARAMS (2, -1, 0), so its factor is
 * 1 - oFog.x: oFog.x is the amount of fog color, and the combiners want 1 for
 * no fog. Clamped to 0..1 per pixel. */
unsigned vp_put_fog(VpRow* c, unsigned type, float startz, float endz, float nearz, float farz, float zmax,
                    float zfar);

} /* namespace gxb */

#endif

/* SPDX-License-Identifier: GPL-3.0-or-later
 * Internal to src/gx/vp: the operations a program is built from, before
 * vp_opt.cpp packs them into instructions. From Prime-X's nv2a_vp.c. */
#ifndef GXB_GX_VP_OPS_H
#define GXB_GX_VP_OPS_H

#include "vp.h"

namespace gxb {
namespace vp {

enum : uint8_t { MUX_NONE = 0, MUX_R = 1, MUX_V = 2, MUX_C = 3 };
enum : uint8_t {
    MAC_NOP, MAC_MOV, MAC_MUL, MAC_ADD, MAC_MAD, MAC_DP3, MAC_DPH, MAC_DP4, MAC_DST, MAC_MIN, MAC_MAX, MAC_SLT,
    MAC_SGE, MAC_ARL
};
enum : uint8_t { ILU_NOP, ILU_MOV, ILU_RCP, ILU_RCC, ILU_RSQ, ILU_EXP, ILU_LOG, ILU_LIT };
enum : uint8_t { O_POS = 0, O_D0 = 3, O_D1 = 4, O_FOG = 5, O_PTS = 6, O_T0 = 9 };
enum : uint8_t { MX = 1, MY = 2, MZ = 4, MW = 8, MXY = 3, MZW = 12, MXYZ = 7, MXYZW = 15 };

constexpr uint8_t swz(int x, int y, int z, int w) { return (uint8_t)(x | y << 2 | z << 4 | w << 6); }
constexpr uint8_t XYZW = swz(0, 1, 2, 3), XXXX = 0x00, YYYY = 0x55, ZZZZ = 0xAA, WWWW = 0xFF;

struct Src {
    uint8_t mux, idx, neg, rel, swizzle;
    Src s(uint8_t z) const { Src r = *this; r.swizzle = z; return r; }
    Src lane(int i) const { return s((uint8_t)(i * 0x55)); }
    Src operator-() const { Src r = *this; r.neg ^= 1; return r; }
};
constexpr Src R(int i) { return Src{MUX_R, (uint8_t)i, 0, 0, XYZW}; }
constexpr Src V(int i) { return Src{MUX_V, (uint8_t)i, 0, 0, XYZW}; }
constexpr Src C(int i) { return Src{MUX_C, (uint8_t)i, 0, 0, XYZW}; }

struct Dst {
    uint8_t out, idx, mask;   /* out 0: temporary, 1: output register */
};
constexpr Dst T(int i, int mask) { return Dst{0, (uint8_t)i, (uint8_t)mask}; }
constexpr Dst O(int i, int mask) { return Dst{1, (uint8_t)i, (uint8_t)mask}; }

/* one operation; operands sit in the slots the hardware reads them from:
 * MUL a b -, ADD a - c, MAD a b c, everything on the ILU - - c */
struct Op {
    uint8_t mac, ilu;
    Dst d;
    Src s[3];
};

/* A program that fits has at most 136 MAC operations and far fewer than 56
 * on the ILU, so more than this never fits. */
enum { OPS_MAX = 192, OP_WORDS = (OPS_MAX + 31) / 32 };
enum { NAMES = 32 };   /* temporaries the generator may name; vp_opt.cpp finds 12 registers for them */

struct Node {
    int16_t w[3][4];   /* the op writing each lane a slot reads */
    uint8_t tmask;     /* temporary lanes written, and read later once dce has run */
    uint8_t omask, oidx;
    uint8_t live, unit, paired, reg;
    uint8_t r1;        /* at the vreg's root: 1 lives in r1, 2 must not */
    int16_t parent;    /* vreg: union-find */
    int16_t pos;       /* instruction, -1: not scheduled */
    int16_t last;      /* instruction of its last reader */
    int16_t npred;     /* ops it still waits for */
    int16_t nrd;       /* ops that still have to read it */
};

struct Work {
    Op op[OPS_MAX];
    int n, overflow;
    Node nd[OPS_MAX];
    uint32_t pred[OPS_MAX][OP_WORDS];   /* scheduled before this op */
    uint32_t rdr[OPS_MAX][OP_WORDS];    /* ops reading this op's temporary */
    int16_t at[VP_MAX_INSNS][2];        /* the MAC and the ILU op of each instruction */
    int16_t d[OPS_MAX][4], u[OPS_MAX][4], order[OPS_MAX];
    uint8_t lanes[OPS_MAX], nor1[OPS_MAX];
};
static_assert(sizeof(Work) <= sizeof(VpWork), "raise VP_WORK_WORDS");

/* Packs w->op into out. 0: too long, or out of registers. */
int optimize(Work* w, VpProgram* out);

/* One instruction. Exposed for the encoder's test. */
struct Insn {
    uint8_t mac, ilu;
    Src s[3];                  /* slots A, B, C; the ILU reads C */
    uint8_t tmp, tmask;        /* temporary write: the MAC's, or the ILU's when it is alone */
    uint8_t imask;             /* temporary write of an ILU op beside a MAC op: always r1 */
    uint8_t out, omask, oilu;  /* output write; oilu: the ILU's */
};
void encode(const Insn& in, uint32_t out[4]);

} /* namespace vp */
} /* namespace gxb */

#endif

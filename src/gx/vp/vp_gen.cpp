/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * GX state -> VpKey -> operations. Started from Prime-X's
 * xbox/src/hw/nv2a_vp.c (429ece07, GPL-3.0-or-later, same owner). Lighting is
 * new: up to four lights go through the attenuation curves together, one per
 * lane, which is what makes eight lights with curves fit in 136 instructions.
 *
 * Hardware behavior this relies on. "Console" = Prime-X draws with it on real
 * consoles; the rest is from xemu's shader translator or Microsoft's headers
 * and has not been measured by us:
 * - a program leaves x, y in pixels, z in depth units and w in oPos, already
 *   divided; w is only for perspective-correct interpolation (console);
 * - 0 * anything is 0 in MUL and MAD, infinities included, so a vector of
 *   length 0 times RSQ's infinity is 0 (xemu, from hardware tests). Nothing
 *   here relies on it inside a dot product;
 * - RCC is RCP held within 2^-64..2^64, so w = 0 gives a far-off finite point,
 *   not NaN. D3D8's own shaders divide with it (xemu; RXDK's headers);
 * - oD0 and oD1 are clamped to 0..1 before interpolation (xemu), so lit colors
 *   need no clamp at 0 in the program;
 * - outputs keep what the vertex before left in them (xemu, for oFog): a
 *   program writes every output its pass reads;
 * - RSQ takes the absolute value and RCP(0) is infinity (xemu). */
#include "vp_ops.h"

#include "gxb/mesh.h"

namespace gxb {

VpStats vp_stats;

using namespace vp;

/* ======================================================================
 * State -> key
 * ====================================================================== */

static uint8_t color_slot(uint32_t attrs, int channel, uint8_t* approx) {
    /* GX feeds color 1 to channel 0 when a vertex has only that one, and white
     * when it has none (Dolphin's VertexShaderGen, from hardware tests) */
    const bool c0 = attrs & GXB_GX_CLR(0), c1 = attrs & GXB_GX_CLR(1);
    if (channel == 0 && (c0 || c1)) return c0 ? GXB_SLOT_COL0 : GXB_SLOT_COL1;
    if (channel == 1 && c0 && c1) return GXB_SLOT_COL1;
    *approx |= VPA_ATTR;
    return VP_NO_SLOT;
}

static void resolve_channel(const VpState& s, int c, VpKey* k, uint8_t* approx) {
    bool vertex = false;
    for (int part = 0; part < 2; part++) {
        const VpChanState& in = s.chan[c + part * 2];
        VpHalf& h = k->half[c * 2 + part];
        h.flags = in.mat_vtx ? VPH_MAT_VTX : 0;
        if (in.enable) {
            h.flags |= (uint8_t)(VPH_LIT | (in.amb_vtx ? VPH_AMB_VTX : 0));
            h.lights = in.light_mask;
            h.attn = in.attn_fn;
            /* GXSetChanCtrl itself drops the diffuse term for specular */
            h.diff = in.attn_fn == VP_AF_SPEC ? (uint8_t)VP_DF_NONE : in.diff_fn;
            if (h.attn == VP_AF_SPOT && !(h.lights & ~(s.ang_one & s.dist_one))) h.attn = VP_AF_NONE;
            if (!h.lights) h.attn = VP_AF_NONE, h.diff = VP_DF_NONE;
        }
        vertex |= (h.flags & (VPH_AMB_VTX | VPH_MAT_VTX)) != 0;
    }
    k->col_slot[c] = vertex ? color_slot(s.attrs, c, approx) : (uint8_t)VP_NO_SLOT;
}

static VpError resolve_unit(const VpState& s, int u, VpKey* k, VpUnits* units) {
    if (s.fixed >> u & 1) {
        k->unit[u].kind = VPT_MTX;
        k->unit[u].slot = VP_NO_SLOT;
        k->unit[u].flags = VPU_Q;
        return VP_OK;
    }
    int n = s.coord[u];
    if (n > 7) return VP_E_COORD;
    const VpGenState* g = &s.gen[n];
    if (g->type >= VP_TG_BUMP0 && g->type <= VP_TG_BUMP7) {
        /* embossing: the coordinate it would have shifted */
        units->approx |= VPA_EMBOSS;
        if (g->src >= VP_TG_TEXCOORD0 && g->src <= VP_TG_TEXCOORD6) n = g->src - VP_TG_TEXCOORD0;
        g = &s.gen[n];
        if (g->type >= VP_TG_BUMP0 && g->type <= VP_TG_BUMP7) return VP_E_RANGE;
    }
    if (g->type > VP_TG_SRTG || g->src > VP_TG_COLOR1 || g->post_q > VPQ_ONE) return VP_E_RANGE;
    units->gen[u] = (uint8_t)n;

    VpUnit& t = k->unit[u];
    const bool color = g->src >= VP_TG_COLOR0;
    if (g->type == VP_TG_SRTG || color) {
        if (g->type != VP_TG_SRTG || !color) units->approx |= VPA_TEXGEN;
        t.kind = VPT_COLOR;
        t.slot = g->src == VP_TG_COLOR1;
        return VP_OK;
    }
    if (g->src >= VP_TG_TEXCOORD0) return VP_E_RANGE;   /* only embossing reads another coordinate */

    const bool tex = g->src >= VP_TG_TEX0, st = g->type == VP_TG_MTX2x4;
    uint32_t need;
    if (tex) need = GXB_GX_TEX(g->src - VP_TG_TEX0), t.slot = (uint8_t)GXB_SLOT_TEX(g->src - VP_TG_TEX0);
    else if (g->src == VP_TG_POS) need = GXB_GX_POS, t.slot = GXB_SLOT_POS;
    else if (g->src == VP_TG_NRM) need = GXB_GX_NRM | GXB_GX_NBT, t.slot = GXB_SLOT_NRM;
    else need = GXB_GX_NBT, t.slot = g->src == VP_TG_BINRM ? GXB_SLOT_BINRM : GXB_SLOT_TAN;
    if (!(s.attrs & need)) {
        /* GX would reuse the last vertex's value; here it is a constant */
        units->approx |= VPA_ATTR;
        t.slot = VP_NO_SLOT;
    }
    bool q_one = st || (g->identity && !g->per_vertex && (tex || t.slot == VP_NO_SLOT));
    if (st) t.flags |= VPU_ST;
    if (g->per_vertex && !tex && t.slot != VP_NO_SLOT) {
        t.kind = VPT_PALETTE;
        if (g->has_post) t.flags |= VPU_POST;
    } else {
        t.kind = g->identity && tex && t.slot != VP_NO_SLOT && !g->has_post ? VPT_COPY : VPT_MTX;
        if (g->normalize && g->has_post) t.flags |= VPU_POST;
        if (g->per_vertex) units->approx |= VPA_TEXGEN;
    }
    if (g->normalize) {
        t.flags |= VPU_NORMALIZE;
        q_one = false;
        if (t.kind == VPT_COPY) t.kind = VPT_MTX;
    }
    if (g->has_post && g->post_q != VPQ_KEEP) q_one = g->post_q == VPQ_ONE;
    if (!q_one) t.flags |= (uint8_t)(VPU_Q | (s.divide >> u & 1 ? VPU_DIVIDE : 0));
    /* 2x4 only matters where the program itself has to supply the 1 */
    if (t.kind == VPT_MTX && !g->normalize) t.flags &= (uint8_t)~VPU_ST;
    if (t.kind == VPT_COPY) t.flags = 0;
    return VP_OK;
}

static void plain_key(VpKey* k, uint8_t xform) {
    __builtin_memset(k, 0, sizeof *k);
    k->xform = xform;
    k->pos_scaled = xform != VPM_SCREEN;
    k->colors = 1;
    k->col_slot[0] = k->col_slot[1] = VP_NO_SLOT;
    k->half[0].flags = k->half[1].flags = VPH_MAT_VTX;   /* no vertex color: white */
}

VpError vp_resolve(const VpState& s, VpKey* k, VpUnits* units) {
    VpError err = VP_OK;
    __builtin_memset(k, 0, sizeof *k);
    __builtin_memset(units, 0, sizeof *units);
    k->col_slot[0] = k->col_slot[1] = VP_NO_SLOT;

    if (!(s.attrs & GXB_GX_POS)) err = VP_E_ATTR;
    if (s.xform > VPX_SCREEN || s.nchans > 2 || s.fog_type > 15 || s.point > VPP_WORLD) err = VP_E_RANGE;
    for (int i = 0; i < 4; i++)
        if (s.chan[i].attn_fn > VP_AF_NONE || s.chan[i].diff_fn > VP_DF_CLAMP) err = VP_E_RANGE;
    if (s.ncoords > 4) err = VP_E_COORD;

    const uint8_t xform = s.xform == VPX_SCREEN   ? VPM_SCREEN
                          : s.xform == VPX_DIRECT ? VPM_DIRECT
                          : s.attrs & GXB_GX_PNMTXIDX ? VPM_PALETTE
                                                      : VPM_ONE;
    k->xform = xform;
    k->pos_scaled = s.pos_scaled && xform != VPM_SCREEN;
    k->shell = s.shell && xform != VPM_SCREEN;
    k->nunits = err ? 0 : s.ncoords;
    for (int u = 0; u < k->nunits && !err; u++) err = resolve_unit(s, u, k, units);
    /* Bent units aren't divided by the GPU, and s / q isn't even between vertices unless w goes with it. One can have that */
    for (int u = 0; u < k->nunits && xform != VPM_SCREEN; u++)
        if (k->unit[u].flags & VPU_DIVIDE && !k->even) k->even = (uint8_t)(u + 1);
    for (int u = 0; u < k->nunits && k->even; u++)
        if ((s.divide | s.fixed) >> u & 1) k->unit[u].flags |= VPU_AS_IS;
    if (err) {
        vp_stats.errors++;
        plain_key(k, xform);
        return err;
    }

    /* a channel is worked out if its output or a coordinate reads it */
    uint32_t channels = 0;
    for (int c = 0; c < 2; c++)
        if (s.colors >> c & 1) {
            k->colors |= (uint8_t)(1u << c | (c < s.nchans ? 0u : 4u << c));
            if (c < s.nchans) channels |= 1u << c;
        }
    for (int u = 0; u < k->nunits; u++)
        if (k->unit[u].kind == VPT_COLOR) channels |= 1u << k->unit[u].slot;
    for (int c = 0; c < 2; c++)
        if (channels >> c & 1) resolve_channel(s, c, k, &units->approx);

    /* screen-space vertices have no view position to light or fog */
    if (xform == VPM_SCREEN) {
        for (VpHalf& h : k->half) {
            if (h.lights) units->approx |= VPA_ATTR;
            if (h.flags & VPH_LIT) h.lights = 0, h.attn = VP_AF_NONE, h.diff = VP_DF_NONE;
        }
        if (s.fog_type & 7) units->approx |= VPA_ATTR;
    } else {
        static const uint8_t kinds[8] = {VPF_OFF, VPF_LIN, VPF_LIN, VPF_LIN, VPF_EXP, VPF_EXP2, VPF_EXP, VPF_EXP2};
        k->fog = kinds[s.fog_type & 7];
        if (k->fog) {
            if (s.fog_flat) k->fog |= VPF_FLAT;
            if (s.fog_range) units->approx |= VPA_FOG_RANGE;
        }
    }
    k->point = s.point;

    bool normal = false;
    for (int h = 0; h < 4; h++) {
        const VpHalf& half = k->half[h];
        if (!half.lights) continue;
        if (half.attn == VP_AF_SPEC || half.diff != VP_DF_NONE) normal = true;
        for (int g = 0; g < 2; g++) {
            const uint8_t in_group = half.lights & (uint8_t)(0xF << g * 4);
            if (half.attn != VP_AF_SPOT) continue;
            if (in_group & ~s.ang_one) k->atten |= (uint8_t)(1u << g);
            if (in_group & ~s.dist_one) k->atten |= (uint8_t)(4u << g);
        }
    }
    k->has_nrm = normal && (s.attrs & (GXB_GX_NRM | GXB_GX_NBT));
    if (normal && !k->has_nrm) units->approx |= VPA_ATTR, k->has_nrm = 2;   /* lit without a normal */
    if (units->approx) vp_stats.approximated++;
    return VP_OK;
}

uint32_t vp_hash(const VpKey& key) {
    uint32_t w[sizeof(VpKey) / 4], h = 2166136261u;
    __builtin_memcpy(w, &key, sizeof w);
    for (uint32_t x : w) h = (h ^ x) * 16777619u, h ^= h >> 15;
    return h;
}

/* ======================================================================
 * Key -> operations
 * ====================================================================== */
namespace {

/* names of temporaries: one per value, vp_opt.cpp shares the registers */
enum {
    tS, tP, tCLIP, tW, tNR, tN, tL, tD2, tRS, tNL, tNLC, tCO, tX, tY, tRY, tAT, tSL, tSH, tG, tNP, tF, tACC0, tACC1 /* = tACC0 + 1 */,
    tCOL0, tCOL1, tQ, tQ2, tLEN, tFOG, tFACT, tTC, tTW, tLAST
};
static_assert((int)tLAST <= (int)NAMES, "names");

/* called from a hundred places, once per new state: size matters, speed doesn't */
#define SMALL __attribute__((noinline))

struct Gen {
    Work* w;
    const VpKey& k;
    Src P, NR;        /* view position, and the normal before it is made length 1 */
    Src sum[2][2];    /* lighting: where each channel's color and alpha sums are */

    Gen(Work* work, const VpKey& key) : w(work), k(key), P(none()), NR(none()), sum{} {}

    SMALL void emit(uint8_t mac, uint8_t ilu, Dst d, const Src& a, const Src& b, const Src& c) {
        if (w->n >= OPS_MAX) {
            w->overflow = 1;
            return;
        }
        w->op[w->n++] = Op{mac, ilu, d, {a, b, c}};
    }
    static Src none() { return Src{MUX_NONE, 0, 0, 0, XYZW}; }
    SMALL void mov(Dst d, const Src& a) { emit(MAC_MOV, ILU_NOP, d, a, none(), none()); }
    SMALL void mul(Dst d, const Src& a, const Src& b) { emit(MAC_MUL, ILU_NOP, d, a, b, none()); }
    SMALL void add(Dst d, const Src& a, const Src& c) { emit(MAC_ADD, ILU_NOP, d, a, none(), c); }
    SMALL void mad(Dst d, const Src& a, const Src& b, const Src& c) { emit(MAC_MAD, ILU_NOP, d, a, b, c); }
    SMALL void dp3(Dst d, const Src& a, const Src& b) { emit(MAC_DP3, ILU_NOP, d, a, b, none()); }
    SMALL void dph(Dst d, const Src& a, const Src& b) { emit(MAC_DPH, ILU_NOP, d, a, b, none()); }   /* a.xyz1 . b */
    SMALL void min(Dst d, const Src& a, const Src& b) { emit(MAC_MIN, ILU_NOP, d, a, b, none()); }
    SMALL void max(Dst d, const Src& a, const Src& b) { emit(MAC_MAX, ILU_NOP, d, a, b, none()); }
    SMALL void sge(Dst d, const Src& a, const Src& b) { emit(MAC_SGE, ILU_NOP, d, a, b, none()); }
    SMALL void ilu(uint8_t op, Dst d, const Src& c) { emit(MAC_NOP, op, d, none(), none(), c); }

    static Src K0() { return C(VPC_K).s(XXXX); }
    static Src K1() { return C(VPC_K).s(YYYY); }
    /* row r of the vertex's own matrix */
    Src palette(int r) const {
        Src s = C(r);
        s.rel = k.xform == VPM_PALETTE;
        return s;
    }

    void normalize(int to, Src from) {   /* 0 stays 0: 0 * RSQ(0) */
        dp3(T(tLEN, MX), from, from);
        ilu(ILU_RSQ, T(tLEN, MX), R(tLEN).s(XXXX));
        mul(T(to, MXYZ), from, R(tLEN).s(XXXX));
    }

    void position();
    void normal();
    void fog();
    void point_size();
    void lights();
    Src so_far(int c, int part);   /* a channel's color or alpha sum */
    void light_group(int g);
    void attenuation(int g, int ang, int dist, int x);
    void colors();
    void unit(int u);
    template <class To> void coordinate(int u, To to);
    void program();
};

void Gen::position() {
    if (k.xform == VPM_SCREEN) {
        P = V(GXB_SLOT_POS);
        mov(O(O_POS, MXYZW), P);
        return;
    }
    if (k.xform == VPM_PALETTE) emit(MAC_ARL, ILU_NOP, Dst{0, 0, 0}, V(GXB_SLOT_POS).s(WWWW), none(), none());
    P = V(GXB_SLOT_POS);
    if (k.pos_scaled) {
        mul(T(tS, MXYZ), P, C(VPC_K).s(WWWW));
        P = R(tS);
    }
    if (k.shell) {                       /* along the vertex's way, by the length or by 1 */
        if (!k.pos_scaled) mov(T(tS, MXYZ), P);
        mad(T(tLEN, MX), V(GXB_SLOT_SHELL).s(WWWW), C(VPC_SHELL).s(YYYY), C(VPC_SHELL).s(XXXX));
        mad(T(tS, MXYZ), V(GXB_SLOT_SHELL), R(tLEN).s(XXXX), R(tS));
        P = R(tS);
    }
    if (k.xform != VPM_DIRECT) {
        for (int i = 0; i < 3; i++) dph(T(tP, 1 << i), P, palette(VPC_POS + i));
        P = R(tP);
    }
    dph(T(tCLIP, MW), P, C(VPC_PROJ + 3));
    ilu(ILU_RCC, T(tW, MX), R(tCLIP).s(WWWW));
    for (int i = 0; i < 3; i++) dph(T(tCLIP, 1 << i), P, C(VPC_PROJ + i));
    mul(O(O_POS, MXYZ), R(tCLIP), R(tW).s(XXXX));
    if (!k.even) mov(O(O_POS, MW), R(tCLIP));
}

void Gen::normal() {
    bool raw = false;
    for (int u = 0; u < k.nunits; u++) raw |= k.unit[u].kind == VPT_PALETTE && k.unit[u].slot == GXB_SLOT_NRM;
    if (k.has_nrm == 2) {
        mov(T(tN, MXYZ), C(VPC_K).s(swz(0, 0, 1, 1)));   /* facing the camera */
    } else if (k.has_nrm || raw) {
        NR = V(GXB_SLOT_NRM);
        if (k.xform < VPM_DIRECT) {
            for (int i = 0; i < 3; i++) dp3(T(tNR, 1 << i), NR, palette(VPC_NRM + i));
            NR = R(tNR);
        }
        normalize(tN, NR);   /* dropped again if nothing reads it */
    }
}

/* The amount of fog color, from this vertex's view position (vp_put_fog). */
void Gen::fog() {
    const int kind = k.fog & 3;
    if (!kind) return;
    const Src curve = C(VPC_FOG + 2);   /* limit, a, b: a + b * 2^-(x^n), x = curve(depth) held in 0..limit */
    Src x = R(tFOG).s(XXXX);
    if (k.fog & VPF_FLAT) {
        if (kind == VPF_LIN) {
            dph(O(O_FOG, MX), P, C(VPC_FOG));
            return;
        }
        dph(T(tFOG, MX), P, C(VPC_FOG));
    } else {
        dph(T(tFOG, MY), P, C(VPC_FOG));
        dph(T(tFOG, MZ), P, C(VPC_FOG + 1));
        ilu(ILU_RCC, T(tFACT, MX), R(tFOG).s(ZZZZ));
        if (kind == VPF_LIN) {
            mul(O(O_FOG, MX), R(tFOG).s(YYYY), R(tFACT).s(XXXX));
            return;
        }
        mul(T(tFOG, MX), R(tFOG).s(YYYY), R(tFACT).s(XXXX));
    }
    /* both limits matter although the fog unit clamps too: a vertex far outside
     * them would otherwise pull the interpolated value along */
    max(T(tTW, MX), x, K0());
    min(T(tTW, MX), R(tTW).s(XXXX), curve.s(XXXX));
    if (kind == VPF_EXP2) mul(T(tTW, MX), R(tTW).s(XXXX), R(tTW).s(XXXX));
    ilu(ILU_EXP, T(tTC, MZ), -R(tTW).s(XXXX));   /* z = 2^x, partial precision */
    mad(O(O_FOG, MX), R(tTC).s(ZZZZ), curve.s(ZZZZ), curve.s(YYYY));
}

void Gen::point_size() {
    if (k.point == VPP_PIXELS || (k.point && k.xform == VPM_SCREEN)) mov(O(O_PTS, MX), C(VPC_K).s(ZZZZ));
    else if (k.point) mul(O(O_PTS, MX), R(tW).s(XXXX), C(VPC_K).s(ZZZZ));
}

/* tAT = max(a0 + a1 x + a2 x^2, 0) / (k0 + k1 d + k2 d^2), a light per lane of
 * mask ang and dist. x: the register with the cosines; the distance curve
 * takes d2 = d^2 from tD2, or for specular lights is a curve of x as well. */
void Gen::attenuation(int g, int ang, int dist, int x) {
    const int row = VPC_ATTN + g * 6;
    if (ang) {
        mul(T(tX, ang), R(x), C(row + 2));
        add(T(tX, ang), R(tX), C(row + 1));
        mad(T(tX, ang), R(tX), R(x), C(row));
        max(T(tX, ang), R(tX), K0());
    }
    if (dist) {
        if (x == tSH) {
            mul(T(tY, dist), R(x), C(row + 5));
            add(T(tY, dist), R(tY), C(row + 4));
            mad(T(tY, dist), R(tY), R(x), C(row + 3));
        } else {
            mul(T(tG, dist), R(tD2), R(tRS));   /* d = d^2 * RSQ(d^2) */
            mul(T(tY, dist), R(tD2), C(row + 5));
            mad(T(tY, dist), R(tG), C(row + 4), R(tY));
            add(T(tY, dist), R(tY), C(row + 3));
        }
        for (int i = 0; i < 4; i++)
            if (dist >> i & 1) ilu(ILU_RCP, T(tRY, 1 << i), R(tY).lane(i));
    }
    if (ang && dist) mul(T(tAT, ang), R(tX), R(tRY));
}

/* the lights 4g .. 4g + 3 of every channel that has some */
void Gen::light_group(int g) {
    uint32_t vec = 0, ndl = 0, clamped = 0, spot = 0, spec = 0;
    for (const VpHalf& h : k.half) {
        const uint32_t m = h.lights >> g * 4 & 15;
        if (h.attn == VP_AF_SPEC) {
            spec |= m;
            continue;
        }
        if (h.attn == VP_AF_SPOT) spot |= m;
        if (h.diff != VP_DF_NONE) ndl |= m;
        if (h.diff == VP_DF_CLAMP) clamped |= m;
    }
    const int ang = k.atten >> g & 1 ? (int)spot : 0, dist = k.atten >> (2 + g) & 1 ? (int)spot : 0;
    vec = ndl | (uint32_t)(ang | dist);

    for (int i = 0; i < 4; i++) {
        if (!(vec >> i & 1)) continue;
        const int row = VPC_LIGHT + (g * 4 + i) * 3, lane = 1 << i;
        add(T(tL, MXYZ), C(row), -P);
        dp3(T(tD2, lane), R(tL), R(tL));
        ilu(ILU_RSQ, T(tRS, lane), R(tD2).lane(i));
        if (ndl >> i & 1) dp3(T(tNL, lane), R(tN), R(tL));
        if (ang >> i & 1) dp3(T(tCO, lane), R(tL), C(row + 1));
    }
    if (ndl) mul(T(tNL, (int)ndl), R(tNL), R(tRS));
    if (clamped) max(T(tNLC, (int)clamped), R(tNL), K0());
    if (ang) {
        /* the cosine is held at 0 before the curve, or its square would light
         * what is behind the spot (GX does; a bug Prime-X had to find) */
        mul(T(tCO, ang), R(tCO), R(tRS));
        max(T(tCO, ang), R(tCO), K0());
    }
    attenuation(g, ang, dist, tCO);
    const int spot_at = ang && dist ? tAT : ang ? tX : tRY;

    int spec_at = -1;
    auto specular = [&] {
        /* attenuation curves of N.H, H in the direction rows, for lights in
         * front: N.(light - P) >= 0. Light positions here can be 1e18 away
         * (GXInitSpecularDir), so the two dots are compared, not subtracted */
        for (int i = 0; i < 4; i++) {
            if (!(spec >> i & 1)) continue;
            const int row = VPC_LIGHT + (g * 4 + i) * 3;
            dp3(T(tSL, 1 << i), R(tN), C(row));
            dp3(T(tSH, 1 << i), R(tN), C(row + 1));
        }
        sge(T(tSL, (int)spec), R(tSL), R(tNP).s(XXXX));
        max(T(tSH, (int)spec), R(tSH), K0());
        mul(T(tSH, (int)spec), R(tSH), R(tSL));
        attenuation(g, (int)spec, (int)spec, tSH);
        spec_at = tAT;
    };

    /* halves with the same functions share one factor per light, and one MAD
     * when they are the two halves of a channel. Specular last: it writes tAT again */
    uint32_t done = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int h = 0; h < 4; h++) {
            const VpHalf& a = k.half[h];
            if (done >> h & 1 || !(a.lights >> g * 4 & 15) || (a.attn == VP_AF_SPEC) != (pass == 1)) continue;
            if (a.attn == VP_AF_SPEC && spec_at < 0) specular();
            uint32_t all = 0, same = 0;
            for (int j = h; j < 4; j++)
                if (k.half[j].attn == a.attn && k.half[j].diff == a.diff && (k.half[j].lights >> g * 4 & 15))
                    same |= 1u << j, all |= k.half[j].lights >> g * 4 & 15;
            done |= same;
            const bool curve = a.attn == VP_AF_SPEC || (a.attn == VP_AF_SPOT && (ang | dist));
            const int at = a.attn == VP_AF_SPEC ? spec_at : spot_at;
            int f = -1;
            if (a.diff != VP_DF_NONE) f = a.diff == VP_DF_CLAMP ? tNLC : tNL;
            if (curve && f >= 0) mul(T(tF, (int)all), R(f), R(at)), f = tF;
            else if (curve) f = at;
            for (int i = 0; i < 4; i++) {
                const Src col = C(VPC_LIGHT + (g * 4 + i) * 3 + 2);
                for (int c = 0; c < 2; c++) {
                    int mask = 0;
                    for (int part = 0; part < 2; part++)
                        if (same >> (c * 2 + part) & 1 && k.half[c * 2 + part].lights >> (g * 4 + i) & 1)
                            mask |= part ? MW : MXYZ;
                    if (!mask) continue;
                    const int acc = c ? tACC1 : tACC0;
                    /* the two halves' sums may still sit in different places */
                    const Src rgb = mask & MX ? so_far(c, 0) : none(), alpha = mask & MW ? so_far(c, 1) : none();
                    auto step = [&](int m, Src from) {
                        if (f >= 0) mad(T(acc, m), R(f).lane(i), col, from);
                        else add(T(acc, m), col, from);
                    };
                    if (mask == MXYZW && rgb.mux != alpha.mux) step(MXYZ, rgb), step(MW, alpha);
                    else step(mask, mask & MX ? rgb : alpha);
                    if (mask & MX) sum[c][0] = R(acc);
                    if (mask & MW) sum[c][1] = R(acc);
                }
            }
        }
}

Src Gen::so_far(int c, int part) {
    if (sum[c][part].mux == MUX_NONE) {
        const bool white = k.half[c * 2 + part].flags & VPH_AMB_VTX;
        mov(T(tACC0 + c, part ? MW : MXYZ), white ? K1() : C(VPC_CHAN + c * 2 + 1));
        sum[c][part] = R(tACC0 + c);
    }
    return sum[c][part];
}

void Gen::lights() {
    uint32_t used = 0;
    for (int h = 0; h < 4; h++) {
        const VpHalf& a = k.half[h];
        const int c = h >> 1;
        if (!(a.flags & VPH_LIT)) continue;
        used |= a.lights;
        /* a sum can start in a vertex input, but not in a constant row: the
         * light's color is the one constant its MAD can read */
        if (a.flags & VPH_AMB_VTX && k.col_slot[c] != VP_NO_SLOT) sum[c][h & 1] = V(k.col_slot[c]);
        else sum[c][h & 1] = none();   /* so_far() copies it when it is first wanted */
    }
    for (const VpHalf& h : k.half)
        if (h.attn == VP_AF_SPEC && h.lights) {
            dp3(T(tNP, MX), R(tN), P);
            break;
        }
    for (int g = 0; g < 2; g++)
        if (used >> g * 4 & 15) light_group(g);
}

void Gen::colors() {
    lights();
    for (int c = 0; c < 2; c++) {
        const bool out = k.colors >> c & 1, off = k.colors >> (2 + c) & 1;
        bool read = out && !off;
        for (int u = 0; u < k.nunits; u++) read |= k.unit[u].kind == VPT_COLOR && k.unit[u].slot == c;
        if (out && off) mov(O(O_D0 + c, MXYZW), K0());
        if (!read) continue;
        const int col = c ? tCOL1 : tCOL0;
        for (int part = 0; part < 2; part++)
            if (k.half[c * 2 + part].flags & VPH_LIT) so_far(c, part);
        for (int part = 0; part < 2; part++) {
            const VpHalf &a = k.half[c * 2 + part], &rgb = k.half[c * 2];
            int mask = part ? MW : MXYZ;
            const bool vtx = a.flags & VPH_MAT_VTX, white = vtx && k.col_slot[c] == VP_NO_SLOT;
            const Src mat = white ? K1() : vtx ? V(k.col_slot[c]) : C(VPC_CHAN + c * 2);
            /* the halves in one step when they end the same way */
            const bool joined = a.flags & VPH_LIT && rgb.flags & VPH_LIT && k.half[c * 2 + 1].flags & VPH_LIT &&
                                sum[c][0].mux == sum[c][1].mux &&
                                !((rgb.flags ^ k.half[c * 2 + 1].flags) & VPH_MAT_VTX);
            if (joined && part) continue;
            if (joined) mask = MXYZW;
            if (a.flags & VPH_LIT) {
                const int acc = c ? tACC1 : tACC0;
                Src lit = sum[c][part];
                /* GX holds the sum in 0..1 before the material. Its lower limit
                 * can wait for the output's own clamp: material is never negative */
                if (a.lights | (joined ? k.half[c * 2 + 1].lights : 0)) min(T(acc, mask), lit, K1()), lit = R(acc);
                if (white) mov(T(col, mask), lit);
                else mul(T(col, mask), lit, mat);
            } else {
                mov(T(col, mask), mat);
            }
        }
        if (out && !off) mov(O(O_D0 + c, MXYZW), R(col));
    }
}

void Gen::unit(int u) {
    const VpUnit& t = k.unit[u];
    if (k.even && !(t.flags & VPU_AS_IS)) {      /* unit even has put 1 / |q| there */
        coordinate(u, [&](uint8_t mask) { return T(tTC, mask); });
        mul(O(O_T0 + u, MXYZW), R(tTC), R(tFOG).s(WWWW));
    } else {
        coordinate(u, [&](uint8_t mask) { return O(O_T0 + u, mask); });
    }
}

template <class To> void Gen::coordinate(int u, To to) {
    const VpUnit& t = k.unit[u];
    const int row = VPC_TEXGEN + u * 3, post = VPC_POST + u * 3;
    const Dst xy = to(MXY), zw = to(MZW);

    if (t.kind == VPT_COPY) {
        /* the row is (scale, scale, 0, 1): x * scale + 0, y * scale + 0, 0, 1 */
        mad(to(MXYZW), V(t.slot).s(swz(0, 1, 1, 1)), C(row).s(swz(0, 1, 2, 2)), C(row).s(swz(2, 2, 2, 3)));
        return;
    }
    if (t.kind == VPT_COLOR) {
        /* after the material, so in 0..1 but for a negative sum */
        max(xy, R(t.slot ? tCOL1 : tCOL0), K0());
        mov(zw, K1());
        return;
    }

    const bool divide = t.flags & VPU_DIVIDE, q = t.flags & VPU_Q;
    /* the vector v, before the last matrix; its third component is 1 for 2x4 */
    Src v = none();
    int last = -1;       /* rows still to apply */
    if (t.kind == VPT_PALETTE) {
        if (t.slot == GXB_SLOT_POS) v = P;
        else if (t.slot == GXB_SLOT_NRM) v = NR;
        else {
            for (int i = 0; i < 3; i++)
                if (k.xform < VPM_DIRECT) dp3(T(tQ2, 1 << i), V(t.slot), palette(VPC_NRM + i));
            v = k.xform < VPM_DIRECT ? R(tQ2) : V(t.slot);
        }
        if (t.flags & VPU_POST) last = post;
    } else {
        v = t.slot == VP_NO_SLOT ? none() : V(t.slot);
        last = row;
    }
    /* row r of the matrix at `m` times the source; without one, only its constant column */
    auto apply = [&](Dst d, int m, int r) {
        if (v.mux) dph(d, v, C(m + r));
        else mov(d, C(m + r).s(WWWW));
    };

    if (t.flags & VPU_NORMALIZE) {
        const bool st = t.flags & VPU_ST;
        if (t.kind == VPT_MTX) {
            for (int i = 0; i < (st ? 2 : 3); i++) apply(T(tQ, 1 << i), row, i);
            if (st) mov(T(tQ, MZ), K1());
            last = t.flags & VPU_POST ? post : -1;
            normalize(tQ, R(tQ));
        } else if (st) {
            mov(T(tQ, MXY), v);
            mov(T(tQ, MZ), K1());
            normalize(tQ, R(tQ));
        } else if (t.slot != GXB_SLOT_NRM) {
            normalize(tQ, v);
        }
        v = R(t.kind == VPT_PALETTE && !st && t.slot == GXB_SLOT_NRM ? tN : tQ);   /* tN: the lighting's */
    }

    if (divide) {
        for (int i = 0; i < 3; i++) {
            if (last >= 0) apply(T(tTC, 1 << i), last, i);
            else mov(T(tTC, 1 << i), v);
        }
        ilu(ILU_RCC, T(tTW, MX), R(tTC).s(ZZZZ));
        if (k.even == u + 1) {
            /* Behind the camera s / q is on the wrong side. With |q| a line there from a vertex in front goes the right way; its
             * start is right if that vertex is in the middle of the picture, and 1 more puts that at 1/2 */
            max(T(tFOG, MW), R(tTW).s(XXXX), -R(tTW).s(XXXX));
            mul(O(O_POS, MW), R(tCLIP), R(tFOG).s(WWWW));
            sge(T(tTW, MY), K0(), R(tTW).s(XXXX));
            mul(T(tTC, MXY), R(tTC), R(tFOG).s(WWWW));
            mad(xy, R(tTW).s(YYYY), C(VPC_SIZE), R(tTC));
        } else {
            mul(xy, R(tTC), R(tTW).s(XXXX));
        }
        mov(zw, K1());
        return;
    }
    if (last >= 0) {
        apply(to(MX), last, 0);
        apply(to(MY), last, 1);
        if (q) apply(zw, last, 2);
    } else {
        mov(xy, v);
        if (q) mov(zw, v.s(ZZZZ));
    }
    /* z isn't read for 2D textures. w = 1 comes from a texture input itself (its
     * missing components read 0, 1), because a constant could rarely share an
     * instruction with a matrix row */
    if (!q) mov(zw, t.slot >= 8 && t.slot < 16 ? V(t.slot) : C(VPC_K).s(swz(0, 0, 0, 1)));
}

void Gen::program() {
    w->n = w->overflow = 0;
    position();
    point_size();
    fog();
    normal();
    colors();
    if (k.even) unit(k.even - 1);
    for (int u = 0; u < k.nunits; u++)
        if (u + 1 != k.even) unit(u);
}

} /* namespace */

bool vp_key_ok(const VpKey& k) {
    bool ok = k.xform <= VPM_SCREEN && k.pos_scaled <= 1 && k.colors <= 15 && k.nunits <= 4 && k.fog <= (VPF_EXP2 | VPF_FLAT) &&
              k.point <= VPP_WORLD && k.atten <= 15 && k.has_nrm <= 2 && k.shell <= 1 && k.even <= k.nunits;
    for (uint8_t slot : k.col_slot) ok &= slot < 16 || slot == VP_NO_SLOT;
    for (const VpHalf& h : k.half) ok &= h.flags <= 7 && h.diff <= VP_DF_CLAMP && h.attn <= VP_AF_NONE;
    for (int u = 0; u < k.nunits; u++) {
        const VpUnit& t = k.unit[u];
        ok &= t.kind >= VPT_COPY && t.kind <= VPT_COLOR && t.flags < 64;
        ok &= t.kind == VPT_COLOR ? t.slot <= 1 : t.slot < 16 || (t.slot == VP_NO_SLOT && t.kind == VPT_MTX);
    }
    return ok;
}

VpError vp_generate(const VpKey& key, VpProgram* out, VpWork* work) {
    Work* w = reinterpret_cast<Work*>(work);
    VpKey k = key;
    uint8_t dropped = 0;
    __builtin_memset(out, 0, sizeof *out);
    vp_stats.generated++;
    for (;;) {
        Gen g(w, k);
        g.program();
        if (optimize(w, out)) break;
        /* Too long: leave out the highest-numbered light and try again. Without
         * lights every program fits, so this ends. */
        uint32_t all = 0;
        for (const VpHalf& h : k.half) all |= h.lights;
        if (!all) {
            vp_stats.errors++;
            plain_key(&k, key.xform);
            Gen plain(w, k);
            plain.program();
            optimize(w, out);
            return VP_E_INTERNAL;
        }
        const uint8_t top = (uint8_t)(1u << (31 - __builtin_clz(all)));
        dropped |= top;
        for (VpHalf& h : k.half) {
            h.lights &= (uint8_t)~top;
            if (!h.lights) h.attn = VP_AF_NONE, h.diff = VP_DF_NONE;
        }
    }
    if (dropped) {
        out->approx = VPA_LIGHTS;
        out->lights_dropped = dropped;
        vp_stats.lights_dropped++;
    }
    if (out->n > vp_stats.longest) vp_stats.longest = out->n;
    return VP_OK;
}

} /* namespace gxb */

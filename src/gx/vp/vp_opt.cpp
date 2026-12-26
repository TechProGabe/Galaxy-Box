/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Packs a list of operations into NV2A vertex program words. Carried over
 * from Prime-X's xbox/src/hw/nv2a_vp.c (429ece07, GPL-3.0-or-later, same
 * owner) and changed: the search for pairs, vectors built by several ILU
 * operations, 32 names, caller-owned memory.
 *
 * The generator writes one simple operation after another over temporaries it
 * names. Every step here keeps each value's operation and operands, so nothing
 * is recomputed differently:
 * - a MOV to an output goes away, and whatever computed its source writes the
 *   output itself (and the temporary too, if it is read again);
 * - lanes nobody reads aren't written, and operations left writing nothing go;
 * - MOVs of one constant or input row into one destination become one;
 * - operations are put in a new order that respects who reads whom, so that
 *   the NV2A can run one on the MAC and one on the ILU in the same
 *   instruction, and registers are handed out for that order.
 *
 * What the hardware allows in one instruction (Prime-X draws a whole game with
 * these rules; its history has no exception to them):
 * - one constant row, with one relative flag, and one vertex input, for all
 *   operands together;
 * - the ILU reads operand slot C, so ADD and MAD, which use it, run alone;
 * - an ILU operation beside a MAC one can write only r1 as a temporary;
 * - one output register, written by one of the two;
 * - all reads happen before all writes. Older xemu versions ran the MAC first,
 *   so a pair here never writes a lane that its other half still reads. */
#include "vp_ops.h"

namespace gxb {
namespace vp {

enum { REGS = 12, U_MAC = 1, U_ILU = 2 };

/* ---- encoder ---- */

/* the mask fields count x as their top bit */
static uint32_t hw_mask(uint32_t m) { return (m & 1) << 3 | (m & 2) << 1 | (m & 4) >> 1 | (m & 8) >> 3; }
/* so do the swizzles: x in the top two bits */
static uint32_t hw_swz(uint32_t s) { return (s & 3) << 6 | (s >> 2 & 3) << 4 | (s >> 4 & 3) << 2 | (s >> 6 & 3); }

void encode(const Insn& in, uint32_t out[4]) {
    /* unused fields hold what Microsoft's and nv2a-vsh's assemblers put there:
     * identity swizzles, vertex input 0 as every source, temporary 7, output
     * address 0xFF */
    uint32_t w1 = 0x1Bu, w2 = 0x1Bu << 17 | 0x1Bu << 2 | 2u << 26 | 2u << 11, w3 = 2u << 28 | 7u << 20 | 1u << 11 | 0xFFu << 3;
    w1 |= (uint32_t)in.mac << 21 | (uint32_t)in.ilu << 25;
    for (int i = 0; i < 3; i++) {
        const Src& s = in.s[i];
        const uint32_t mux = s.mux, reg = s.idx & 15u, z = hw_swz(s.swizzle), neg = s.neg;
        if (!mux) continue;
        if (s.rel) w3 |= 2u;
        if (mux == MUX_C) w1 = (w1 & ~(0xFFu << 13)) | (uint32_t)s.idx << 13;
        if (mux == MUX_V) w1 = (w1 & ~(0xFu << 9)) | reg << 9;
        if (i == 0) {
            w1 = (w1 & ~0x1FFu) | z | neg << 8;
            w2 = (w2 & ~(3u << 26)) | mux << 26;
            if (mux == MUX_R) w2 |= reg << 28;
        } else if (i == 1) {
            w2 = (w2 & ~(0x1FFu << 17 | 3u << 11)) | z << 17 | neg << 25 | mux << 11;
            if (mux == MUX_R) w2 |= reg << 13;
        } else {
            w2 = (w2 & ~(0x1FFu << 2)) | z << 2 | neg << 10;
            w3 = (w3 & ~(3u << 28)) | mux << 28;
            if (mux == MUX_R) w2 |= reg >> 2, w3 |= (reg & 3) << 30;
        }
    }
    if (in.tmask) {
        w3 = (w3 & ~(15u << 20)) | (uint32_t)(in.tmp & 15) << 20;
        w3 |= hw_mask(in.tmask) << (in.mac != MAC_NOP ? 24 : 16);
    }
    if (in.imask) {   /* always r1; the field says so when the MAC doesn't use it */
        if (!in.tmask) w3 = (w3 & ~(15u << 20)) | 1u << 20;
        w3 |= hw_mask(in.imask) << 16;
    }
    if (in.omask) {
        w3 = (w3 & ~(0xFFu << 3)) | (uint32_t)in.out << 3 | hw_mask(in.omask) << 12;
        if (in.oilu) w3 |= 1u << 2;
    }
    out[0] = 0;
    out[1] = w1;
    out[2] = w2;
    out[3] = w3;
}

/* ---- what operations are ---- */

static bool is_ilu(const Op& o) { return o.ilu != ILU_NOP; }
static bool is_mov(const Op& o) { return o.mac == MAC_MOV; }
static bool one_lane(const Op& o) { return o.mac == MAC_ARL || is_ilu(o); }   /* every ILU op used here reads c.x */
static bool broadcasts(const Op& o) {
    return o.mac == MAC_DP3 || o.mac == MAC_DPH || o.mac == MAC_DP4 || o.ilu == ILU_RCP || o.ilu == ILU_RCC ||
           o.ilu == ILU_RSQ;
}
static bool lanewise(const Op& o) {
    return !is_ilu(o) && ((o.mac >= MAC_MOV && o.mac <= MAC_MAD) || (o.mac >= MAC_MIN && o.mac <= MAC_SGE));
}
static bool leaves_c_free(const Op& o) {
    return !is_ilu(o) && o.mac != MAC_ADD && o.mac != MAC_MAD && o.mac != MAC_ARL;
}

/* the lanes of slot s's register that an op writing `lanes` reads */
static uint8_t reads_of(const Op& o, int s, uint8_t lanes) {
    uint8_t r = 0;
    if (!o.s[s].mux) return 0;
    if (o.mac == MAC_DP4) lanes = 15;
    else if (o.mac == MAC_DP3) lanes = 7;
    else if (o.mac == MAC_DPH) lanes = s == 0 ? 7 : 15;
    else if (one_lane(o)) lanes = 1;
    for (int c = 0; c < 4; c++)
        if (lanes >> c & 1) r |= (uint8_t)(1u << (o.s[s].swizzle >> 2 * c & 3));
    return r;
}
static uint8_t temp_reads(const Work* w, int i, int s) {
    const Op& o = w->op[i];
    return o.s[s].mux == MUX_R ? reads_of(o, s, w->nd[i].tmask | w->nd[i].omask) : 0;
}

/* ---- sets of ops ---- */

static bool has(const uint32_t* set, int i) { return set[i >> 5] >> (i & 31) & 1; }
static void put(uint32_t* set, int i) { set[i >> 5] |= 1u << (i & 31); }
static int next(const uint32_t* set, int i) {   /* the first member from i on, or -1 */
    int k = i >> 5;
    if (i >= OPS_MAX) return -1;
    uint32_t b = set[k] & 0xFFFFFFFFu << (i & 31);
    while (!b) {
        if (++k >= OP_WORDS) return -1;
        b = set[k];
    }
    return k * 32 + __builtin_ctz(b);
}

static int root(Work* w, int i) {
    Node* nd = w->nd;
    while (nd[i].parent != i) i = nd[i].parent = nd[nd[i].parent].parent;
    return i;
}

/* ---- steps ---- */

/* who wrote each lane each op reads */
static int build(Work* w) {
    int16_t lastw[NAMES][4];
    uint8_t written[16] = {};
    __builtin_memset(lastw, 0xFF, sizeof lastw);
    for (int i = 0; i < w->n; i++) {
        const Op& o = w->op[i];
        Node& n = w->nd[i];
        __builtin_memset(&n, 0, sizeof n);
        __builtin_memset(n.w, 0xFF, sizeof n.w);
        n.live = 1;
        n.parent = (int16_t)i;
        if (o.mac != MAC_ARL) {
            if (o.d.out) {
                if (o.d.idx >= 16 || (written[o.d.idx] & o.d.mask)) return 0;   /* each output lane once */
                written[o.d.idx] |= o.d.mask;
                n.omask = o.d.mask;
                n.oidx = o.d.idx;
            } else {
                if (o.d.idx >= NAMES) return 0;
                n.tmask = o.d.mask;
            }
        }
        for (int s = 0; s < 3; s++) {
            const uint8_t rd = o.s[s].mux == MUX_R ? reads_of(o, s, o.d.mask) : 0;
            for (int c = 0; c < 4; c++) {
                if (!(rd >> c & 1)) continue;
                if (o.s[s].idx >= NAMES || lastw[o.s[s].idx][c] < 0) return 0;   /* read before written */
                n.w[s][c] = lastw[o.s[s].idx][c];
            }
        }
        for (int c = 0; c < 4; c++)
            if (n.tmask >> c & 1) lastw[o.d.idx][c] = (int16_t)i;
    }
    return 1;
}

/* MOV out, r: r's writers write out instead */
static void forward_outputs(Work* w) {
    for (int i = 0; i < w->n; i++) {
        const Op& o = w->op[i];
        Node& m = w->nd[i];
        bool ok = is_mov(o) && m.omask && o.s[0].mux == MUX_R && !o.s[0].neg;
        for (int c = 0; c < 4 && ok; c++) {
            if (!(m.omask >> c & 1)) continue;
            const int sc = o.s[0].swizzle >> 2 * c & 3, by = m.w[0][sc];
            if (!broadcasts(w->op[by]) && sc != c) ok = false;
            if (w->nd[by].omask && w->nd[by].oidx != m.oidx) ok = false;
        }
        if (!ok) continue;
        for (int c = 0; c < 4; c++) {
            if (!(m.omask >> c & 1)) continue;
            Node& by = w->nd[m.w[0][o.s[0].swizzle >> 2 * c & 3]];
            by.omask |= (uint8_t)(1u << c);
            by.oidx = m.oidx;
        }
        m.live = 0;
    }
}

static void drop_dead(Work* w) {
    uint8_t* need = w->lanes;
    bool arl = false;
    __builtin_memset(need, 0, sizeof w->lanes);
    for (int i = w->n - 1; i >= 0; i--) {
        const Op& o = w->op[i];
        Node& n = w->nd[i];
        if (!n.live) continue;
        if (o.mac == MAC_ARL) {
            n.live = arl;
            continue;
        }
        n.tmask &= need[i];
        if (!n.tmask && !n.omask) {
            n.live = 0;
            continue;
        }
        for (int s = 0; s < 3; s++) {
            const uint8_t rd = temp_reads(w, i, s);
            if (o.s[s].rel) arl = true;
            for (int c = 0; c < 4; c++)
                if (rd >> c & 1) need[n.w[s][c]] |= (uint8_t)(1u << c);
        }
    }
}

static bool same_row(const Src& a, const Src& b) {
    return a.mux == b.mux && a.idx == b.idx && a.neg == b.neg && a.rel == b.rel;
}

/* two ops of one kind, from the same constant and input rows, into one
 * destination: one op that writes both */
static void merge(Work* w) {
    for (int j = 0; j < w->n; j++) {
        const Op& oj = w->op[j];
        Node& nj = w->nd[j];
        if (!nj.live || !lanewise(oj)) continue;
        if (oj.s[0].mux == MUX_R || oj.s[1].mux == MUX_R || oj.s[2].mux == MUX_R) continue;
        for (int i = j - 1; i >= 0; i--) {
            Op& oi = w->op[i];
            Node& ni = w->nd[i];
            if (!ni.live || oi.mac != oj.mac || is_ilu(oi)) continue;
            bool ok = same_row(oi.s[0], oj.s[0]) && same_row(oi.s[1], oj.s[1]) && same_row(oi.s[2], oj.s[2]);
            if (ok && nj.tmask) ok = !ni.omask && !nj.omask && oi.d.idx == oj.d.idx && !(ni.tmask & nj.tmask);
            else if (ok) ok = !ni.tmask && ni.oidx == nj.oidx && !(ni.omask & nj.omask);
            /* nothing in between may touch the lanes the earlier op now writes */
            for (int k = i + 1; k < j && ok && nj.tmask; k++) {
                if (!w->nd[k].live) continue;
                if (!w->op[k].d.out && w->op[k].d.idx == oj.d.idx && (w->nd[k].tmask & nj.tmask)) ok = false;
                for (int s = 0; s < 3; s++)
                    if (w->op[k].s[s].mux == MUX_R && w->op[k].s[s].idx == oj.d.idx &&
                        (temp_reads(w, k, s) & nj.tmask))
                        ok = false;
            }
            if (!ok) continue;
            for (int c = 0; c < 4; c++)
                if ((nj.tmask | nj.omask) >> c & 1)
                    for (int s = 0; s < 3; s++)
                        oi.s[s].swizzle = (uint8_t)((oi.s[s].swizzle & ~(3u << 2 * c)) | (oj.s[s].swizzle & 3u << 2 * c));
            ni.tmask |= nj.tmask;
            ni.omask |= nj.omask;
            nj.live = 0;
            for (int k = j + 1; k < w->n; k++)
                for (int s = 0; s < 3; s++)
                    for (int c = 0; c < 4; c++)
                        if (w->nd[k].w[s][c] == j) w->nd[k].w[s][c] = (int16_t)i;
            break;
        }
    }
}

/* vregs (ops whose lanes are read together stay in one register) and what
 * each op waits for */
static void dependencies(Work* w) {
    int arl = -1;
    __builtin_memset(w->pred, 0, sizeof w->pred);
    __builtin_memset(w->rdr, 0, sizeof w->rdr);
    for (int i = 0; i < w->n; i++) {
        const Op& o = w->op[i];
        if (!w->nd[i].live) continue;
        if (o.mac == MAC_ARL) arl = i;
        for (int s = 0; s < 3; s++) {
            const uint8_t rd = temp_reads(w, i, s);
            int first = -1;
            if (o.s[s].rel && arl >= 0) put(w->pred[i], arl);
            for (int c = 0; c < 4; c++) {
                if (!(rd >> c & 1)) continue;
                const int by = w->nd[i].w[s][c];
                put(w->pred[i], by);
                put(w->rdr[by], i);
                if (first < 0) first = by;
                else {
                    const int a = root(w, by), b = root(w, first);
                    w->nd[a].parent = (int16_t)b;
                }
            }
        }
    }
    /* an op that overwrites a lane of its own vreg waits for the lane's readers */
    for (int j = 0; j < w->n; j++) {
        if (!w->nd[j].live || !w->nd[j].tmask) continue;
        for (int i = 0; i < j; i++) {
            if (!w->nd[i].live || !(w->nd[i].tmask & w->nd[j].tmask) || root(w, i) != root(w, j)) continue;
            put(w->pred[j], i);
            /* readers after j read op i's other lanes */
            for (int k = next(w->rdr[i], 0); k >= 0 && k < j; k = next(w->rdr[i], k + 1)) put(w->pred[j], k);
        }
    }
}

/* ---- schedule ---- */

struct R1 {
    int16_t own[4];   /* the vreg in each lane of r1, or -1 */
    int wanted;       /* RCPs, RSQs and EXPs still to place */
};

/* may op l's temporary go to r1? */
static bool r1_open(Work* w, const R1& r1, int l) {
    const int v = root(w, l);
    if (w->nd[v].r1) return w->nd[v].r1 == 1;
    for (int c = 0; c < 4; c++)
        if (w->lanes[v] >> c & 1 && r1.own[c] >= 0) return false;
    return true;
}
static void r1_take(Work* w, R1& r1, int l) {
    const int v = root(w, l);
    w->nd[v].r1 = 1;
    for (int c = 0; c < 4; c++)
        if (w->lanes[v] >> c & 1) r1.own[c] = (int16_t)v;
}

/* can l run on the ILU beside m on the MAC? */
static bool can_pair(Work* w, const R1& r1, int m, int l) {
    const Op& om = w->op[m];
    const Op& ol = w->op[l];
    const Src sl = is_mov(ol) ? ol.s[0] : ol.s[2];
    if (!leaves_c_free(om) || !(is_ilu(ol) || is_mov(ol))) return false;
    if (w->nd[m].omask && w->nd[l].omask) return false;
    if (w->nd[l].tmask && !r1_open(w, r1, l)) return false;
    if (w->nd[l].tmask && is_mov(ol) && r1.wanted) return false;   /* a copy would sit in r1 for long */
    if (w->nd[m].tmask && (w->nd[root(w, m)].r1 == 1 || (w->nd[l].tmask && root(w, m) == root(w, l)))) return false;
    for (int i = 0; i < 2; i++) {
        const Src& s = om.s[i];
        if (s.mux == sl.mux && s.mux != MUX_R && (s.idx != sl.idx || s.rel != sl.rel)) return false;
    }
    return true;
}

/* Goes through the ops in program order, but looks up to `window` ops ahead
 * for two that can share an instruction. Looking further finds more pairs and
 * keeps more values alive; 0 is one op per instruction. */
static int schedule(Work* w, int window) {
    R1 r1 = {{-1, -1, -1, -1}, 0};
    int cur = 0, left = 0;
    for (int i = 0; i < w->n; i++) w->nd[i].last = 0;
    __builtin_memset(w->lanes, 0, sizeof w->lanes);
    for (int i = 0; i < w->n; i++) {
        Node& n = w->nd[i];
        n.pos = -1;
        n.paired = n.r1 = 0;
        if (!n.live) continue;
        left++;
        r1.wanted += is_ilu(w->op[i]);
        n.npred = n.nrd = 0;
        for (int k = 0; k < OP_WORDS; k++) {
            n.npred += (int16_t)__builtin_popcount(w->pred[i][k]);
            n.nrd += (int16_t)__builtin_popcount(w->rdr[i][k]);
        }
        const int v = root(w, i);
        w->lanes[v] |= n.tmask;
        w->nd[v].last += (int16_t)(1 + n.nrd);   /* events until the vreg is done with */
    }
    /* a register written by a real MAC op can't be the ILU's r1 */
    for (int i = 0; i < w->n; i++)
        if (w->nd[i].live && w->nd[i].tmask && !is_ilu(w->op[i]) && !is_mov(w->op[i])) w->nd[root(w, i)].r1 = 2;

    int head = 0;   /* the first op not scheduled; it only waits for earlier ones, so it is ready */
    while (left) {
        int m = -1, l = -1, first_mac = -1;
        if (cur >= VP_MAX_INSNS) return 0;
        while (!w->nd[head].live || w->nd[head].pos >= 0) head++;
        const int end = head + window < w->n ? head + window + 1 : w->n;
        auto ready = [w](int i) { return w->nd[i].live && w->nd[i].pos < 0 && !w->nd[i].npred; };
        for (int i = head; i < end && first_mac < 0; i++)
            if (ready(i) && !is_ilu(w->op[i])) first_mac = i;
        /* a ready RCP, RSQ or EXP beside the first MAC op that takes it */
        for (int i = head; i < end && l < 0 && first_mac >= 0; i++) {
            if (!ready(i) || !is_ilu(w->op[i])) continue;
            for (int j = first_mac; j < end; j++)
                if (ready(j) && !is_ilu(w->op[j]) && can_pair(w, r1, j, i)) {
                    m = j, l = i;
                    break;
                }
        }
        /* else a MOV beside the first MAC op, or that op, a MOV, beside another */
        for (int i = first_mac + 1; i < end && l < 0 && first_mac >= 0; i++) {
            if (!ready(i) || is_ilu(w->op[i])) continue;
            if (is_mov(w->op[i]) && can_pair(w, r1, first_mac, i)) m = first_mac, l = i;
            else if (is_mov(w->op[first_mac]) && can_pair(w, r1, i, first_mac)) m = i, l = first_mac;
        }
        if (l < 0) {
            if (first_mac >= 0) m = first_mac;
            else l = head;
        }
        w->at[cur][0] = (int16_t)m;
        w->at[cur][1] = (int16_t)l;
        if (l >= 0 && w->nd[l].tmask) {
            /* alone it may write any register, but the rest of its vector may still want r1 */
            if (m >= 0 || r1_open(w, r1, l)) r1_take(w, r1, l);
            else w->nd[root(w, l)].r1 = 2;
        }
        for (int k = 0; k < 2; k++) {
            const int p = k ? l : m;
            if (p < 0) continue;
            Node& n = w->nd[p];
            if (k == 0 && n.tmask) {
                Node& v = w->nd[root(w, p)];
                if (!v.r1) v.r1 = 2;
            }
            n.pos = (int16_t)cur;
            n.unit = k ? U_ILU : U_MAC;
            n.paired = m >= 0 && l >= 0;
            left--;
            r1.wanted -= is_ilu(w->op[p]);
            w->nd[root(w, p)].last--;
            for (int i = 0; i < w->n; i++)
                if (has(w->pred[i], p)) w->nd[i].npred--;
            for (int i = next(w->pred[p], 0); i >= 0; i = next(w->pred[p], i + 1))
                if (has(w->rdr[i], p)) w->nd[root(w, i)].last--;
        }
        for (int c = 0; c < 4; c++)
            if (r1.own[c] >= 0 && !w->nd[r1.own[c]].last) r1.own[c] = -1;
        cur++;
    }
    return cur;
}

/* ---- registers ---- */

/* one lane of two vregs in one register, alive over [d, u] */
static bool clash(const Work* w, int d1, int u1, int d2, int u2) {
    if (d1 == d2) return true;
    if (d1 > d2) {
        int t = d1;
        d1 = d2, d2 = t;
        t = u1, u1 = u2, u2 = t;
    }
    if (d2 < u1) return true;
    /* written where the other is read last: fine within one op, not across a pair */
    return d2 == u1 && w->at[d2][0] >= 0 && w->at[d2][1] >= 0;
}

static int registers(Work* w) {
    int count = 0;
    __builtin_memset(w->nor1, 0, sizeof w->nor1);
    for (int i = 0; i < w->n; i++)
        for (int c = 0; c < 4; c++) w->d[i][c] = 0x7FFF, w->u[i][c] = -1;
    for (int i = 0; i < w->n; i++) {
        Node& n = w->nd[i];
        if (!n.live || !n.tmask) continue;
        const int v = root(w, i);
        int last = n.pos;
        for (int j = next(w->rdr[i], 0); j >= 0; j = next(w->rdr[i], j + 1))
            if (w->nd[j].pos > last) last = w->nd[j].pos;
        for (int c = 0; c < 4; c++) {
            if (!(n.tmask >> c & 1)) continue;
            if (n.pos < w->d[v][c]) w->d[v][c] = n.pos;
            if (last > w->u[v][c]) w->u[v][c] = (int16_t)last;
        }
        if (n.paired && n.unit == U_MAC) w->nor1[v] = 1;
    }
    /* r1's own first, then by first write */
    for (int pass = 0; pass < 2; pass++) {
        const int base = count;
        for (int i = 0; i < w->n; i++) {
            if (!w->nd[i].live || !w->lanes[i] || (w->nd[i].r1 == 1) != (pass == 0) || root(w, i) != i) continue;
            int start = 0x7FFF, j;
            for (int c = 0; c < 4; c++)
                if (w->d[i][c] < start) start = w->d[i][c];
            for (j = count; j > base; j--) {
                int other = 0x7FFF;
                for (int c = 0; c < 4; c++)
                    if (w->d[w->order[j - 1]][c] < other) other = w->d[w->order[j - 1]][c];
                if (other <= start) break;
                w->order[j] = w->order[j - 1];
            }
            w->order[j] = (int16_t)i;
            count++;
        }
    }
    for (int i = 0; i < count; i++) {
        const int v = w->order[i];
        const bool r1 = w->nd[v].r1 == 1;
        int p = r1 ? 1 : 0;
        for (;; p++) {
            bool ok = !(p == 1 && !r1 && w->nor1[v]);
            for (int q = 0; q < i && ok; q++) {
                const int o = w->order[q], both = w->lanes[o] & w->lanes[v];
                if (w->nd[o].reg != p) continue;
                for (int c = 0; c < 4 && ok; c++)
                    if (both >> c & 1 && clash(w, w->d[o][c], w->u[o][c], w->d[v][c], w->u[v][c])) ok = false;
            }
            if (ok) break;
            if (r1 || p == REGS - 1) return 0;
        }
        w->nd[v].reg = (uint8_t)p;
    }
    return 1;
}

static Src physical(Work* w, int i, int s) {
    Src r = w->op[i].s[s];
    const uint8_t rd = temp_reads(w, i, s);
    if (rd) r.idx = w->nd[root(w, w->nd[i].w[s][__builtin_ctz(rd)])].reg;
    return r;
}

static void note_reads(VpProgram* out, const Src& s) {
    if (s.mux == MUX_C) out->reads[s.idx >> 5] |= 1u << (s.idx & 31);
}

static void write_out(Work* w, int count, VpProgram* out) {
    for (int p = 0; p < count; p++) {
        Insn in = {};
        const int m = w->at[p][0], l = w->at[p][1];
        if (m >= 0) {
            const Node& n = w->nd[m];
            in.mac = w->op[m].mac;
            for (int s = 0; s < 3; s++) in.s[s] = physical(w, m, s);
            if (n.tmask) in.tmp = w->nd[root(w, m)].reg, in.tmask = n.tmask;
            if (n.omask) in.out = n.oidx, in.omask = n.omask;
        }
        if (l >= 0) {
            const Node& n = w->nd[l];
            const bool mov = is_mov(w->op[l]);
            in.ilu = mov ? (uint8_t)ILU_MOV : w->op[l].ilu;
            in.s[2] = physical(w, l, mov ? 0 : 2);
            if (n.tmask && m >= 0) in.imask = n.tmask;
            else if (n.tmask) in.tmp = w->nd[root(w, l)].reg, in.tmask = n.tmask;
            if (n.omask) in.out = n.oidx, in.omask = n.omask, in.oilu = 1;
        }
        for (int s = 0; s < 3; s++) note_reads(out, in.s[s]);
        encode(in, &out->words[p * 4]);
    }
    out->words[count * 4 - 1] |= 1u;   /* FINAL */
    out->n = (uint16_t)count;
}

int optimize(Work* w, VpProgram* out) {
    if (w->overflow || !w->n || !build(w)) return 0;
    forward_outputs(w);
    drop_dead(w);
    merge(w);
    dependencies(w);
    static const uint8_t windows[] = {64, 32, 16, 8, 4, 0};
    for (int window : windows) {
        const int count = schedule(w, window);
        if (count && registers(w)) {
            write_out(w, count, out);
            return 1;
        }
    }
    return 0;
}

} /* namespace vp */
} /* namespace gxb */

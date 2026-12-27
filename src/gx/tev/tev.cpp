// tev.cpp - GX TEV state -> NV2A register combiner passes.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Grown from Prime-X's xbox/src/hw/nv2a_rc.c (429ece07, GPL-3.0-or-later), itself from OpenCrossing-Xbox's
// xbox_tev_rc.c: the input mappings, the lerp as two products, constants resolved per draw and the unit-vector
// dot products for swap tables come from there. New here: stages become a graph that is merged and scheduled,
// range and rounding bounds, compares, the final combiner as a ninth stage, and splitting into passes.
//
// One pass is built in two steps. Builder::run() walks the TEV stages and turns them into nodes, each at most
// one combiner operation (AB + CD). Builder::finish() drops unused nodes, packs the rest into stages, gives
// them registers and writes the words.
#include "tev.h"

#include <string.h>

namespace gxb {
namespace tev {
namespace {

// ---- the hardware's numbers ----
enum { S_ZERO = 0, S_C0 = 1, S_FOG = 3, S_V0 = 4, S_T0 = 8, S_R0 = 12, S_EF = 15 };
enum { M_UID = 0, M_UINV = 1, M_EXPN = 2, M_EXPNEG = 3, M_HBN = 4, M_HBNEG = 5, M_SID = 6, M_SNEG = 7 };
enum { MAP_NONE = 0, MAP_BIAS = 1, MAP_X2 = 2, MAP_X2_BIAS = 3, MAP_X4 = 4, MAP_HALF = 6 };
const uint32_t kOcwCdDot = 1u << 12, kOcwAbDot = 1u << 13, kOcwMux = 1u << 14;
const uint32_t kControl = 1u << 8 | 1u << 12 | 1u << 16;   // mux on R0.a's top bit, C0 and C1 per stage

// ---- operands ----
enum { V_ZERO = 0, V_CONST = 1, V_RAS0 = 2, V_RAS1 = 3, V_TEX = 4, V_NODE = 32, kMaxNodes = 144 };

struct Op {
    uint8_t v;         // V_*
    uint8_t map : 3;
    uint8_t ch : 1;    // color operation: 0 rgb, 1 alpha in all three; alpha operation: 0 blue, 1 alpha
    uint8_t rn : 4;    // the register may be negative where the value means 0. Wide, so that no bit is unused: nodes
                       // are compared byte by byte, and nothing sets unused bits
    uint16_t ref;      // V_CONST
};
const Op kZero = {V_ZERO, M_UID, 0, 0, 0};
const Op kOne = {V_ZERO, M_UINV, 0, 0, 0};
const Op kHalf = {V_ZERO, M_HBNEG, 0, 0, 0};
const Op kMinusHalf = {V_ZERO, M_HBN, 0, 0, 0};

inline uint16_t mkref(int kind, int param) { return (uint16_t)(kind << 8 | param); }
inline bool same_src(Op a, Op b) { return a.v == b.v && a.ch == b.ch && a.ref == b.ref; }
inline bool same(Op a, Op b) { return same_src(a, b) && a.map == b.map; }
inline bool is_zero(Op o) { return o.v == V_ZERO && o.map == M_UID; }
inline bool is_one(Op o) { return o.v == V_ZERO && o.map == M_UINV; }

bool invert(Op* o) {   // 1 - x
    if (o->map == M_UID) o->map = M_UINV;
    else if (o->map == M_UINV) o->map = M_UID;
    else return o->v == V_ZERO && o->map == M_HBNEG;
    return true;
}

bool negate(Op* o) {
    if (o->v == V_ZERO) {
        switch (o->map) {
            case M_UID: return true;
            case M_UINV: o->map = M_EXPN; return true;
            case M_EXPN: o->map = M_UINV; return true;
            case M_HBNEG: o->map = M_HBN; return true;
            case M_HBN: o->map = M_HBNEG; return true;
            default: return false;
        }
    }
    switch (o->map) {
        case M_UID: if (o->rn) return false; o->map = M_SNEG; return true;
        case M_SID: o->map = M_SNEG; return true;
        case M_EXPN: o->map = M_EXPNEG; return true;
        case M_EXPNEG: o->map = M_EXPN; return true;
        default: return false;
    }
}

struct Term { Op a, b; };
const Term kNoTerm = {{V_ZERO, M_UID, 0, 0, 0}, {V_ZERO, M_UID, 0, 0, 0}};

inline Term plain(Op o) { Term t = {o, kOne}; return t; }
inline Term product(Op a, Op b) {   // a factor of one always ends up in b
    Term t = {a, b};
    if (is_one(a)) { t.a = b; t.b = a; }
    return t;
}
bool negate(Term* t) { return negate(&t->a) || negate(&t->b); }

// ---- values: what the compiler knows about a TEV register or input ----
struct Val {
    Op o;              // reads the value, sign included
    int16_t lo, hi;    // in GX's integer steps
    uint16_t err;      // worst difference from GX, in quarter steps
    uint8_t why;
};
enum { kErrMax = 4 * 255 };

inline Val val(Op o, int lo, int hi) { Val v = {o, (int16_t)lo, (int16_t)hi, 0, 0}; return v; }
inline Val zero_val() { return val(kZero, 0, 0); }
inline bool is_zero(const Val& v) { return is_zero(v.o); }

enum { N_SUM = 0, N_MUX = 1, N_DOT = 2, N_SEL = 3 };

struct Node {
    Term t[2];
    uint8_t kind, alpha, map, sel;   // sel: the N_SEL node a mux tests
    // not part of what the node computes:
    uint8_t in_unit_range;           // the sum is known to be in 0..1
    uint8_t live, stage, last, unit, phys;
};
enum { kNodeKey = offsetof(Node, in_unit_range) };
static_assert(__has_unique_object_representations(Node), "Builder::add compares nodes with memcmp");

// ---- the running color through the stages, for splitting ----
struct Chain {
    uint8_t slot[kMaxStages];   // which input of the stage carries it: 0 a, 1 b, 3 d, kNoSlot
    uint8_t reg[kMaxStages];    // the TEV register it is read from
    uint8_t sat[kMaxStages];    // the stage can add past 1
};
enum { kNoSlot = 0xFF };

enum Mode {
    MODE_FULL,         // stages 0..hi
    MODE_TAIL_SCALAR,  // stages lo..hi over the frame buffer: rgb what is added, alpha what multiplies it
    MODE_TAIL_MUL,     // the same with a color to multiply: rgb is only that
    MODE_TAIL_ADD,     // and rgb only what is added
    MODE_SHARE         // the part of the final color that enters in stages lo..hi
};
enum { FAIL_NONE = 0, FAIL_SHAPE = 100 };   // others: kErr*

// The alphas that a pair of alpha compares lets through, where no single one does the same: lo..hi, or all but those between the two
struct Window {
    uint8_t lo, hi;
    bool inside;
    uint8_t out() const { return inside ? 0 : (uint8_t)(lo + 1); }   // one that never passes
};

struct Job {
    uint8_t mode, lo, hi;
    bool want_rgb, want_alpha;
    bool keep_alpha;   // a later pass still needs the real alpha
    const Window* window = nullptr;   // alphas that don't pass become out()
    bool wrap = false;                // the last stage's alpha, if it can pass 255, is cut to 8 bits as GX does
};

struct Builder {
    const State& s;
    const Chain& ch;
    Pass& p;
    Node node[kMaxNodes];
    int nnodes;
    struct TexKey { uint8_t tex, ind, bend; } texkey[kMaxStages];   // bend 0: not bent
    int ntex;
    int fail;
    int last_sel;
    // results
    Op root_rgb, root_a;
    bool adds, scales;     // a tail pass adds a color; multiplies by something other than one
    uint8_t why;
    int err;
    bool loose = false;    // one constant for a register that is read both with its sign and without, as if it fitted

    Builder(const State& st, const Chain& c, Pass& pass) : s(st), ch(c), p(pass) {}

    // ---- nodes ----
    int add(const Node& n) {
        int i;
        for (i = 0; i < nnodes; i++)   // R0.a holds one mux selector at a time, so only the newest can be shared
            if (!memcmp(&node[i], &n, kNodeKey) && (n.kind != N_SEL || i == last_sel)) return i;
        if (nnodes == kMaxNodes) { fail = kErrTooComplex; return 0; }
        node[nnodes] = n;
        if (n.kind == N_SEL) last_sel = nnodes;
        return nnodes++;
    }
    Op emit(int kind, int alpha, Term t0, Term t1, int map = MAP_NONE, bool in_range = false, int sel = 0) {
        Node n;
        memset(&n, 0, sizeof n);
        n.t[0] = t0;
        n.t[1] = t1;
        uint16_t slots[4] = {0, 0, 0, 0};   // a stage has two constants; a third goes through a register
        for (int i = 0; i < 4; i++) {
            Op& o = i & 1 ? n.t[i >> 1].b : n.t[i >> 1].a;
            if (take(slots, o, alpha)) continue;
            Op c = o;
            c.map = M_UID;
            c = emit(N_SUM, o.ch, plain(c), kNoTerm);
            c.map = o.map;
            o = c;
        }
        n.kind = (uint8_t)kind;
        n.alpha = (uint8_t)alpha;
        n.map = (uint8_t)map;
        n.sel = (uint8_t)sel;
        n.in_unit_range = in_range;
        Op o = {(uint8_t)(V_NODE + add(n)), M_UID, (uint8_t)(alpha & 1), 0, 0};
        return o;
    }

    // Replaces a term that only copies a sum by the sum itself, if the two still fit one operation.
    void merge(int alpha, Term* t, int* n) {
        for (int i = 0; i < *n && *n <= 2; i++) {
            Op o = t[i].a;
            if (!is_one(t[i].b) || o.v < V_NODE || o.map != M_UID) continue;
            const Node& src = node[o.v - V_NODE];
            if (src.kind != N_SUM || src.alpha != alpha || src.map != MAP_NONE || !src.in_unit_range) continue;
            int k = is_zero(src.t[1].a) ? 1 : 2;
            if (*n - 1 + k > 2) continue;
            uint16_t slots[4] = {0, 0, 0, 0};
            bool room = take(slots, src.t[0].a, alpha) && take(slots, src.t[0].b, alpha) &&
                        take(slots, src.t[1].a, alpha) && take(slots, src.t[1].b, alpha);
            if (*n == 2) room = room && take(slots, t[1 - i].a, alpha) && take(slots, t[1 - i].b, alpha);
            if (!room) continue;
            t[i] = src.t[0];
            if (k == 2) t[(*n)++] = src.t[1];
            return;
        }
    }

    // as TEV input a, b or c, which GX cuts to 8 bits
    Val as_u8(Val v) const {
        if (!loose && v.o.v == V_CONST && v.o.map != M_UINV && (v.o.ref >> 8 == kRefRegRgb || v.o.ref >> 8 == kRefRegOne)) {   // the processor does that: another constant
            v.o.ref = (uint16_t)(v.o.ref & ~(3 << 2));   // kRegUnsigned
            v.o.map = M_UID;
            v.lo = 0;
            v.hi = 255;
            v.err = 0;
            return v;
        }
        if (v.lo < 0) {
            v.why |= kWhyWrap;
            if (v.o.map == M_SID) { v.o.map = M_UID; v.o.rn = 1; }
            else if (v.o.map == M_SNEG) v.o = kZero;
            v.lo = 0;
            if (v.hi < 0) v.hi = 0;
        }
        return v;
    }

    // ---- one TEV stage's color or alpha: (d +- lerp(a, b, c) + bias) * scale ----
    Val regular(int alpha, Val a, Val b, Val c, Val d, bool sub, int bias, int scale, bool clamp) {
        Term lerp[2], t[4];
        int nl = 0, n = 0, map = MAP_NONE, e, lo, hi, llo, lhi, extra = 0;
        const int mul = scale == 3 ? 1 : 1 << scale;
        bool rounds = false;
        Val r;

        a = as_u8(a);
        b = as_u8(b);
        c = as_u8(c);
        r = zero_val();
        r.why = d.why;
        // (a wrapped input may just have turned into zero, so its reason counts even if its value does not)
        r.why |= is_one(c.o) ? b.why : is_zero(c) && !c.why ? a.why : a.why | b.why | c.why;
        if (is_zero(c) || is_one(c.o) || same(a.o, b.o)) {
            const Val& x = is_one(c.o) ? b : a;
            if (!is_zero(x)) lerp[nl++] = plain(x.o);
            e = x.err;
            llo = x.lo;
            lhi = x.hi;
        } else {
            Op ci = c.o;
            if (!invert(&ci)) {   // a signed constant: through a register
                c.o = emit(N_SUM, alpha, plain(c.o), kNoTerm);
                c.o.rn = 1;
                ci = c.o;
                invert(&ci);
            }
            if (!is_zero(a)) lerp[nl++] = product(a.o, ci);
            if (!is_zero(b)) lerp[nl++] = product(b.o, c.o);
            e = 0;
            if (!is_zero(a) || !is_zero(b)) {
                e = (a.err > b.err ? a.err : b.err) + c.err;
            }
            llo = 0;
            lhi = 255;
            // (one * c needs no rounding on either side)
            rounds = nl == 2 || (nl == 1 && (!is_one(lerp[0].b) || scale));
        }
        lo = d.lo + (sub ? -lhi : llo) + (bias == 1 ? 128 : bias == 2 ? -128 : 0);
        hi = d.hi + (sub ? -llo : lhi) + (bias == 1 ? 128 : bias == 2 ? -128 : 0);
        if (scale == 3) { lo >>= 1; hi >>= 1; } else { lo *= mul; hi *= mul; }

        // nothing to compute: the register is another name for the input
        if (!bias && !scale && (nl == 0 || (nl == 1 && !sub && is_zero(d) && is_one(lerp[0].b)))) {
            Op o = nl ? lerp[0].a : d.o;
            if (nl) d.err = (uint16_t)e;
            if (lo >= 0 || !clamp || o.map == M_SID) {
                if (lo < 0 && clamp) { o.map = M_UID; o.rn = 1; lo = 0; }
                if (hi < lo) hi = lo;
                r.o = o;
                r.lo = (int16_t)lo;
                r.hi = (int16_t)hi;
                r.err = d.err;
                return r;
            }
        }

        // The bias comes free with the output, but only downwards and only for a scale of 1 or 2.
        if (scale == 1) map = MAP_X2;
        else if (scale == 2) map = MAP_X4;
        else if (scale == 3) map = MAP_HALF;
        Op half = kHalf;
        int nbias = 0;
        if (bias == 2 && scale < 2) map += MAP_BIAS;
        else if (bias) { nbias = 1; if (bias == 2) half = kMinusHalf; }

        int nd = !is_zero(d);
        bool neg_ok = true;
        if (sub) {
            for (int i = 0; i < nl; i++) {
                t[i] = lerp[i];
                if (!negate(&t[i])) neg_ok = false;
            }
        }
        if (nl == 2 ? nd + nbias > 0 || !neg_ok : !neg_ok) {   // the lerp gets a stage of its own
            Op o = emit(N_SUM, alpha, lerp[0], nl == 2 ? lerp[1] : kNoTerm, MAP_NONE, true);
            if (sub) o.map = M_SNEG;
            if (rounds) extra++;
            t[n++] = plain(o);
        } else {
            for (int i = 0; i < nl; i++) t[n++] = sub ? t[i] : lerp[i];
        }
        if (nd) t[n++] = plain(d.o);
        if (nbias && n == 2) {   // three terms: put the half into an input mapping, or use one more stage
            int i;
            for (i = 0; i < 2; i++) {
                Op& o = t[i].a;
                if (!is_one(t[i].b) || o.v == V_ZERO) continue;
                if (bias == 1 && o.map == M_SNEG) { o.map = M_HBNEG; break; }
                if (bias == 2 && o.map == M_UID) { o.map = M_HBN; break; }
            }
            if (i == 2) {
                extra++;
                if (nl && (bias == 1) == sub) {   // product and half have opposite signs: no overflow
                    Op o = emit(N_SUM, alpha, t[0], plain(half));
                    o.map = M_SID;
                    t[0] = t[1];
                    t[1] = plain(o);
                } else {                          // clamping early changes nothing: the half pushes the same way
                    Op o = emit(N_SUM, alpha, t[0], t[1], scale == 3 ? MAP_HALF : MAP_NONE);
                    o.map = M_SID;
                    t[0] = plain(o);
                    t[1] = plain(half);
                    if (scale == 3) { map = MAP_NONE; t[1].b = kHalf; }
                }
            }
        } else if (nbias) {
            t[n++] = plain(half);
        }
        merge(alpha, t, &n);
        while (n < 2) t[n++] = kNoTerm;
        r.o = emit(N_SUM, alpha, t[0], t[1], map, map == MAP_NONE && lo >= 0 && hi <= 255);

        // Rounding. The lerp's 256ths against 255ths: up to half a step; GX and the combiners round once each.
        e = (e + d.err) * mul;
        if (rounds) e += 2 * mul + 4;
        if (bias) e += 2 * mul + (rounds ? 0 : 2);
        e += 2 * mul * extra;
        if (scale == 3) e = e / 2 + 6;
        e &= ~3;                           // both sides hold whole steps
        r.err = (uint16_t)(e > kErrMax ? kErrMax : e);

        if (clamp) {
            r.o.rn = lo < 0;
            if (lo < 0) lo = 0;
            if (hi > 255) hi = 255;
        } else if (lo < -255 || hi > 255) {
            r.why |= kWhyRange;
            if (lo < -255) lo = -255;
            if (hi > 255) hi = 255;
        }
        if (hi < lo) hi = lo;
        r.lo = (int16_t)lo;
        r.hi = (int16_t)hi;
        if (lo < 0) r.o.map = M_SID;
        return r;
    }

    // ---- compares ----
    Op channel(Op o, int c) {   // one channel of a color, for an alpha operation
        if (o.v == V_ZERO) {
            if (o.map != M_HBNEG) return o;
            Op k = {V_CONST, M_UID, 1, 0, mkref(kRefKonstOne, 4)};   // 128 exactly, not a half
            return k;
        }
        if (o.ch) return o;
        if (o.v == V_CONST) {
            int kind = o.ref >> 8, par = o.ref & 0xFF;
            o.ch = 1;
            o.ref = kind == kRefRegRgb ? mkref(kRefRegOne, par | c << 4)
                                       : mkref(kRefKonstOne, 0x10 + (par & 3) + 4 * c);
            return o;
        }
        if (c == 2) return o;   // alpha operations read blue for free
        Op unit = {V_CONST, M_UID, 0, 0, mkref(kRefMask, 1 << c)};
        Op src = o;
        src.map = M_UID;
        Op d = emit(N_DOT, 0, product(src, unit), kNoTerm);
        d.rn = o.rn;
        return d;
    }
    // x >= y ? yes : no
    Op select(int alpha, Op x, Op y, Op yes, Op no) {
        Op h = y;
        if (h.v == V_ZERO) h = is_zero(h) ? kHalf : kMinusHalf;
        else h.map = M_HBNEG;
        int sel = emit(N_SEL, 1, plain(x), plain(h)).v - V_NODE;
        return emit(N_MUX, alpha, plain(no), plain(yes), MAP_NONE, false, sel);
    }
    static Op literal(int v) {
        Op o = {V_CONST, M_UID, 1, 0, mkref(kRefLiteral, v)};
        return o;
    }
    // Two selects, the first in the color half, so that they take three stages and not four. (a can be a blue, which both halves can read.)
    Op through(const Window& w, Op a) {
        const Op out = w.inside ? kZero : literal(w.out());
        const Op half = select(0, a, literal(w.inside ? w.lo : w.hi), a, out);
        return w.inside ? select(1, literal(w.hi), a, half, out) : select(1, literal(w.lo), a, a, half);
    }
    // An alpha of a + b * c + d, plus a half or not, that goes past 255 and isn't clamped: its low 8 bits. No register holds the sum, but one
    // holds it less 255. 256 would be right; the one step only matters just above 255.
    Val wrapped(const Val a[4], int bias) {
        const bool always = bias && a[3].lo >= 128;   // then nothing else is needed, and 256 it is
        const int less = always ? 128 : bias ? 127 : 255;
        Op back = less == 255 ? kOne : literal(less);
        negate(&back);
        Val d = val(emit(N_SUM, 1, plain(a[3].o), plain(back)), a[3].lo - less, a[3].hi - less);
        if (!always) d.o.map = M_SID;
        d.err = a[3].err;
        d.why = a[3].why;
        Val v = regular(1, a[0], a[1], a[2], d, false, 0, 0, false);
        if (always) return v;
        Op whole = emit(N_SUM, 0, plain(v.o), plain(kOne)), over = v.o;
        over.map = M_UID;
        over.rn = 1;
        v.o = select(1, v.o, kZero, over, whole);
        v.why |= kWhyRange;
        v.lo = 0;
        v.hi = 255;
        return v;
    }
    Val compare(int alpha, int op, const Val ca[2], const Val aa[2], Val c, Val d, bool clamp) {
        const int width = (op - 8) >> 1;
        const bool eq = op & 1;
        Val x, y, r = zero_val();
        Op part[3];
        int nparts = 1, i, k;

        if (alpha && width == 3) { x = as_u8(aa[0]); y = as_u8(aa[1]); }
        else { x = as_u8(ca[0]); y = as_u8(ca[1]); }
        c = as_u8(c);
        if (!alpha && width == 3 && !(x.o.ch && y.o.ch)) nparts = 3;
        for (i = 0; i < nparts; i++) {
            const int first = nparts == 3 ? i : 0, last = nparts == 3 ? i : width == 3 ? 0 : width;
            Op t = eq ? c.o : kZero;
            for (k = first; k <= last; k++) {
                const bool one = alpha && width == 3;
                Op xc = one ? channel_one(x.o) : channel(x.o, k), yc = one ? channel_one(y.o) : channel(y.o, k);
                if (!is_zero(t)) t = select(alpha, xc, yc, t, kZero);
                if (eq) { if (!is_zero(t)) t = select(alpha, yc, xc, t, kZero); }
                else t = select(alpha, yc, xc, t, c.o);
            }
            part[i] = t;
        }
        if (nparts == 3) {
            Term m[3];
            for (i = 0; i < 3; i++) {
                Op unit = {V_CONST, M_UID, 0, 0, mkref(kRefMask, 1 << i)};
                m[i] = product(part[i], unit);
            }
            part[0] = emit(N_SUM, 0, m[0], m[1], MAP_NONE, true);
            part[0] = emit(N_SUM, 0, plain(part[0]), m[2], MAP_NONE, true);
        }
        r = val(part[0], 0, c.hi);
        if (is_zero(part[0])) r.hi = 0;
        r.err = c.err;
        r.why = x.why | y.why | c.why;
        if ((x.o.v != V_ZERO && x.err) || (y.o.v != V_ZERO && y.err)) { r.err = kErrMax; r.why |= kWhyCompare; }
        return regular(alpha, r, zero_val(), zero_val(), d, false, 0, 0, clamp);
    }
    Op channel_one(Op o) { return o.v == V_ZERO ? channel(o, 0) : o; }

    // ---- inputs ----
    // A texture or vertex color through its swap table. Free: the identity, alpha in all three, and for alpha
    // operations alpha or blue. Anything else is dot products with unit vectors, then a masked sum.
    Val view(Op src, int swz, bool alpha) {
        if (src.v == V_ZERO) return val(src, is_one(src) ? 255 : 0, is_one(src) ? 255 : 0);
        if (alpha) {
            const int c = swz >> 6 & 3;
            src.ch = c == 3;
            if (c != 3) src = channel(src, c);
            return val(src, 0, 255);
        }
        int own = 0, from[4] = {0, 0, 0, 0}, i, c, n = 0;
        for (i = 0; i < 3; i++) {
            c = swz >> (2 * i) & 3;
            if (c == i) own |= 1 << i;
            else from[c] |= 1 << i;
        }
        if (own == 7) return val(src, 0, 255);
        for (c = 0; c < 3; c++)   // a broadcast reads its own channel through the dot product too
            if (from[c] && (own >> c & 1) && (from[c] | 1 << c) == 7) { from[c] = 7; own = 0; }
        Term t[4];
        if (own) {
            Op m = {V_CONST, M_UID, 0, 0, mkref(kRefMask, own)};
            t[n++] = product(src, m);
        }
        for (c = 0; c < 4; c++) {
            if (!from[c]) continue;
            Op o = src;
            if (c == 3) o.ch = 1;
            else {
                Op unit = {V_CONST, M_UID, 0, 0, mkref(kRefMask, 1 << c)};
                o = emit(N_DOT, 0, product(src, unit), kNoTerm);
            }
            if (from[c] == 7) return val(o, 0, 255);
            Op m = {V_CONST, M_UID, 0, 0, mkref(kRefMask, from[c])};
            t[n++] = product(o, m);
        }
        if (n == 3) {
            t[0] = plain(emit(N_SUM, 0, t[0], t[1], MAP_NONE, true));
            t[1] = t[2];
        }
        return val(emit(N_SUM, 0, t[0], t[1], MAP_NONE, true), 0, 255);
    }
    Val konst(int sel) {
        if (sel == 0) return val(kOne, 255, 255);
        if (sel < 8 || (sel >= 0x10 && sel < 0x20)) {
            Op o = {V_CONST, M_UID, 1, 0, mkref(kRefKonstOne, sel)};
            return val(o, 0, 255);
        }
        if (sel >= 0x0C && sel < 0x10) {
            Op o = {V_CONST, M_UID, 0, 0, mkref(kRefKonstRgb, sel)};
            return val(o, 0, 255);
        }
        return zero_val();
    }
    Val initial(int r, bool alpha) {
        const int cls = s.reg[r] >> (alpha ? 2 : 0) & 3;
        Op o = {V_CONST, M_UID, (uint8_t)alpha, 0, 0};
        o.ref = alpha ? mkref(kRefRegOne, r | cls << 2 | 3 << 4) : mkref(kRefRegRgb, r | cls << 2);
        if (cls == kRegNegative) { o.map = M_SNEG; return val(o, -255, 0); }
        if (cls != kRegUnsigned) {
            o.map = M_EXPN;
            Val v = val(o, -255, 255);
            v.err = 4;
            return v;
        }
        return val(o, 0, 255);
    }
    Op texture(const Stage& st) {
        if (st.tex == kNoTex) return kOne;
        const bool bent = st.flags & kStageIndirect && st.bend;
        const TexKey key = {st.tex, bent ? st.ind : (uint8_t)kNoTex, bent ? st.bend : (uint8_t)0};
        int i;
        for (i = 0; i < ntex; i++)
            if (!memcmp(&texkey[i], &key, sizeof key)) break;
        if (i == ntex) texkey[ntex++] = key;
        Op o = {(uint8_t)(V_TEX + i), M_UID, 0, 0, 0};
        return o;
    }
    static Op raster(const Stage& st) {
        Op o = {(uint8_t)(st.ras == 5 ? V_RAS1 : V_RAS0), M_UID, 0, 0, 0};
        return st.ras == 4 || st.ras == 5 ? o : kZero;
    }
    Val in_alpha(const Stage& st, int arg, const Val* A) {
        switch (arg) {
            case 0: case 1: case 2: case 3: return A[arg];
            case 4: return view(texture(st), st.tex_swz, true);
            case 5: return view(raster(st), st.ras_swz, true);
            case 6: return st.kasel >= 0x0C && st.kasel < 0x10 ? zero_val() : konst(st.kasel);
            default: return zero_val();
        }
    }
    Val in_color(const Stage& st, int arg, const Val* C, const Val* A) {
        Val v;
        switch (arg) {
            case 0: case 2: case 4: case 6: return C[arg >> 1];
            case 1: case 3: case 5: case 7: v = A[arg >> 1]; break;
            case 8: return view(texture(st), st.tex_swz, false);
            case 9: v = view(texture(st), st.tex_swz, true); break;
            case 10: return view(raster(st), st.ras_swz, false);
            case 11: v = view(raster(st), st.ras_swz, true); break;
            case 12: return val(kOne, 255, 255);
            case 13: v = val(kHalf, 128, 128); v.err = 4; return v;   // 127.5: a tie
            case 14: return konst(st.kcsel);
            default: return zero_val();
        }
        if (v.o.v != V_ZERO && !v.o.ch) {   // lives in a blue channel: move it to an alpha
            const uint8_t rn = v.o.rn;
            v.o = emit(N_SUM, 1, plain(v.o), kNoTerm, MAP_NONE, v.lo >= 0 && !rn);
        }
        return v;
    }

    void run(const Job& job) {
        Val C[4], A[4], mul = val(kOne, 255, 255), root = zero_val(), x;
        const int n = s.nstages;
        int i, k;

        nnodes = ntex = 0;
        fail = FAIL_NONE;
        last_sel = -1;
        root_rgb = root_a = kZero;
        adds = scales = false;
        why = 0;
        err = 0;
        for (i = 0; i < 4; i++) { C[i] = initial(i, false); A[i] = initial(i, true); }

        for (i = 0; i < n && !fail; i++) {
            const Stage& st = s.st[i];
            const int slot = ch.slot[i];
            const int cop = st.op & 15, aop = st.op >> 4;
            const int cd = st.c_out >> 5 & 3, ad = st.a_out >> 5 & 3;
            Val c[4], a[4], rc, ra;

            if (i == job.hi && job.mode != MODE_SHARE) root = C[ch.reg[i]];
            for (k = 0; k < 4; k++) {
                c[k] = in_color(st, (k < 2 ? st.c_ab : st.c_cd) >> (k & 1 ? 4 : 0) & 15, C, A);
                a[k] = in_alpha(st, (k < 2 ? st.a_ab : st.a_cd) >> (k & 1 ? 4 : 0) & 7, A);
            }
            const Val cmp_c[2] = {c[0], c[1]};
            if (job.lo && i == job.lo) {
                if (c[slot].lo < 0) { fail = FAIL_SHAPE; return; }   // the frame buffer has no sign
                c[slot] = zero_val();
            }
            if (job.mode == MODE_SHARE && i >= job.hi && slot != kNoSlot)
                for (k = 0; k < 4; k++)
                    if (k != 2 && k != slot) c[k] = zero_val();
            if (job.mode != MODE_FULL && job.mode != MODE_SHARE && i >= job.lo && i < job.hi && slot < 2)
                multiply(&mul, c[2], slot == 0, job.mode == MODE_TAIL_SCALAR);

            if (cop >= 8) rc = compare(0, cop, cmp_c, a, c[2], c[3], st.c_out >> 4 & 1);
            else rc = regular(0, c[0], c[1], c[2], c[3], cop, st.c_out & 3, st.c_out >> 2 & 3, st.c_out >> 4 & 1);
            if (aop >= 8) ra = compare(1, aop, cmp_c, a, a[2], a[3], st.a_out >> 4 & 1);
            else ra = regular(1, a[0], a[1], a[2], a[3], aop, st.a_out & 3, st.a_out >> 2 & 3, st.a_out >> 4 & 1);
            if (job.wrap && i == n - 1 && ra.why & kWhyRange && ra.hi >= 255 && a[3].lo >= 0) ra = wrapped(a, st.a_out & 3);
            C[cd] = rc;
            A[ad] = ra;
        }
        if (fail) return;
        // what reaches the screen is the last stage's output, whichever register it went to
        if (job.hi >= n || job.mode == MODE_SHARE) root = C[s.st[n - 1].c_out >> 5 & 3];
        scales = !is_one(mul.o);
        adds = !is_zero(root);
        x = root;
        if (job.mode == MODE_TAIL_MUL) x = mul;
        if (job.want_rgb) {
            why |= root.why;
            note(x);
            root_rgb = output(0, x);
        }
        if (job.mode == MODE_TAIL_SCALAR && scales) {
            if (job.keep_alpha) { fail = FAIL_SHAPE; return; }
            note(mul);
            root_a = output(1, mul);
        } else if (job.want_alpha) {
            x = A[s.st[n - 1].a_out >> 5 & 3];
            const int before = err;
            err = 0;
            note(x);
            if (job.window) x = val(through(*job.window, as_u8(x).o), 0, 255);
            root_a = output(1, x);
            if (before > err) err = before;
        }
    }
    void note(Val x) {
        x = as_u8(x);
        why |= x.why;
        err += x.err;
    }
    void multiply(Val* m, Val c, bool inv, bool scalar) {
        c = as_u8(c);
        if (scalar && c.o.v != V_ZERO && !c.o.ch) { fail = FAIL_SHAPE; return; }
        if (inv && !invert(&c.o)) { fail = FAIL_SHAPE; return; }
        if (is_one(c.o)) return;
        c.lo = 0;
        c.hi = 255;
        if (!is_one(m->o)) {
            c.o = emit(N_SUM, scalar, product(m->o, c.o), kNoTerm, MAP_NONE, true);
            c.err = (uint16_t)(c.err + m->err + 4);
            c.why |= m->why;
        }
        *m = c;
    }
    // the final combiner reads plain and inverted registers only
    Op output(int alpha, Val x) {
        Op o = as_u8(x).o;
        if (o.map == M_SID) o.map = M_UID;
        if (o.map > M_UINV) o = emit(N_SUM, alpha, plain(o), kNoTerm);
        return o;
    }

    // ---- from nodes to combiner words ----
    static bool final_ok(Op o) { return o.map <= M_UINV; }
    static bool is_lerp(const Node& n, Op* w, Op* x, Op* y) {   // x*w + y*(1-w)
        for (int i = 0; i < 4; i++) {
            const Term &t = n.t[0], &u = n.t[1];
            Op p = i & 1 ? t.b : t.a, q = i & 2 ? u.b : u.a, np = p;
            if (p.v == V_ZERO || !invert(&np) || !same(np, q)) continue;
            Op po = i & 1 ? t.a : t.b, qo = i & 2 ? u.a : u.b;
            if (!final_ok(po) || !final_ok(qo)) continue;
            *w = p;
            *x = po;
            *y = qo;
            return true;
        }
        return false;
    }
    // The last sum moves into the final combiner: A*B + (1-A)*C + D, where D may be a product of its own.
    bool fold(Op f[7]) {
        if (root_rgb.v < V_NODE || root_rgb.map != M_UID) return false;
        const Node& n = node[root_rgb.v - V_NODE];
        if (n.kind != N_SUM || n.alpha || n.map != MAP_NONE) return false;
        Term rest = kNoTerm;
        Op g[6] = {kZero, kZero, kZero, kZero, kZero, kZero};
        bool got = is_lerp(n, &g[0], &g[1], &g[2]);
        for (int i = 0; i < 2 && !got; i++) {
            const Op o = n.t[i].a;
            if (!is_one(n.t[i].b) || o.v < V_NODE || o.map != M_UID) continue;
            const Node& l = node[o.v - V_NODE];
            if (l.kind != N_SUM || l.alpha || l.map != MAP_NONE || !l.in_unit_range) continue;
            got = is_lerp(l, &g[0], &g[1], &g[2]);
            rest = n.t[1 - i];
        }
        if (!got) {
            if (!final_ok(n.t[0].a) || !final_ok(n.t[0].b)) return false;
            g[0] = n.t[0].b;
            g[1] = n.t[0].a;
            rest = n.t[1];
        }
        if (!final_ok(rest.a) || !final_ok(rest.b)) return false;
        if (is_one(rest.b)) g[3] = rest.a;
        else if (!is_zero(rest.a)) {
            g[3].v = 0xFF;   // the product of E and F
            g[4] = rest.a;
            g[5] = rest.b;
        }
        uint16_t slots[4] = {0, 0, 0, 0};
        if (!take(slots, root_a, true)) return false;
        for (int i = 0; i < 6; i++)
            if (g[i].v != 0xFF && !take(slots, g[i], false)) return false;
        memcpy(f, g, sizeof g);
        return true;
    }

    // A constant's place among C0.rgb, C0.a, C1.rgb, C1.a; -1: both taken. A single number can also sit in an
    // rgb half for color operations.
    static int find(uint16_t slots[4], Op o, bool alpha_op, bool take_free) {
        const int half = ref_is_alpha(o.ref) ? 1 : 0;
        for (int pass = 0; pass <= (take_free ? 1 : 0); pass++) {
            for (int k = 0; k < 2; k++) {
                uint16_t& x = slots[half + 2 * k];
                if (x == o.ref || (pass && !x)) { x = o.ref; return half + 2 * k; }
            }
            if (half && !alpha_op && (o.ref >> 8) == kRefKonstOne) {
                const uint16_t wide = mkref(kRefKonstRgb, o.ref & 0xFF);
                for (int k = 0; k < 2; k++) {
                    uint16_t& x = slots[2 * k];
                    if (x == wide || (pass && !x)) { x = wide; return 2 * k; }
                }
            }
        }
        return -1;
    }
    static bool take(uint16_t slots[4], Op o, bool alpha_op) {
        return o.v != V_CONST || find(slots, o, alpha_op, true) >= 0;
    }

    void mark(Op o) { if (o.v >= V_NODE && o.v != 0xFF) node[o.v - V_NODE].live = 1; }
    static int nterms(const Node& n) { return n.kind == N_MUX || !is_zero(n.t[1].a) ? 2 : 1; }

    uint32_t encode(Op o, uint16_t slots[4], bool alpha_op, const uint8_t unit[]) const {
        uint32_t src = S_ZERO, chn = o.ch;
        if (o.v == V_CONST) {
            const int at = find(slots, o, alpha_op, false);
            src = (uint32_t)(S_C0 + (at >> 1));
            chn = at & 1;
        } else if (o.v == V_RAS0 || o.v == V_RAS1) src = (uint32_t)(S_V0 + o.v - V_RAS0);
        else if (o.v >= V_NODE) src = node[o.v - V_NODE].phys;
        else if (o.v >= V_TEX) src = (uint32_t)(S_T0 + unit[o.v - V_TEX]);
        return src | chn << 4 | (uint32_t)o.map << 5;
    }

    // Gives the textures of a pass their units. Offsets have to be read before what they bend, so they come first; two dot
    // products only work in units 1 and 2 with their vectors in 0 (units 2 and 3 could do it as well: nothing needs that).
    bool place(const uint8_t* used, int n, uint8_t unit[]) {
        int at = 0, dot = -1;
        const auto put = [&](uint8_t tex, uint8_t mode, uint8_t from, uint8_t bend) {
            p.unit[at] = tex, p.mode[at] = mode, p.from[at] = from, p.bend[at] = bend;
            return at++;
        };
        for (int i = 0; i < n; i++)
            if (texkey[used[i]].bend & kBendDot) {
                if (dot >= 0) return false;
                dot = i;
            }
        if (dot >= 0) {
            const TexKey& k = texkey[used[dot]];
            put(k.ind, kUnitPlain, 0, kBendDot);
            put(kNoTex, kUnitDot, 0, k.bend);
            unit[used[dot]] = (uint8_t)put(k.tex, kUnitDotEnd, 0, k.bend);
        }
        const int offsets = at;
        for (int i = 0; i < n; i++) {
            const TexKey& k = texkey[used[i]];
            if (!k.bend || i == dot) continue;
            int j = offsets;
            while (j < at && p.unit[j] != k.ind) j++;
            if (j < at) continue;
            if (at == kMaxUnits) return false;
            put(k.ind, kUnitPlain, 0, 0);
        }
        const int end = at;
        for (int i = 0; i < n; i++) {
            const TexKey& k = texkey[used[i]];
            if (i == dot) continue;
            if (at == kMaxUnits) return false;
            int from = 0;
            if (k.bend)
                for (from = offsets; from < end && p.unit[from] != k.ind; from++) {}
            unit[used[i]] = (uint8_t)put(k.tex, k.bend ? kUnitBent : kUnitPlain, (uint8_t)from, k.bend);
        }
        return true;
    }

    bool finish() {
        Op f[7] = {kZero, kZero, root_rgb, kZero, kZero, kZero, root_a};
        uint8_t unit[kMaxStages];
        uint8_t color_units[kMaxCombiners], alpha_units[kMaxCombiners];
        uint8_t color_map[kMaxCombiners], alpha_map[kMaxCombiners];
        int i, k, j, nunits = 0, nst = 0;

        if (fail) return false;
        memset(&p, 0, sizeof p);
        if (!(s.flags & kFog)) fold(f);
        take(p.fref, root_a, true);   // first: it has fewer places to go
        for (i = 0; i < 6; i++) if (f[i].v != 0xFF) take(p.fref, f[i], false);

        for (i = 0; i < nnodes; i++) node[i].live = 0;
        for (i = 0; i < 7; i++) mark(f[i]);
        for (i = nnodes - 1; i >= 0; i--) {
            Node& n = node[i];
            if (!n.live) continue;
            for (k = 0; k < 2; k++) { mark(n.t[k].a); mark(n.t[k].b); }
            if (n.kind == N_MUX) node[n.sel].live = 1;
        }

        // textures still read get the units
        uint8_t used[kMaxStages];
        memset(unit, 0xFF, sizeof unit);
        memset(p.unit, kNoTex, sizeof p.unit);
        for (i = -7; i < nnodes; i++) {
            if (i >= 0 && !node[i].live) continue;
            for (k = 0; k < (i < 0 ? 1 : 4); k++) {
                const Op o = i < 0 ? f[i + 7] : k & 1 ? node[i].t[k >> 1].b : node[i].t[k >> 1].a;
                if (o.v == V_RAS0 || o.v == V_RAS1) p.ras_used |= (uint8_t)(1 << (o.v - V_RAS0));
                if (o.v < V_TEX || o.v >= V_NODE || unit[o.v - V_TEX] != 0xFF) continue;
                unit[o.v - V_TEX] = 0;
                used[nunits++] = (uint8_t)(o.v - V_TEX);
            }
        }
        if (!place(used, nunits, unit)) { fail = kErrTextures; return false; }

        // each node goes into the first stage after its inputs that has room for it and its constants
        memset(color_units, 0, sizeof color_units);
        memset(alpha_units, 0, sizeof alpha_units);
        memset(color_map, 0, sizeof color_map);
        memset(alpha_map, 0, sizeof alpha_map);
        int sel_free = 0;   // from this stage on R0.a can take the next selector
        for (i = 0; i < nnodes; i++) {
            Node& n = node[i];
            if (!n.live) continue;
            uint8_t* used = n.alpha ? alpha_units : color_units;
            uint8_t* maps = n.alpha ? alpha_map : color_map;
            const int need = nterms(n);
            int st = n.kind == N_SEL ? sel_free : 0;
            for (k = 0; k < 4; k++) {
                const Op o = k & 1 ? n.t[k >> 1].b : n.t[k >> 1].a;
                if (o.v >= V_NODE && node[o.v - V_NODE].stage >= st) st = node[o.v - V_NODE].stage + 1;
            }
            if (n.kind == N_MUX && node[n.sel].stage >= st) st = node[n.sel].stage + 1;
            for (; st < kMaxCombiners; st++) {
                uint16_t slots[4];
                bool ok = used[st] + need <= 2 && (!used[st] || maps[st] == n.map);
                memcpy(slots, p.cref[st], sizeof slots);
                for (k = 0; k < 2 && ok; k++)
                    ok = take(slots, n.t[k].a, n.alpha) && take(slots, n.t[k].b, n.alpha);
                if (!ok) continue;
                memcpy(p.cref[st], slots, sizeof slots);
                break;
            }
            if (st == kMaxCombiners) { fail = kErrStages; return false; }
            n.unit = used[st];
            used[st] = (uint8_t)(used[st] + need);
            maps[st] = n.map;
            n.stage = (uint8_t)st;
            if (n.kind == N_MUX && st > sel_free) sel_free = st;
            if (st + 1 > nst) nst = st + 1;
        }
        if (!nst) nst = 1;

        // registers: a texture's or color's own is free after its last reader
        int8_t input_last[8][2];   // T0-3, V0-1, R0-1; rgb, alpha
        memset(input_last, -1, sizeof input_last);
        for (i = 0; i < nnodes; i++) node[i].last = 0;
        for (i = -7; i < nnodes; i++) {
            if (i >= 0 && !node[i].live) continue;
            const int at = i < 0 ? nst : node[i].stage;
            for (k = 0; k < (i < 0 ? 1 : 4); k++) {
                const Op o = i < 0 ? f[i + 7] : k & 1 ? node[i].t[k >> 1].b : node[i].t[k >> 1].a;
                if (o.v == 0xFF) continue;
                if (o.v >= V_NODE) {
                    if (node[o.v - V_NODE].last < at) node[o.v - V_NODE].last = (uint8_t)at;
                } else if (o.v >= V_RAS0) {
                    int8_t& l = input_last[o.v >= V_TEX ? unit[o.v - V_TEX] : 4 + o.v - V_RAS0][o.ch];
                    if (l < at) l = (int8_t)at;
                }
            }
            if (i >= 0 && node[i].kind == N_MUX && node[node[i].sel].last < at) node[node[i].sel].last = (uint8_t)at;
        }
        for (int round = 0; round < 2; round++) {   // selectors first: only R0.a will do
            for (i = 0; i < nnodes; i++) {
                Node& n = node[i];
                if (!n.live || (n.kind == N_SEL) != (round == 0)) continue;
                static const uint8_t order[8] = {S_R0 + 1, S_T0 + 3, S_T0 + 2, S_T0 + 1, S_T0, S_V0 + 1, S_V0, S_R0};
                for (k = round ? 0 : 7; k < 8; k++) {
                    const int r = order[k], idx = r >= S_R0 ? r - S_R0 + 6 : r >= S_T0 ? r - S_T0 : r - S_V0 + 4;
                    if (input_last[idx][n.alpha] > n.stage) continue;
                    for (j = 0; j < nnodes; j++) {
                        const Node& m = node[j];
                        if (!m.live || j == i || m.alpha != n.alpha || (round && j > i && m.kind != N_SEL)) continue;
                        if (!round && (m.kind != N_SEL || j > i)) continue;
                        if (m.phys != r) continue;
                        if (m.stage == n.stage || (m.last > n.stage && n.last > m.stage)) break;
                    }
                    if (j == nnodes) break;
                }
                if (k == 8) { fail = kErrRegisters; return false; }
                n.phys = order[k];
            }
        }

        for (i = 0; i < nnodes; i++) {
            const Node& n = node[i];
            if (!n.live) continue;
            uint32_t* icw = n.alpha ? p.alpha_icw : p.color_icw;
            uint32_t* ocw = n.alpha ? p.alpha_ocw : p.color_ocw;
            const int two = nterms(n) == 2;
            for (k = 0; k <= two; k++) {
                const int at = n.unit + k;
                icw[n.stage] |= (encode(n.t[k].a, p.cref[n.stage], n.alpha, unit) << 8 |
                                 encode(n.t[k].b, p.cref[n.stage], n.alpha, unit)) << (at ? 0 : 16);
            }
            ocw[n.stage] |= (uint32_t)n.phys << (two ? 8 : n.unit ? 0 : 4) | (uint32_t)n.map << 15;
            if (n.kind == N_MUX) ocw[n.stage] |= kOcwMux;
            if (n.kind == N_DOT) ocw[n.stage] |= n.unit ? kOcwCdDot : kOcwAbDot;
        }
        uint32_t w[7];
        for (i = 0; i < 7; i++) w[i] = f[i].v == 0xFF ? (uint32_t)S_EF : encode(f[i], p.fref, i == 6, unit);
        p.cw0 = w[0] << 24 | w[1] << 16 | w[2] << 8 | w[3];
        p.cw1 = w[4] << 24 | w[5] << 16 | w[6] << 8 | 0x80;
        p.control = (uint32_t)nst | kControl;
        p.ncombiners = (uint8_t)nst;
        return true;
    }

    bool build(const Job& job) {
        run(job);
        return finish();
    }
};

// ---- splitting ----

int color_arg(const Stage& st, int k) { return (k < 2 ? st.c_ab : st.c_cd) >> (k & 1 ? 4 : 0) & 15; }
bool reads_rgb(const Stage& st, int reg, int except) {
    for (int k = 0; k < 4; k++)
        if (k != except && color_arg(st, k) == 2 * reg) return true;
    return false;
}

// Follows the final color back through the stages for as long as each only adds to it or scales it down.
void find_chain(const State& s, Chain* ch) {
    memset(ch, 0, sizeof *ch);
    memset(ch->slot, kNoSlot, sizeof ch->slot);
    int reg = s.st[s.nstages - 1].c_out >> 5 & 3;
    for (int i = s.nstages - 1; i > 0; i--) {
        const Stage& st = s.st[i];
        if ((st.c_out >> 5 & 3) != reg) {
            if (reads_rgb(st, reg, -1)) return;
            continue;
        }
        if ((st.op & 15) || (st.c_out & 15)) return;
        static const uint8_t order[3] = {3, 0, 1};
        int k, slot = kNoSlot, from = 0;
        for (k = 0; k < 3 && slot == kNoSlot; k++) {
            const int arg = color_arg(st, order[k]);
            if (arg > 6 || (arg & 1)) continue;
            from = arg >> 1;
            bool ok = !reads_rgb(st, from, order[k]) && !(order[k] != 3 && st.op >> 4 >= 8 && st.op >> 4 < 14);
            bool written = false;
            for (int j = 0; j < i; j++) written |= (s.st[j].c_out >> 5 & 3) == from;
            if (from != reg)   // the old value must not be needed again
                for (int j = i + 1; j < s.nstages && ok; j++) {
                    ok = !reads_rgb(s.st[j], from, -1);
                    if ((s.st[j].c_out >> 5 & 3) == from) break;
                }
            if (ok && written) slot = order[k];
        }
        if (slot == kNoSlot) return;
        const bool lerps = color_arg(st, 0) != 15 || color_arg(st, 1) != 15;
        ch->slot[i] = (uint8_t)slot;
        ch->reg[i] = (uint8_t)from;
        ch->sat[i] = slot == 3 ? lerps : color_arg(st, 3) != 15;
        reg = from;
    }
}

bool compare_gx(int func, int a, int b);
bool passes_gx(const State& s, int a) {
    const bool x = compare_gx(s.acomp & 15, a, s.aref0), y = compare_gx(s.acomp >> 4, a, s.aref1);
    return s.alogic == 0 ? x && y : s.alogic == 1 ? x || y : s.alogic == 2 ? x != y : x == y;
}
bool alpha_window(const State& s, Window* w) {
    int turns = 0, at[2] = {0, 0};
    for (int a = 1; a < 256; a++) {
        if (passes_gx(s, a) == passes_gx(s, a - 1)) continue;
        if (turns == 2) return false;
        at[turns++] = a;
    }
    if (turns != 2) return false;
    w->inside = !passes_gx(s, 0);
    w->lo = (uint8_t)(w->inside ? at[0] : at[0] - 1);
    w->hi = (uint8_t)(w->inside ? at[1] - 1 : at[1]);
    return true;
}

struct Compiler {
    const State& s;
    Program& out;
    Chain ch;
    uint8_t afunc, aref;
    bool want_rgb, want_alpha, tested, zlocked;
    int n, err;
    uint8_t why;
    int count;             // passes made so far, filled from the last backwards
    int first_fail;
    bool loose = false;

    Compiler(const State& st, Program* o) : s(st), out(*o) {}

    bool build(const Job& job, Pass* p, int* fail, int* e, uint8_t* w, bool* adds, bool* scales) {
        Builder b(s, ch, *p);
        b.loose = loose;
        const bool ok = b.build(job);
        if (fail) *fail = b.fail;
        if (ok) {
            *e = b.err;
            *w = b.why;
            if (adds) *adds = b.adds;
            if (scales) *scales = b.scales;
        }
        return ok;
    }
    // Sets what is outside the combiners. later: depth is settled, or left alone, by the first pass.
    void dress(Pass* p, bool later, bool test, int blend, int fac, int fog, bool rgb, bool alpha) {
        p->afunc = test ? afunc : 7;
        p->aref = test ? aref : 0;
        p->blend = (uint8_t)blend;
        p->blend_fac = (uint8_t)fac;
        p->fog = (uint8_t)fog;
        p->zfunc = later && zlocked ? 2 : s.zfunc;
        p->flags = (uint8_t)(s.flags & (kZTest | (later ? 0 : kZWrite)));
        if (rgb) p->flags |= s.flags & kColorWrite;
        if (alpha) p->flags |= s.flags & kAlphaWrite;
    }
    void keep(int e, uint8_t w) { err += e; why |= w; }

    // Room for one more pass in front of those already made.
    Pass* front() { return count < kMaxPasses ? &out.pass[kMaxPasses - 1 - count] : nullptr; }

    // What goes wrong when a sum past 1 inside stages lo..hi is only clamped by the frame buffer.
    // each_blends: every pass scales its share before that.
    uint8_t saturation(int lo, int hi, bool each_blends) const {
        uint8_t w = 0;
        for (int i = lo; i < hi; i++) {
            if (ch.slot[i] == kNoSlot || !ch.sat[i]) continue;
            if (!(s.st[i].c_out >> 4 & 1)) w |= kWhyRange;
            if (each_blends || (s.flags & kFog)) w |= kWhySplitClamp;   // (fog comes after the clamp)
            for (int j = i + 1; j < hi; j++)
                if (ch.slot[j] < 2) w |= kWhySplitClamp;
        }
        return w;
    }

    // Opaque: the frame buffer carries the running color from pass to pass.
    // careful: no cut where a clamp would be lost.
    int split_opaque(bool prepass, bool careful) {
        const bool keep_alpha = tested && !zlocked;
        int hi = n, e;
        uint8_t w;
        bool adds, scales;
        count = err = 0;
        why = 0;
        for (;;) {
            Pass* p = front();
            if (!p) return kSplitPasses;
            const Job whole = {MODE_FULL, 0, (uint8_t)hi, true, want_alpha && !prepass, false};
            if (build(whole, p, nullptr, &e, &w, nullptr, nullptr)) {
                dress(p, prepass, tested && !prepass, kBlendNone, 0, kFogNormal, true, !prepass);
                count++;
                keep(e, w);
                break;
            }
            int lo, found = 0;
            for (lo = 1; lo < hi && !found; lo++) {
                if (ch.slot[lo] == kNoSlot || (careful && saturation(lo, hi, false))) continue;
                Job j = {MODE_TAIL_SCALAR, (uint8_t)lo, (uint8_t)hi, true, keep_alpha, keep_alpha};
                if (build(j, p, nullptr, &e, &w, &adds, &scales)) {
                    dress(p, true, keep_alpha, kBlendBlend, scales ? 1 | 4 << 4 : 1 | 1 << 4,
                          scales ? kFogScaled : kFogBlack, true, false);
                    keep(e + (scales ? 4 : 0), w);
                    found = 1;
                    break;
                }
                j.mode = MODE_TAIL_MUL;
                if (build(j, p, nullptr, &e, &w, &adds, &scales) && !adds) {
                    dress(p, true, keep_alpha, kBlendBlend, 0 | 2 << 4, kFogWhite, true, false);
                    keep(e + 4, w);
                    found = 1;
                    break;
                }
            }
            for (int l = 1; l < hi && !found; l++) {   // multiply, then add
                if (ch.slot[l] == kNoSlot || (careful && saturation(l, hi, false))) continue;
                if (count + 2 > kMaxPasses) break;
                Job j = {MODE_TAIL_ADD, (uint8_t)l, (uint8_t)hi, true, keep_alpha, false};
                int e2;
                uint8_t w2;
                if (!build(j, p, nullptr, &e, &w, nullptr, nullptr)) continue;
                j.mode = MODE_TAIL_MUL;
                if (!build(j, p - 1, nullptr, &e2, &w2, nullptr, nullptr)) continue;
                dress(p, true, keep_alpha, kBlendBlend, 1 | 1 << 4, kFogBlack, true, false);
                dress(p - 1, true, keep_alpha, kBlendBlend, 0 | 2 << 4, kFogWhite, true, false);
                keep(e + e2 + 4, w | w2);
                count++;
                found = 1;
                lo = l;
            }
            if (!found) return kSplitNonlinear;
            count++;
            why |= saturation(lo, hi, false);
            hi = lo;
        }
        if (prepass) {   // alpha test and depth first, color after
            Pass* p = front();
            if (!p) return kSplitPasses;
            const Job j = {MODE_FULL, 0, (uint8_t)n, false, true, false};
            if (!build(j, p, nullptr, &e, &w, nullptr, nullptr)) return kSplitNonlinear;
            dress(p, false, tested, kBlendNone, 0, kFogNormal, false, true);
            count++;
            keep(e, w);
        }
        return kSplitOk;
    }

    // Blended: the final color is a sum of shares, and each pass blends its own.
    int split_blended() {
        const int src = s.blend_fac & 15, dst = s.blend_fac >> 4;
        if (s.blend == kBlendBlend) {
            if ((src > 1 && src != 4 && src != 5) || dst == 2 || dst == 3 || dst > 5) return kSplitBlend;
        } else if (s.blend != kBlendSubtract) {
            return kSplitBlend;
        }
        int hi = n, e;
        uint8_t w;
        for (;;) {
            Pass* p = front();
            if (!p) return kSplitPasses;
            int lo = 0;
            for (; lo < hi; lo++) {
                if (lo && ch.slot[lo] == kNoSlot) continue;
                const Job j = {MODE_SHARE, (uint8_t)lo, (uint8_t)hi, true, want_alpha, true};
                if (build(j, p, nullptr, &e, &w, nullptr, nullptr)) break;
            }
            if (lo == hi) return kSplitNonlinear;
            dress(p, lo > 0, tested, s.blend, lo ? src | 1 << 4 : s.blend_fac, lo ? kFogBlack : kFogNormal, true, !lo);
            if (s.blend == kBlendSubtract) p->blend_fac = 0;
            count++;
            keep(e + 4, w);
            hi = lo;
            if (!lo) break;
        }
        for (int i = 1; i < n; i++)
            if (ch.slot[i] != kNoSlot) { why |= saturation(i, n, true); break; }
        return kSplitOk;
    }

    void fallback() {
        State f;
        memset(&f, 0, sizeof f);
        f.nstages = 1;
        f.flags = s.flags;
        Stage& st = f.st[0];
        for (int i = 0; i < (s.nstages > kMaxStages ? kMaxStages : s.nstages); i++)
            if (i == 0 || (st.tex == kNoTex && s.st[i].tex != kNoTex)) st = s.st[i];
        if (!s.nstages) { st.tex = kNoTex; st.ras = 4; }
        const bool lit = st.ras == 4 || st.ras == 5;
        st.c_ab = 15 | 8 << 4;             // texture (or white) times the vertex color
        st.c_cd = (lit ? 10 : 12) | 15 << 4;
        st.a_ab = 7 | 4 << 4;
        st.a_cd = (lit ? 5 : 6) | 7 << 4;
        st.kasel = 0;
        st.op = 0;
        st.c_out = st.a_out = 1 << 4;
        st.tex_swz = st.ras_swz = kSwapId;
        Chain none;
        memset(&none, 0, sizeof none);
        memset(none.slot, kNoSlot, sizeof none.slot);
        Builder b(f, none, out.pass[0]);
        const Job j = {MODE_FULL, 0, 1, true, true, false};
        b.build(j);
        dress(&out.pass[0], false, tested, s.blend, s.blend_fac, kFogNormal, true, true);
        out.npasses = 1;
        out.status = kFallback;
        out.max_error = 255;
    }

    void go() {
        int e = 0, fail = 0;
        uint8_t w = 0;
        n = s.nstages;
        err = 0;
        why = 0;
        count = 0;
        bool exact_test = alpha_test(s.acomp, s.alogic, s.aref0, s.aref1, &afunc, &aref);
        tested = afunc != 7;
        const int src = s.blend_fac & 15, dst = s.blend_fac >> 4;
        const bool opaque = s.blend == kBlendNone || (s.blend == kBlendBlend && src == 1 && dst == 0);
        want_rgb = s.flags & kColorWrite;
        want_alpha = tested || (s.flags & kAlphaWrite) ||
                     (s.blend == kBlendBlend && (src == 4 || src == 5 || dst == 4 || dst == 5));
        zlocked = (s.flags & kZTest) && (s.flags & kZWrite);
        if (!n || n > kMaxStages) {
            out.error = kErrBadState;
            fallback();
            return;
        }
        find_chain(s, &ch);
        Job whole = {MODE_FULL, 0, (uint8_t)n, want_rgb, want_alpha, false};
        // Three things that can cost stages. Without them some colors or alpha tests go wrong, but more passes would be worse
        const Stage& last = s.st[n - 1];
        const bool wraps = tested && last.op >> 4 == 0 && !(last.a_out & 0x1E);
        Window window;
        bool built = false;
        for (int with = 7; with >= 0 && !built; with--) {
            loose = !(with & 4);
            if ((with & 1 && (exact_test || !alpha_window(s, &window))) || (with & 2 && !wraps)) continue;
            whole.window = with & 1 ? &window : nullptr;
            whole.wrap = with & 2;
            whole.want_alpha = want_alpha || with & 1;
            built = build(whole, &out.pass[0], &fail, &e, &w, nullptr, nullptr);
        }
        if (built) {
            if (whole.window) exact_test = tested = true, afunc = 5, aref = window.out();
            dress(&out.pass[0], false, tested, s.blend, s.blend_fac, kFogNormal, true, true);
            out.npasses = 1;
            keep(e, w);
        } else {
            int r = kSplitNonlinear;
            for (int k = 0; k < 2 && r; k++) {
                loose = k;
                if (want_rgb && !opaque) r = split_blended();
                for (int i = 0; i < 4 && r && want_rgb && opaque; i++) {
                    const bool prepass = i >> 1;
                    if (!prepass || (want_alpha && zlocked)) r = split_opaque(prepass, !(i & 1));
                }
            }
            if (r) {
                out.error = (uint8_t)fail;
                out.split_error = (uint8_t)r;
                why = 0;
                fallback();
                flag_ignored(exact_test);
                return;
            }
            memmove(&out.pass[0], &out.pass[kMaxPasses - count], (size_t)count * sizeof(Pass));
            memset(&out.pass[count], 0, (size_t)(kMaxPasses - count) * sizeof(Pass));
            out.npasses = (uint8_t)count;
            out.overlap = !(opaque && zlocked);
            if (s.flags & kFog)
                for (int i = 0; i < count; i++)
                    if (out.pass[i].fog == kFogWhite) why |= kWhyFogSplit;
        }
        err >>= 2;
        out.max_error = (uint8_t)(err > 255 ? 255 : err);
        if (err > 2) why |= kWhyPrecision;
        flag_ignored(exact_test);
        out.status = out.why ? kApprox : kExact;
    }
    void flag_ignored(bool exact_test) {
        if (!exact_test) why |= kWhyAlphaTest;
        for (int i = 0; i < n && i < kMaxStages; i++)
            if ((s.st[i].flags & kStageIndirect && !s.st[i].bend) || s.st[i].ras == 7 || s.st[i].ras == 8) why |= kWhyIndirect;
        out.why = why;
    }
};

bool compare_gx(int func, int a, int b) {
    switch (func) {
        case 0: return false;
        case 1: return a < b;
        case 2: return a == b;
        case 3: return a <= b;
        case 4: return a > b;
        case 5: return a != b;
        case 6: return a >= b;
        default: return true;
    }
}

}  // namespace

void compile(const State& s, Program* out) {
    memset(out, 0, sizeof *out);
    Compiler c(s, out);
    c.go();
}

bool alpha_test(uint8_t acomp, uint8_t alogic, uint8_t ref0, uint8_t ref1, uint8_t* func, uint8_t* ref) {
    int count = 0, first = -1, last = 0, hole = 0;
    for (int a = 0; a < 256; a++) {   // the tests as a set of alphas, so odd pairs need no special cases
        const bool x = compare_gx(acomp & 15, a, ref0), y = compare_gx(acomp >> 4, a, ref1);
        const bool pass = alogic == 0 ? x && y : alogic == 1 ? x || y : alogic == 2 ? x != y : x == y;
        if (pass) {
            if (first < 0) first = a;
            last = a;
            count++;
        } else {
            hole = a;
        }
    }
    const bool solid = count && last - first + 1 == count;
    *ref = 0;
    if (!count) *func = 0;
    else if (count == 256) *func = 7;
    else if (solid && first == 0) { *func = 3; *ref = (uint8_t)last; }
    else if (solid && last == 255) { *func = 6; *ref = (uint8_t)first; }
    else if (count == 1) { *func = 2; *ref = (uint8_t)first; }
    else if (count == 255) { *func = 5; *ref = (uint8_t)hole; }
    else {   // a band or worse: keep the lower edge
        *func = first ? 6 : 7;
        *ref = (uint8_t)(first ? first : 0);
        return false;
    }
    return true;
}

void fog_words(const Pass& p, uint32_t* cw0, uint32_t* cw1) {
    // FOG.a * color + (1 - FOG.a) * fog, where a pass that adds to the frame buffer adds only the fog its
    // share still needs: none, or what the multiply takes away from the fog already there.
    const uint32_t color = p.cw0 >> 8 & 0xFF, g = p.cw1 >> 8 & 0xFF, inv = M_UINV << 5;
    uint32_t c = S_FOG, ef = p.cw1 >> 16;
    if (p.fog == kFogBlack) c = S_ZERO;
    if (p.fog == kFogWhite) c = S_ZERO | inv;
    if (p.fog == kFogScaled) { c = S_EF; ef = S_FOG << 8 | (g ^ inv); }
    *cw0 = (uint32_t)(S_FOG | 1 << 4) << 24 | color << 16 | c << 8;
    *cw1 = ef << 16 | (p.cw1 & 0xFFFF);
}

void load_const(uint16_t ref, const int16_t reg[4][4], const uint8_t konst[4][4], uint8_t out[4]) {
    static const uint8_t eighths[8] = {255, 223, 191, 159, 128, 96, 64, 32};
    const int kind = ref >> 8, par = ref & 0xFF;
    const int from = ref_is_alpha(ref) ? 3 : 0, to = ref_is_alpha(ref) ? 4 : 3;
    for (int i = from; i < to; i++) {
        int v = 0;
        if (kind == kRefRegRgb || kind == kRefRegOne) {
            v = reg[par & 3][kind == kRefRegOne ? par >> 4 & 3 : i];
            const int cls = par >> 2 & 3;
            if (cls == kRegUnsigned) v &= 255;
            if (cls == kRegNegative) v = -v;
            else if (cls == kRegMixed) v = (v < -255 ? 1 : v + 256) >> 1;
            v = v < 0 ? 0 : v > 255 ? 255 : v;
        } else if (kind == kRefKonstRgb || kind == kRefKonstOne) {
            if (par < 8) v = eighths[par];
            else if (par >= 0x10) v = konst[par & 3][par >> 2 & 3];
            else if (par >= 0x0C) v = konst[par & 3][i & 3];
        } else if (kind == kRefLiteral) {
            v = par;
        } else if (kind == kRefMask) {
            v = par >> i & 1 ? 255 : 0;
        }
        out[i] = (uint8_t)v;
    }
}

void canonicalize(State* s) {
    if (s->nstages > kMaxStages) return;
    uint8_t func, ref;
    if (alpha_test(s->acomp, s->alogic, s->aref0, s->aref1, &func, &ref)) {
        s->acomp = (uint8_t)(func | 7 << 4);
        s->alogic = 0;
        s->aref0 = ref;
        s->aref1 = 0;
    }
    if (s->blend == kBlendBlend && s->blend_fac == 1) s->blend = kBlendNone;
    if (s->blend != kBlendBlend) s->blend_fac = 0;
    if (s->blend != kBlendLogic) s->logic = 0;
    if (!(s->flags & kZTest)) {
        s->flags &= (uint8_t)~kZWrite;
        s->zfunc = 0;
    }
    bool reg_rgb[4] = {}, reg_a[4] = {};   // read as d
    for (int i = 0; i < s->nstages; i++) {
        Stage& st = s->st[i];
        bool tex = false, texa = false, ras = false, rasa = false, kc = false, ka = false;
        for (int k = 0; k < 4; k++) {
            const int c = color_arg(st, k), a = (k < 2 ? st.a_ab : st.a_cd) >> (k & 1 ? 4 : 0) & 7;
            if (k == 3 && c < 8) (c & 1 ? reg_a : reg_rgb)[c >> 1] = true;
            if (k == 3 && a < 4) reg_a[a] = true;
            tex |= c == 8;
            texa |= c == 9 || a == 4;
            ras |= c == 10;
            rasa |= c == 11 || a == 5;
            kc |= c == 14;
            ka |= a == 6;
        }
        if (!tex && !texa) { st.tex = kNoTex; st.flags &= (uint8_t)~kStageIndirect; }
        if (!ras && !rasa) st.ras = 6;
        if (st.ras != 4 && st.ras != 5 && st.ras != 7 && st.ras != 8) st.ras = 6;
        if (st.tex == kNoTex) tex = texa = false, st.flags &= (uint8_t)~kStageIndirect;
        if (st.ras == 6) ras = rasa = false;
        if (!tex) st.tex_swz = (uint8_t)((st.tex_swz & 0xC0) | (kSwapId & 0x3F));
        if (!texa) st.tex_swz = (uint8_t)((st.tex_swz & 0x3F) | (kSwapId & 0xC0));
        if (!ras) st.ras_swz = (uint8_t)((st.ras_swz & 0xC0) | (kSwapId & 0x3F));
        if (!rasa) st.ras_swz = (uint8_t)((st.ras_swz & 0x3F) | (kSwapId & 0xC0));
        if (!kc) st.kcsel = 0;
        if (!ka) st.kasel = 0;
        if ((st.op & 15) >= 8) st.c_out &= 0x70;   // compares have no bias or scale
        if (st.op >> 4 >= 8) st.a_out &= 0x70;
        st.a_ab &= 0x77;
        st.a_cd &= 0x77;
        if (!(st.flags & kStageIndirect)) st.ind = st.bend = 0;
        if (!st.bend) st.ind = 0;
    }
    for (int r = 0; r < 4; r++) {
        if (!reg_rgb[r]) s->reg[r] &= 0x0C;
        if (!reg_a[r]) s->reg[r] &= 0x03;
    }
    s->pad[0] = s->pad[1] = 0;
    memset(&s->st[s->nstages], 0, (size_t)(kMaxStages - s->nstages) * sizeof(Stage));
}

uint32_t hash(const State& s) {   // FNV-1a over words; the size is a multiple of 16
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&s);
    uint32_t h = 2166136261u;
    for (size_t n = state_size(s); n; n -= 4, b += 4) {
        uint32_t w;
        memcpy(&w, b, 4);
        h = (h ^ w) * 16777619u;
    }
    return h ^ h >> 15;
}

bool equal(const State& a, const State& b) {
    return a.nstages == b.nstages && !memcmp(&a, &b, state_size(a));
}

}  // namespace tev
}  // namespace gxb

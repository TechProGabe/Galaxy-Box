/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The other side of nv2a::Gpu for the tests: a push buffer that wraps, a GPU that reads it at its own pace, and a
 * decoder that checks every header, method and value before anything acts on them.
 *
 * What it can't show: timing, caches, and anything the console does differently from what the registers' names say. */
#ifndef GXB_TESTS_NV2A_CHIP_H
#define GXB_TESTS_NV2A_CHIP_H

#include <math.h>

#include <algorithm>

#include "../gx/recorder.h"
#include "nv2a/nv2a.h"

namespace chip {
using namespace gxb;
using rec::fail;

/* ---- the list of methods ---- */

enum Kind { ANY, ZERO, BOOL, FLOAT, EIGHT, ENUM, MASK, BITS };
struct Method {
    struct Field { uint32_t mask; std::vector<uint32_t> values; };
    uint32_t at, words, stride;
    Kind kind;
    uint32_t mask;
    const char* name;
    std::vector<uint32_t> values;
    std::vector<Field> fields;
};
struct Methods {
    std::vector<Method> list;
    std::vector<const Method*> by_offset = std::vector<const Method*>(0x2000 / 4);
    Methods() {
#define M(at, words, stride, kind, mask, name) list.push_back(Method{at, words, stride, kind, mask, #name, {}, {}});
#define F(mask) list.back().fields.push_back({mask, {}});
#define V(value) (list.back().fields.empty() ? list.back().values : list.back().fields.back().values).push_back(value);
#include "methods.inc"
#undef M
#undef F
#undef V
        for (const Method& m : list)
            for (uint32_t i = 0; i < m.words; i++) {
                const Method*& to = by_offset[(m.at + i * m.stride) / 4];
                if (to) fail("two methods at one offset", m.at);
                to = &m;
            }
    }
    /* NULL when the value is right */
    static const char* wrong(const Method& m, uint32_t v) {
        const auto among = [](const std::vector<uint32_t>& list, uint32_t x) { return std::find(list.begin(), list.end(), x) != list.end(); };
        float f;
        memcpy(&f, &v, 4);
        switch (m.kind) {
        case ANY: return nullptr;
        case ZERO: return v ? "must be 0" : nullptr;
        case BOOL: return v > 1 ? "must be 0 or 1" : nullptr;
        case FLOAT: return std::isfinite(f) ? nullptr : "not a finite float";
        case EIGHT: return f >= -8 && f < 8 ? nullptr : "not from -8 up to 8";
        case ENUM: return among(m.values, v) ? nullptr : "not one of its values";
        case MASK: return v & ~m.mask ? "bits outside its fields" : nullptr;
        case BITS:
            if (v & ~m.mask) return "bits outside its fields";
            for (const auto& x : m.fields)
                if (!x.values.empty() && !among(x.values, (v & x.mask) / (x.mask & (0u - x.mask)))) return "a field without such a value";
            if (m.at == 0x0208 && (v & 0xF00) == 0x200) {
                /* 09090223 stopped a console. Direct3D (RXDK-Libs): as many bits for depth as for color, also where there is no depth, and only
                 * colors of 16 and 32 bits, G8B8 not */
                if ((v & 15) > 8) return "a color that a swizzled surface can't have";
                if ((v & 0xF0) != ((v & 15) < 4 ? 0x10u : 0x20u)) return "a swizzled surface with other bits for depth than for color";
            }
        }
        return nullptr;
    }
};
inline const Methods& methods() {
    static const Methods m;
    return m;
}

/* ---- the chip ---- */

enum : uint32_t { PUSH_GPU = 0x01000000, COLOR_A = 0x03C00000 - 640 * 480 * 8, COLOR_B = COLOR_A + 640 * 480 * 4, DEPTH = 0x03C00000,
                  COPIES = 0x02800000, TEST_MEMORY = 0x02A00000, SEGMENT = 32 * 1024 / 4 };

struct Chip {
    rec::Machine m;                          /* the layer's registers, constants, programs and vertex fetch */
    std::vector<uint32_t> push;
    uint64_t put = 0, kicked = 0, get = 0;   /* words since the start; the place is the rest by the size */
    bool open = false;
    uint32_t opened_for = 0;
    uint64_t segment = 0;                    /* where Direct3D's kick segment ends */
    uint32_t segments = 0;
    uint32_t cpu_fence = 1, gpu_fence = 1;
    uint64_t ns = 1000000, stall_until = 0;
    bool counting = false;                   /* ZPASS_PIXEL_COUNT_ENABLE. picture.h adds what passes */
    uint32_t counted = 0;
    std::map<uint32_t, uint32_t> reports;    /* place in the memory for reports: the count. Not there: not written yet */
    double speed = 200;                      /* words the GPU does in a microsecond */
    double credit = 0;
    bool stopped = false;                    /* hung */
    bool eager = false;                      /* draws at once what it may, as when it has nothing else to do */
    uint32_t back = COLOR_A;
    uint32_t relaxed = 0;                    /* looks at a fence that wasn't passed yet */
    uint32_t swaps = 0, flips = 0, wraps = 0, fences = 0, syncs = 0;
    uint64_t words_run = 0;
    uint32_t called = 0;                     /* where the next word is while a call runs; 0: in the push buffer */
    uint64_t words_called = 0;               /* of words_run */

    uint32_t own[0x2000 / 4] = {};           /* methods that aren't the layer's: surfaces, CONTROL0, depth range */
    std::map<uint32_t, uint32_t> again;      /* state words sent though the GPU had them */
    uint32_t rows = 0, rows_again = 0;       /* vertex constants */
    bool same = false;
    bool check_twice = true;
    bool in_draw = false;
    float current[16][4] = {};               /* immediate vertices */
    std::vector<std::vector<float>> immediate;
    std::function<void(Chip&)> on_immediate;
    std::vector<std::string> log;
    std::function<void(const char*)> on_log;
    std::map<uint32_t, uint32_t> registers;

    explicit Chip(uint32_t push_words = 256 * 1024 / 4, uint32_t ring = 256 * 1024) : push(push_words, 0) {
        rec::driver(m, ring);
        /* as CreateDevice leaves it */
        own[0x200 / 4] = 640 << 16, own[0x204 / 4] = 480 << 16, own[0x208 / 4] = 0x128, own[0x20C / 4] = 2560 | 2560 << 16;
        own[0x210 / 4] = back, own[0x214 / 4] = DEPTH;
    }

    /* ---- decoding ---- */
    uint32_t reg(uint32_t at) const { return own[at / 4]; }
    static bool mine(uint32_t at) {
        return (at < 0x0260 && at != 0x0110) || at == 0x0290 || at == 0x0394 || at == 0x0398 || at == 0x1D70 || (at >= 0x17C8 && at <= 0x17D0) ||
               (at >= 0x1A00 && at < 0x1B00);
    }
    /* what the layer keeps a shadow of (draw.cpp) */
    static bool shadowed(uint32_t at) {
        return (at >= 0x0260 && at <= 0x03BC && !mine(at)) || at == 0x043C || (at >= 0x09C0 && at <= 0x09C8) || (at >= 0x0A60 && at <= 0x0ADC) ||
               (at >= 0x1720 && at <= 0x179C) || (at >= 0x17BC && at <= 0x17C0) || (at >= 0x1B00 && at <= 0x1BFC) || (at >= 0x1E20 && at <= 0x1E7C) ||
               (at >= 0x1E94 && at <= 0x1E98);
    }
    void method(uint32_t at, uint32_t v) {
        const Method* const d = methods().by_offset[at / 4];
        if (!d) fail("a method that isn't in methods.inc", at, v);
        if (const char* what = Methods::wrong(*d, v)) {
            printf("%s (%04x) = %08x: %s\n", d->name, at, v, what);
            fail("a value the method doesn't have");
        }
        if (shadowed(at) && check_twice && m.nv.set[at / 4] && m.nv.reg[at / 4] == v) again[at]++;
        if (at >= 0x0B80 && at < 0x0C00 && m.nv.cload < 192) {
            const uint32_t row = m.nv.cload, k = m.nv.cword;
            same = (k ? same : m.nv.cset[row]) && !memcmp(&m.nv.c[row][k], &v, 4);
            if (k == 3) rows++, rows_again += same;
        }
        if (at == 0x17FC) {
            in_draw = v != 0;
            if (v) immediate.clear();
        }
        if (!mine(at)) {
            if (!v && at == 0x17FC && !immediate.empty()) {      /* the driver's own quad, not the game's */
                const auto keep = std::move(m.on_draw);
                m.on_draw = nullptr;
                m.method(at, v);
                m.on_draw = keep;
                if (on_immediate) on_immediate(*this);
                return;
            }
            return m.method(at, v);
        }
        if (at >= 0x1A00 && at < 0x1B00) {
            if (!in_draw) fail("a vertex outside a draw", at);
            const uint32_t slot = (at - 0x1A00) / 16, k = at >> 2 & 3;
            memcpy(&current[slot][k], &v, 4);
            if (slot == 0 && k == 3) immediate.emplace_back(&current[0][0], &current[0][0] + 64);
            return;
        }
        if (in_draw) fail("state inside a draw", at);
        own[at / 4] = v;
        if (at == 0x1D70) gpu_fence = v;
        if (at == 0x17C8) counted = 0;
        if (at == 0x17CC) counting = v;
        if (at == 0x17D0) reports[v & 0xFFFFFF] = counted;
        if (at == 0x0130) flips++, stall_until = (ns / 16666667 + 1) * 16666667;     /* the next vertical blank */
    }
    /* gen::Game knows what to expect only after a draw's last vertex and sets m.hold until then: the GPU gets as far as the
     * words from before, so that a wait inside the draw doesn't show the checker a draw it hasn't heard of */
    uint64_t held_at = 0;
    bool holding = false;
    uint64_t limit() {
        if (m.hold && !holding) held_at = put;
        holding = m.hold;
        return holding ? std::min(kicked, held_at) : kicked;
    }
    /* one header and its words. False: nothing to do */
    bool step() {
        if (stopped || (get >= limit() && !called) || ns < stall_until) return false;
        if (called) {
            const uint32_t head = *(const uint32_t*)m.fetch(called, 4);
            uint32_t n = 0;
            if (head == 0x00020000u) {       /* RETURN */
                called = 0;
            } else {
                n = head >> 18 & 0x7FF;
                if ((head & ~(0x40000000u | 0x7FFu << 18 | 0x1FFCu)) || !n) fail("not a method header, in words that were called", head, (long)called);
                const uint32_t* const w = (const uint32_t*)m.fetch(called + 4, n * 4);
                for (uint32_t i = 0, to = head & 0x1FFC; i < n; i++, to += head >> 30 ? 0 : 4) method(to, w[i]);
                called += (n + 1) * 4;
            }
            words_run += n + 1, words_called += n + 1;
            credit -= n + 1;
            return true;
        }
        const size_t at = get % push.size();
        const uint32_t head = push[at];
        if ((head & 3) == 2) {               /* CALL */
            called = head & ~3u;
            get++, words_run++;
            credit -= 1;
            return true;
        }
        if (head == 0x20000000u) {           /* JUMP to the start */
            get += push.size() - at, wraps++;
            return true;
        }
        const uint32_t n = head >> 18 & 0x7FF;
        uint32_t to = head & 0x1FFC;
        if ((head & ~(0x40000000u | 0x7FFu << 18 | 0x1FFCu)) || !n) fail("not a method header", head, (long)at);
        if (at + n + 1 > push.size() || get + n + 1 > kicked) fail("a method's words go on past what was pushed", head);
        for (uint32_t i = 0; i < n; i++, to += head >> 30 ? 0 : 4) method(to, push[at + 1 + i]);
        get += n + 1, words_run += n + 1;
        credit -= n + 1;
        return true;
    }
    void pass(uint64_t time) {
        while (time) {                       /* in short pieces, so that a stall ends when it should */
            const uint64_t t = std::min<uint64_t>(time, 2000);
            ns += t, time -= t;
            credit = std::min(credit + speed * (double)t / 1000, speed * 2 + 4096);
            while (credit > 0 && step()) {}
        }
    }
    void finish() {
        kicked = put;
        while (get < kicked || called) {
            if (stopped) fail("the GPU hangs");
            if (ns < stall_until) ns = stall_until;
            credit = 0;
            step();
        }
    }

    /* ---- nv2a::Gpu ---- */
    uint32_t* begin(uint32_t words) {
        limit();
        if (open) fail("the push buffer is open already");
        const uint64_t size = push.size(), at = put % size;
        const uint64_t skip = at + words + 1 > size ? size - at : 0;
        bool told = false;
        while (put + skip + words + 1 - get > size) {
            kicked = put;
            if (!told) nv2a::wait_began(nv2a::WAIT_PUSH), told = true;
            if (stopped) fail("waiting for a GPU that hangs");
            if (holding && get >= held_at) fail("one draw fills the push buffer");
            pass(1000);
        }
        if (skip) push[at] = 0x20000000u, put += skip;
        /* Direct3D's MakeRequestedSpace: a fence before what no longer fits into the segment, whatever was written before it */
        if (put + words + 1 > segment) {
            segment = put + std::max<uint32_t>(words + 1, SEGMENT) + 2;
            segments++;
            cpu_fence += 2;
            put2(0x1D70, cpu_fence);
            kicked = put;
            return begin(words);
        }
        open = true, opened_for = words;
        pass(100 + m.rng() % 400);
        return &push[put % size];
    }
    void end(uint32_t* p) {
        if (!open) fail("the push buffer isn't open");
        uint32_t* const at = &push[put % push.size()];
        if (p < at || p > at + opened_for) fail("more written than there was room for");
        rec::whole_draws(at, p);
        put += (uint64_t)(p - at);
        open = false;
        if (put - kicked > 4096 && !eager) kicked = put;     /* the library's EndPush doesn't, but it wouldn't be wrong */
    }
    void put2(uint32_t to, uint32_t v) {
        uint32_t* const p = begin(2);
        p[0] = 1u << 18 | to, p[1] = v;
        end(p + 2);
    }
    /* as Direct3D's */
    void count_begin() { put2(0x17C8, 1), put2(0x17CC, 1); }
    void count_end(uint32_t place) {
        reports.erase(place * 16);
        put2(0x17CC, 0), put2(0x17D0, 1u << 24 | place * 16);
        kicked = put;
        if (eager) finish();
    }
    uint32_t fence() {
        cpu_fence += 2, fences++;
        put2(0x1D70, cpu_fence);
        kicked = put;
        if (holding) held_at = put;          /* ring_get()'s, before any word of the draw */
        return cpu_fence;
    }
    void swap() {
        back = back == COLOR_A ? COLOR_B : COLOR_A;
        put2(0x0110, 0), put2(0x0100, 0x12345), put2(0x012C, 0), put2(0x0100, 0), put2(0x0130, 0), put2(0x0210, back);
        kicked = put;
        swaps++;
    }
    uint32_t mmio(uint32_t offset) {
        if (offset == 0x3240) return PUSH_GPU + (uint32_t)(put % push.size()) * 4;
        if (offset == 0x3244 && called) return called;
        if (offset == 0x3244 || (offset == 0x324C && called)) return PUSH_GPU + (uint32_t)(get % push.size()) * 4 + (called ? 1 : 0);
        const auto it = registers.find(offset);
        return it == registers.end() ? 0 : it->second;
    }
};

inline Chip* chip;

inline nv2a::Config config(Chip& c, uint8_t* copies = nullptr, uint32_t copies_bytes = 0) {
    chip = &c;
    nv2a::Config f = {};
    f.gpu.begin = [](uint32_t n) { return chip->begin(n); };
    f.gpu.end = [](uint32_t* p) { chip->end(p); };
    f.gpu.kick = [] { chip->kicked = chip->put; };
    f.gpu.fence = [] { return chip->fence(); };
    f.gpu.pending = [](uint32_t n) { return (int32_t)(chip->gpu_fence - n) < 0; };
    f.gpu.swap = [] { chip->swap(); };
    f.gpu.surfaces = [](nv2a::Surfaces* s) { *s = {chip->back, DEPTH, 2560, 2560, 0x0128, 640, 480}; };
    f.gpu.now = [] { chip->pass(1000); return chip->ns; };
    f.gpu.relax = [] {
        if (chip->holding && chip->get >= chip->held_at) fail("a draw waits for itself");
        chip->relaxed++;
        chip->pass(5000);
    };
    f.gpu.sync = [] { chip->syncs++; };
    f.gpu.reg = [](uint32_t at) { return chip->mmio(at); };
    f.gpu.push = c.push.data(), f.gpu.push_gpu = PUSH_GPU, f.gpu.push_bytes = (uint32_t)c.push.size() * 4;
    f.gpu.change = [](uint32_t gpu, uint32_t n, void (*g)(uint8_t*, uint32_t, unsigned), unsigned how) { g(const_cast<uint8_t*>(chip->m.fetch(gpu, n)), n, how); };
    f.gpu.count_begin = [] { chip->count_begin(); };
    f.gpu.count_end = [](unsigned place) { chip->count_end(place); };
    f.gpu.counted = [](unsigned place, uint32_t* n) {
        const auto it = chip->reports.find(place * 16);
        return it != chip->reports.end() && (*n = it->second, true);
    };
    f.ring = c.m.ring.data(), f.ring_gpu = rec::RING_GPU, f.ring_bytes = (uint32_t)c.m.ring.size();
    f.copies = copies, f.copies_gpu = COPIES, f.copies_bytes = copies_bytes;
    if (copies) c.m.regions.push_back({COPIES, copies, copies_bytes});
    f.log = [](const char* line) {
        chip->log.push_back(line);
        if (getenv("GX_LOG")) printf("%s\n", line);
        if (chip->on_log) chip->on_log(line);
    };
    return f;
}

} /* namespace chip */
#endif

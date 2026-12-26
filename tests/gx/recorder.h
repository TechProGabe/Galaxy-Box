/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A driver for the GX layer that runs its push buffer on a small model of the NV2A: registers, vertex constants,
 * instruction memory and vertex fetch. The model lags behind the CPU by a random amount, as the GPU does, and reads
 * the ring only when it gets there, so vertices overwritten too early are caught. */
#ifndef GXB_TESTS_GX_RECORDER_H
#define GXB_TESTS_GX_RECORDER_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <deque>
#include <functional>
#include <array>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "sdk/gx/backend.h"

namespace rec {
using namespace gxb::gx;

inline void fail(const char* what, long a = 0, long b = 0) {
    printf("FAILED: %s (%ld, %ld)\n", what, a, b);
    fflush(stdout);
    abort();
}
#define CHECK(c) ((c) ? (void)0 : rec::fail(#c, __LINE__))

struct DrawCall { uint32_t prim; std::vector<uint32_t> index; };

struct Nv {
    uint32_t reg[0x2000 / 4];
    bool set[0x2000 / 4];
    float c[192][4];
    bool cset[192];
    uint32_t insn[136][4];
    unsigned cload, iload, start, cword, iword;
    uint32_t at(unsigned m) const {
        if (!set[m / 4]) fail("register was never sent", m);
        return reg[m / 4];
    }
};

enum { RING_GPU = 0x02000000 };
struct Region { uint32_t gpu; const uint8_t* cpu; uint32_t size; };

struct Machine {
    Nv nv;
    std::deque<std::vector<uint32_t>> queue;      /* pushed chunks, not run yet */
    uint32_t pushed_chunks = 0, run_chunks = 0;
    uint32_t room_[kMaxRoom + 8];
    bool room_open = false;
    std::vector<uint8_t> ring;
    std::vector<Region> regions;
    std::mt19937 rng{1};
    bool lag = true;
    bool hold = false;                            /* run only what has to be waited for */
    bool begun = false;
    DrawCall call;
    std::function<void(const Nv&, const DrawCall&)> on_draw;
    std::function<void(const Nv&)> on_clear;
    std::function<const GxbTexture*(const TexQuery&)> on_texture;
    std::vector<Copy> copies;
    std::map<std::string, int> logs;
    std::function<bool(uint16_t, uint16_t, uint32_t*, uint32_t*)> on_peek;
    uint32_t words = 0, draws = 0, kicks = 0, waits = 0;

    const uint8_t* fetch(uint32_t gpu, uint32_t n) const {
        for (const Region& r : regions)
            if (gpu >= r.gpu && gpu + n <= r.gpu + r.size) return r.cpu + (gpu - r.gpu);
        fail("the GPU reads outside its memory", gpu, n);
        return nullptr;
    }

    /* The GPU keeps the lines of memory that it fetched vertices from, and fetches ahead, so that what the CPU writes there later isn't
     * seen until BREAK_VERTEX_BUFFER_CACHE. How large and how many they are on the console isn't known: here none ever goes. */
    enum { LINE = 64, AHEAD = 1 };
    bool caches = false;
    uint32_t stale = 0;                           /* vertices drawn from a line that has changed since */
    std::map<uint32_t, std::array<uint8_t, LINE>> lines;
    uint8_t vertex_[LINE];
    const uint8_t* vertex(uint32_t gpu, uint32_t n) {
        const uint8_t* const now = fetch(gpu, n);
        if (!caches) return now;
        for (uint32_t at = gpu / LINE; at <= (gpu + n - 1) / LINE + AHEAD; at++) {
            if (lines.count(at)) continue;
            for (const Region& r : regions)
                if (at * LINE >= r.gpu && at * LINE + LINE <= r.gpu + r.size) memcpy(lines[at].data(), r.cpu + (at * LINE - r.gpu), LINE);
        }
        for (uint32_t i = 0; i < n; i++) {
            const auto it = lines.find((gpu + i) / LINE);
            vertex_[i] = it == lines.end() ? now[i] : it->second[(gpu + i) % LINE];
        }
        stale += memcmp(vertex_, now, n) != 0;
        return vertex_;
    }

    void method(uint32_t m, uint32_t v) {
        words++;
        if (m == 0x1710) lines.clear();
        if (m >= 0x0B00 && m < 0x0B80) {
            if (nv.iload >= 136) fail("instruction past the end", nv.iload);
            if (((m >> 2) & 3) != nv.iword) fail("instruction words out of order", m);
            nv.insn[nv.iload][nv.iword] = v;
            if (++nv.iword == 4) nv.iword = 0, nv.iload++;
            return;
        }
        if (m >= 0x0B80 && m < 0x0C00) {
            if (nv.cload >= 192) fail("constant past the end", nv.cload);
            if (((m >> 2) & 3) != nv.cword) fail("constant words out of order", m);
            memcpy(&nv.c[nv.cload][nv.cword], &v, 4);
            nv.cset[nv.cload] = true;
            if (++nv.cword == 4) nv.cword = 0, nv.cload++;
            return;
        }
        if (begun && m != 0x17FC && m != 0x1800 && m != 0x1808 && m != 0x1810) fail("state inside a draw", m);
        switch (m) {
        case 0x1E9C: nv.iload = v, nv.iword = 0; return;
        case 0x1EA4: nv.cload = v, nv.cword = 0; return;
        case 0x1EA0: nv.start = v; return;
        case 0x17FC:
            if (v) {
                if (begun) fail("begin inside a draw");
                begun = true;
                call = DrawCall{v, {}};
            } else {
                if (!begun) fail("end without begin");
                begun = false;
                draws++;
                if (on_draw) on_draw(nv, call);
            }
            return;
        case 0x1800: call.index.push_back(v & 0xFFFF), call.index.push_back(v >> 16); return;
        case 0x1808: call.index.push_back(v); return;
        case 0x1810:
            for (uint32_t i = 0; i <= v >> 24; i++) call.index.push_back((v & 0xFFFFFF) + i);
            return;
        case 0x1D94:
            nv.reg[m / 4] = v, nv.set[m / 4] = true;
            if (on_clear) on_clear(nv);
            return;
        }
        static const struct { uint32_t a, b; } ok[] = {
            {0x0110, 0x0110}, {0x0260, 0x03BC}, {0x043C, 0x043C}, {0x09C0, 0x09C8}, {0x0A60, 0x0ADC}, {0x1710, 0x1710},
            {0x1720, 0x179C}, {0x17BC, 0x17C0}, {0x1B00, 0x1BFC}, {0x1D78, 0x1D78}, {0x1D8C, 0x1D9C}, {0x1E20, 0x1E7C},
            {0x1E94, 0x1E98}};
        for (const auto& r : ok)
            if (m >= r.a && m <= r.b) {
                nv.reg[m / 4] = v, nv.set[m / 4] = true;
                return;
            }
        fail("a method the layer has no business with", m, v);
    }

    void run_chunk() {
        const std::vector<uint32_t> q = std::move(queue.front());
        queue.pop_front();
        for (size_t i = 0; i < q.size();) {
            const uint32_t head = q[i++], n = head >> 18 & 0x7FF;
            uint32_t m = head & 0x1FFC;
            if ((head & ~(0x40000000u | 0x7FFu << 18 | 0x1FFCu)) || !n) fail("not a method header", head);
            if (i + n > q.size()) fail("a run crosses two chunks", head);
            for (uint32_t k = 0; k < n; k++, m += head >> 30 ? 0 : 4) method(m, q[i++]);
        }
        run_chunks++;
    }
    void run_to(uint32_t chunk) { while (run_chunks < chunk) run_chunk(); }
    void finish() { run_to(pushed_chunks); }
    void forget() {                       /* somebody else used the GPU: garbage everywhere */
        finish();
        for (unsigned i = 0; i < 0x800; i++) nv.reg[i] = 0xDEADBEEF, nv.set[i] = false;
        for (auto& r : nv.c) r[0] = r[1] = r[2] = r[3] = 12345.0f;
        memset(nv.cset, 0, sizeof nv.cset);
        memset(nv.insn, 0xEE, sizeof nv.insn);
        nv.start = 999;
    }
};
inline Machine* machine;

/* Direct3D may write a fence before the next chunk, and the GPU refuses one inside a draw */
inline void whole_draws(const uint32_t* w, const uint32_t* end) {
    bool inside = false;
    for (; w < end; w += 1 + (*w >> 18 & 0x7FF)) {
        if (*w & 3) fail("a jump or a call among the layer's words", *w);
        if ((*w & 0x1FFC) == 0x17FC) inside = w[1] != 0;
    }
    if (inside) fail("a chunk ends inside a draw");
}

inline uint32_t* d_room(uint32_t n) {
    if (machine->room_open) fail("room asked for twice");
    if (n > kMaxRoom) fail("too much room asked for", n);
    machine->room_open = true;
    memset(machine->room_, 0xAA, sizeof machine->room_);
    return machine->room_;
}
inline void d_pushed(uint32_t* end) {
    Machine& m = *machine;
    if (!m.room_open) fail("pushed without room");
    m.room_open = false;
    if (end < m.room_ || end > m.room_ + kMaxRoom) fail("more pushed than there was room for", end - m.room_);
    for (int i = 0; i < 8; i++) if (m.room_[kMaxRoom + i] != 0xAAAAAAAA) fail("written past the room");
    if (end > m.room_) m.queue.emplace_back(m.room_, end), m.pushed_chunks++;
    whole_draws(m.room_, end);
    if (m.hold) return;
    if (!m.lag) m.finish();
    else if (m.rng() % 8 == 0) m.run_to(m.run_chunks + m.rng() % (m.pushed_chunks - m.run_chunks + 1));
}
inline void d_kick() { machine->kicks++; }
inline uint32_t d_fence() {
    if (machine->room_open) fail("fence while the push buffer is open");
    return machine->pushed_chunks;
}
inline bool d_passed(uint32_t f) { return machine->run_chunks >= f; }
inline void d_wait(uint32_t f) { machine->waits++, machine->run_to(f); }
inline const GxbTexture* d_texture(const TexQuery& q) { return machine->on_texture ? machine->on_texture(q) : nullptr; }
inline void d_copy(const Copy& c) {
    if (machine->room_open) fail("copy while the push buffer is open");
    machine->copies.push_back(c);
}
inline bool d_peek(uint16_t x, uint16_t y, uint32_t* z, uint32_t* c) { return machine->on_peek && machine->on_peek(x, y, z, c); }
inline void d_log(const char* line) {
    const std::string s = line;
    machine->logs[s.substr(4, s.find(':', 4) - 4)]++;
    if (getenv("GX_LOG")) printf("%s\n", line);
}

inline Driver driver(Machine& m, uint32_t ring_size) {
    machine = &m;
    m.ring.assign(ring_size, 0xCD);
    m.regions.clear();
    m.regions.push_back(Region{RING_GPU, m.ring.data(), ring_size});
    memset(&m.nv, 0, sizeof m.nv);
    m.forget();
    Driver d = {};
    d.room = d_room, d.pushed = d_pushed, d.kick = d_kick;
    d.fence = d_fence, d.passed = d_passed, d.wait = d_wait;
    d.ring = m.ring.data(), d.ring_gpu = RING_GPU, d.ring_size = ring_size;
    d.texture = d_texture, d.copy = d_copy, d.peek = d_peek, d.log = d_log;
    return d;
}

} /* namespace rec */
#endif

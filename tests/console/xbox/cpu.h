// SPDX-License-Identifier: GPL-3.0-only
//
// The Xbox's CPU, as far as our program uses it: a plain interpreter for 32-bit x86 with x87 and SSE (card S06). For tests on a
// computer that can't run such code itself. It is slow and simple on purpose, about 100 million instructions a second.
//
// Doubles are rounded to 53 bits after every x87 operation, which is what the port sets the console to. Of MMX there is what the movies use.
// Not here: 64-bit x87 precision, exceptions but for a refused division, and anything that no code of ours has. An unknown instruction stops
// with its bytes.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <functional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "costs.h"

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s8 = int8_t;
using s16 = int16_t;
using s32 = int32_t;
using s64 = int64_t;

struct Fault : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string text(const char* format, ...) __attribute__((format(printf, 1, 2)));

enum { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI };

// An x87 register. A 64-bit integer that was loaded and is only stored again must come out unchanged, so it is kept beside.
struct Real {
    double d = 0;
    bool whole = false;
    s64 i = 0;
};
union Vector {
    float f[4];
    u32 u[4];
    u64 q[2];
};

// What isn't memory: the graphics chip's registers from 0xFD000000 and the I/O ports.
struct Io {
    virtual ~Io() = default;
    virtual u32 read(u32 at, int bytes) = 0;
    virtual void write(u32 at, u32 v, int bytes) = 0;
    virtual u32 port_in(u32 port, int bytes) = 0;
    virtual void port_out(u32 port, u32 v, int bytes) = 0;
    virtual u64 cycles() = 0;  // rdtsc: only Direct3D's library reads it, to tell how long a swap took
};

// Which lines of contiguous memory the processor wrote and hasn't written back. On a console the graphics chip reads old memory there. Here
// it doesn't, so somebody has to ask. Nothing is ever pushed out for lack of room: what this finds may go well on a console, by luck.
struct Cache {
    static constexpr u32 kLine = 32, kPage = 4096, kFrom = 0x80000000;
    std::vector<u32> writer;    // of each line: the instruction, 0 when all of it is in memory
    std::vector<bool> combined;  // of each page: it is write-combined or uncached
    std::vector<u32> written;
    bool forgets = false;       // wbinvd does nothing, to see that this finds something
    explicit Cache(u32 bytes) : writer(bytes / kLine), combined(bytes / kPage) {}
    void wrote(u32 at, u32 bytes, u32 who) {
        const u32 first = at - kFrom;
        if (first >= writer.size() * kLine || combined[first / kPage]) return;
        for (u32 line = first / kLine; line <= (first + bytes - 1) / kLine && line < writer.size(); ++line) {
            if (!writer[line]) written.push_back(line);
            writer[line] = who | !who;
        }
    }
    void write_back() {
        if (forgets) return;
        for (const u32 line : written) writer[line] = 0;
        written.clear();
    }
    void replaced(u32 at, u32 bytes) {  // by the disk or past the cache: such lines leave it
        if (at < kFrom) return;
        for (u32 line = (at - kFrom) / kLine; bytes && line <= (at - kFrom + bytes - 1) / kLine && line < writer.size(); ++line) writer[line] = 0;
    }
    u32 find(u32 physical, u32 bytes) const {  // who wrote the first such line of them, or 0
        for (u32 line = physical / kLine; bytes && line <= (physical + bytes - 1) / kLine && line < writer.size(); ++line) if (writer[line]) return writer[line];
        return 0;
    }
};

struct Cpu {
    static inline Cache* cache = nullptr;  // null: nobody asks
    static inline Costs* costs = nullptr;  // the same
    u8* memory = nullptr;  // address 0 of the console's 4 GB
    Io* io = nullptr;
    u32 r[8] = {};
    u32 ip = 0, fs = 0;
    bool cf = false, of = false, df = false, interrupts = true;
    u32 zr = 1, sr = 1, pr = 1;  // the zero flag is zr == 0, the sign flag bit 31 of sr, parity that of pr's low byte
    Real st[8];
    int top = 0;
    u16 fcw = 0x037F, fsw = 0;
    u32 mxcsr = 0x1F80, cr0 = 0x80010031;
    Vector x[8] = {};
    u64 mm[8] = {};
    bool mmx = false;  // since the last emms. The console keeps mm in the x87's registers, so nothing of that may run meanwhile

    static bool is_register_of_chip(u32 at) { return at >> 24 == 0xFD; }
    template <class T> T load(u32 at) const {
        T v;
        if (__builtin_expect(is_register_of_chip(at) && io != nullptr, 0)) {
            if constexpr (sizeof(T) <= 4) {
                const u32 whole = io->read(at, sizeof v);
                memcpy(&v, &whole, sizeof v);
                return v;
            }
        }
        memcpy(&v, memory + at, sizeof v);
        if (__builtin_expect(costs != nullptr, 0)) costs->touched(at, sizeof v, false);
        return v;
    }
    template <class T> void store(u32 at, T v) {
        if (__builtin_expect(is_register_of_chip(at) && io != nullptr, 0)) {
            if constexpr (sizeof(T) <= 4) {
                u32 whole = 0;
                memcpy(&whole, &v, sizeof v);
                return io->write(at, whole, sizeof v);
            }
        }
        memcpy(memory + at, &v, sizeof v);
        if (cache && at >= Cache::kFrom) cache->wrote(at, sizeof v, ip);
        if (__builtin_expect(costs != nullptr, 0) && !(cache && at >= Cache::kFrom && at - Cache::kFrom < cache->combined.size() * Cache::kPage && cache->combined[(at - Cache::kFrom) / Cache::kPage])) costs->touched(at, sizeof v, false);
    }

    void push(u32 v) { store<u32>(r[ESP] -= 4, v); }
    u32 pop() {
        u32 v = load<u32>(r[ESP]);
        r[ESP] += 4;
        return v;
    }

    bool zf() const { return zr == 0; }
    bool sf() const { return sr >> 31; }
    bool pf() const { return !(__builtin_popcount(pr & 0xFF) & 1); }
    u32 flags() const { return 2 | cf | pf() << 2 | zf() << 6 | sf() << 7 | interrupts << 9 | df << 10 | of << 11; }
    void set_flags(u32 v) {
        cf = v & 1;
        pr = v & 4 ? 0 : 1;
        zr = v & 0x40 ? 0 : 1;
        sr = v & 0x80 ? 0x80000000u : 0;
        interrupts = v & 0x200;
        df = v & 0x400;
        of = v & 0x800;
    }
    bool condition(int c) const {
        bool v;
        switch (c >> 1) {
            case 0: v = of; break;
            case 1: v = cf; break;
            case 2: v = zf(); break;
            case 3: v = cf || zf(); break;
            case 4: v = sf(); break;
            case 5: v = pf(); break;
            case 6: v = sf() != of; break;
            default: v = zf() || sf() != of; break;
        }
        return v != (c & 1);
    }

    // Told when the CPU refuses a division, with words for a person. Nothing has changed then, and `ip` is at the instruction, as when
    // the chip calls the kernel. None: a Fault.
    std::function<void(const std::string& what)> divide_error;

    // Runs one instruction.
    void step();

    // Where each function that runs was called: a second stack that the program can't damage. A function must return from the place
    // where its call put the address. If not, somebody in it left arguments on the stack or took too many: a callback with the
    // wrong calling convention. On a console that is a crash somewhere else.
    struct Frame {
        u32 place, back, function;  // the address on the stack, what it was, and who was called
        u32 pointer;                // whom this function called last through a pointer
    };
    std::vector<Frame> frames;
    static inline std::function<std::string(u32)> name = [](u32 at) { return text("%08x", at); };
    void called(u32 function, bool by_pointer = false) {
        while (!frames.empty() && frames.back().place <= r[ESP]) frames.pop_back();
        if (by_pointer && !frames.empty()) frames.back().pointer = function;
        frames.push_back({r[ESP], load<u32>(r[ESP]), function, 0});
    }
    void returned() {  // by the machine, from a function that it stood in for
        while (!frames.empty() && frames.back().place < r[ESP]) frames.pop_back();
    }

  private:
    void give_back();  // ret
    // Of the instruction being run.
    u32 ea = 0, segment = 0;
    int reg = 0, rm = 0;
    bool is_register = false, wide = true;  // wide: 32 bits, not 16

    template <class T> T fetch() {
        T v;
        memcpy(&v, memory + ip, sizeof v);
        ip += sizeof(T);
        return v;
    }
    void modrm() {
        const u8 b = fetch<u8>();
        reg = b >> 3 & 7;
        rm = b & 7;
        const int mod = b >> 6;
        is_register = mod == 3;
        if (is_register) return;
        u32 at;
        if (rm == 4) {
            const u8 sib = fetch<u8>();
            const int index = sib >> 3 & 7, base = sib & 7;
            at = base == 5 && mod == 0 ? fetch<u32>() : r[base];
            if (index != 4) at += r[index] << (sib >> 6);
        } else if (rm == 5 && mod == 0) {
            at = fetch<u32>();
        } else {
            at = r[rm];
        }
        if (mod == 1) at += static_cast<s32>(fetch<s8>());
        if (mod == 2) at += fetch<u32>();
        ea = at + segment;
    }

    template <class T> T get_reg(int n) const {
        if constexpr (sizeof(T) == 1) return static_cast<T>(n < 4 ? r[n] : r[n - 4] >> 8);
        return static_cast<T>(r[n]);
    }
    template <class T> void set_reg(int n, T v) {
        if constexpr (sizeof(T) == 1) {
            if (n < 4) r[n] = (r[n] & ~0xFFu) | static_cast<u8>(v);
            else r[n - 4] = (r[n - 4] & ~0xFF00u) | static_cast<u32>(static_cast<u8>(v)) << 8;
        } else if constexpr (sizeof(T) == 2) {
            r[n] = (r[n] & ~0xFFFFu) | static_cast<u16>(v);
        } else {
            r[n] = static_cast<u32>(v);
        }
    }
    template <class T> T get_rm() const { return is_register ? get_reg<T>(rm) : load<T>(ea); }
    template <class T> void set_rm(T v) {
        if (is_register) set_reg<T>(rm, v);
        else store<T>(ea, v);
    }

    template <class T> void result(T v) { zr = sr = pr = static_cast<u32>(static_cast<s32>(static_cast<std::make_signed_t<T>>(v))); }
    template <class T> T math(int op, T a, T b);
    template <class T> T shift(int op, T a, u32 count);
    template <class T> void group3();
    void refuse(const char* what);
    template <class T> void strings(u8 op, int repeat);
    template <class T> void multiply_wide(T b, bool is_signed);
    void escape_0f(u8 prefix);
    void sse(u8 op, u8 prefix);
    void simd64(u8 op);  // MMX
    void x87(u8 op);
    void save_floats();
    void load_floats();

    Real& fp(int i) { return st[(top + i) & 7]; }
    void fpush(double d) {
        top = (top - 1) & 7;
        st[top] = {d};
    }
    void fpop() { top = (top + 1) & 7; }
    double rounded(double v) const { return (fcw >> 8 & 3) == 0 ? static_cast<double>(static_cast<float>(v)) : v; }
    double to_whole(double v, int mode) const {
        switch (mode) {
            case 0: return nearbyint(v);
            case 1: return floor(v);
            case 2: return ceil(v);
            default: return trunc(v);
        }
    }
    double arithmetic(int op, double a, double b) const {
        switch (op) {
            case 0: return rounded(a + b);
            case 1: return rounded(a * b);
            case 4: return rounded(a - b);
            case 5: return rounded(b - a);
            case 6: return rounded(a / b);
            default: return rounded(b / a);
        }
    }
    void compare_flags(double a, double b) {
        const bool unordered = a != a || b != b;
        cf = unordered || a < b;
        zr = unordered || a == b ? 0 : 1;
        pr = unordered ? 0 : 1;
        sr = 0;
        of = false;
    }
    void compare_status(double a, double b) {
        const bool unordered = a != a || b != b;
        fsw = static_cast<u16>((fsw & ~0x4700) | (unordered ? 0x4500 : a < b ? 0x0100 : a == b ? 0x4000 : 0));
    }
    u16 status() const { return static_cast<u16>((fsw & ~0x3800) | top << 11); }
    void store_whole(int bytes, bool cut);
    s32 to_s32(double v, int mode) const {
        v = to_whole(v, mode);
        return v >= -2147483648.0 && v < 2147483648.0 ? static_cast<s32>(v) : INT32_MIN;
    }
    [[noreturn]] void unknown(u32 from) const;
};

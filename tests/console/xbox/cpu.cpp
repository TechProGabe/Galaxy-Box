// SPDX-License-Identifier: GPL-3.0-only
#include "cpu.h"

#include <stdarg.h>
#include <stdio.h>

#include <set>
#include <type_traits>
#include <utility>

std::string text(const char* format, ...) {
    va_list args;
    va_start(args, format);
    char out[2048];
    vsnprintf(out, sizeof out, format, args);
    va_end(args);
    return out;
}

static u32 instruction_start;
static constexpr u32 kMachine = 0xFE000000;  // from here on: functions that the machine stands in for

void Cpu::unknown(u32 from) const {
    std::string bytes;
    for (int i = 0; i < 8; ++i) bytes += text(" %02x", memory[from + i]);
    throw Fault(text("unknown instruction at %08x:%s", from, bytes.c_str()));
}

template <class T> T Cpu::math(int op, T a, T b) {
    constexpr int kBits = sizeof(T) * 8;
    u64 v;
    T out;
    switch (op) {
        case 0:
        case 2:
            v = u64{a} + b + (op == 2 && cf);
            out = static_cast<T>(v);
            cf = v >> kBits;
            of = ((a ^ out) & (b ^ out)) >> (kBits - 1) & 1;
            break;
        case 3:
        case 5:
        case 7:
            v = u64{a} - b - (op == 3 && cf);
            out = static_cast<T>(v);
            cf = v >> 63;
            of = ((a ^ b) & (a ^ out)) >> (kBits - 1) & 1;
            break;
        default:
            out = static_cast<T>(op == 1 ? a | b : op == 4 ? a & b : a ^ b);
            cf = of = false;
    }
    result(out);
    return out;
}

template <class T> T Cpu::shift(int op, T a, u32 count) {
    constexpr u32 kBits = sizeof(T) * 8;
    count &= 31;
    if (!count) return a;
    T out = a;
    const auto high = [](T v) { return v >> (kBits - 1) & 1; };
    switch (op) {
        case 0:
        case 1: {
            const u32 n = count % kBits;
            if (n) out = op == 0 ? static_cast<T>(a << n | a >> (kBits - n)) : static_cast<T>(a >> n | a << (kBits - n));
            cf = op == 0 ? out & 1 : high(out);
            of = op == 0 ? high(out) != cf : high(out) != (out >> (kBits - 2) & 1);
            return out;  // no other flags
        }
        case 2:
        case 3:
            for (u32 i = 0; i < count; ++i) {
                const bool carry = cf;
                if (op == 2) {
                    cf = high(out);
                    out = static_cast<T>(out << 1 | carry);
                } else {
                    cf = out & 1;
                    out = static_cast<T>(out >> 1 | static_cast<T>(carry) << (kBits - 1));
                }
            }
            of = op == 2 ? high(out) != cf : high(out) != (out >> (kBits - 2) & 1);
            return out;
        case 5:
            out = count >= kBits ? 0 : static_cast<T>(a >> count);
            cf = count <= kBits && a >> (count - 1) & 1;
            of = high(a);
            break;
        case 7: {
            const s32 wide_a = static_cast<std::make_signed_t<T>>(a);
            out = static_cast<T>(wide_a >> count);
            cf = wide_a >> (count - 1) & 1;
            of = false;
            break;
        }
        default:
            out = count >= kBits ? 0 : static_cast<T>(a << count);
            cf = count <= kBits && a >> (kBits - count) & 1;
            of = high(out) != cf;
    }
    result(out);
    return out;
}

template <class T> void Cpu::multiply_wide(T b, bool is_signed) {
    using S = std::make_signed_t<T>;
    constexpr int kBits = sizeof(T) * 8;
    const T a = get_reg<T>(EAX);
    const u64 v = is_signed ? static_cast<u64>(s64{static_cast<S>(a)} * static_cast<S>(b)) : u64{a} * b;
    if (sizeof(T) == 1) {
        set_reg<u16>(EAX, static_cast<u16>(v));
    } else {
        set_reg<T>(EAX, static_cast<T>(v));
        set_reg<T>(EDX, static_cast<T>(v >> kBits));
    }
    const T high = static_cast<T>(v >> kBits);
    cf = of = is_signed ? high != static_cast<T>(static_cast<S>(static_cast<T>(v)) >> (kBits - 1)) : high != 0;
}

void Cpu::refuse(const char* what) {
    const std::string words = text("%s at %08x", what, instruction_start);
    if (!divide_error) throw Fault(words);
    ip = instruction_start;
    divide_error(words);
}

template <class T> void Cpu::group3() {
    using S = std::make_signed_t<T>;
    constexpr int kBits = sizeof(T) * 8;
    const T a = get_rm<T>();
    switch (reg) {
        case 0:
        case 1: math<T>(4, a, fetch<T>()); break;
        case 2: set_rm<T>(static_cast<T>(~a)); break;
        case 3: set_rm<T>(math<T>(5, T{0}, a)); break;
        case 4: multiply_wide<T>(a, false); break;
        case 5: multiply_wide<T>(a, true); break;
        default: {
            const u64 n = sizeof(T) == 1 ? get_reg<u16>(EAX) : u64{get_reg<T>(EDX)} << kBits | get_reg<T>(EAX);
            if (!a) return refuse("division by zero");
            T quotient, rest;
            if (reg == 6) {
                if (n / a >> kBits) return refuse("division overflow");
                quotient = static_cast<T>(n / a);
                rest = static_cast<T>(n % a);
            } else {
                const s64 sn = static_cast<s64>(n << (64 - 2 * kBits)) >> (64 - 2 * kBits), sa = static_cast<S>(a);
                const s64 q = sa == -1 ? static_cast<s64>(-static_cast<u64>(sn)) : sn / sa;
                if (q != static_cast<S>(q)) return refuse("division overflow");
                quotient = static_cast<T>(q);
                rest = static_cast<T>(sa == -1 ? 0 : sn % sa);
            }
            if (sizeof(T) == 1) {
                set_reg<u16>(EAX, static_cast<u16>(static_cast<u8>(quotient) | static_cast<u8>(rest) << 8));
            } else {
                set_reg<T>(EAX, quotient);
                set_reg<T>(EDX, rest);
            }
        }
    }
}

template <class T> void Cpu::strings(u8 op, int repeat) {
    const u32 by = df ? -static_cast<u32>(sizeof(T)) : static_cast<u32>(sizeof(T));
    const u8 kind = op & 0xFE;
    while (!repeat || r[ECX]) {
        const u32 from = r[ESI] + segment, to = r[EDI];
        bool compares = false;
        switch (kind) {
            case 0xA4: store<T>(to, load<T>(from)); r[ESI] += by; r[EDI] += by; break;
            case 0xA6: math<T>(7, load<T>(from), load<T>(to)); r[ESI] += by; r[EDI] += by; compares = true; break;
            case 0xAA: store<T>(to, get_reg<T>(EAX)); r[EDI] += by; break;
            case 0xAC: set_reg<T>(EAX, load<T>(from)); r[ESI] += by; break;
            default: math<T>(7, get_reg<T>(EAX), load<T>(to)); r[EDI] += by; compares = true; break;
        }
        if (!repeat) return;
        --r[ECX];
        if (compares && zf() != (repeat == 1)) return;
    }
}

void Cpu::store_whole(int bytes, bool cut) {
    const Real& v = fp(0);
    s64 i;
    if (v.whole) {
        i = v.i;
    } else {
        const double d = to_whole(v.d, cut ? 3 : fcw >> 10 & 3);
        const double limit = bytes == 2 ? 32768.0 : bytes == 4 ? 2147483648.0 : 9223372036854775808.0;
        i = d >= -limit && d < limit ? static_cast<s64>(d) : bytes == 2 ? INT16_MIN : bytes == 4 ? INT32_MIN : INT64_MIN;
    }
    if (bytes == 2) store<s16>(ea, static_cast<s16>(i));
    else if (bytes == 4) store<s32>(ea, static_cast<s32>(i));
    else store<s64>(ea, i);
}

static void store_80(u8* to, const Real& v) {
    u64 mantissa = 0;
    u16 high = 0;
    if (v.whole) {
        u64 a = v.i < 0 ? -static_cast<u64>(v.i) : static_cast<u64>(v.i);
        if (a) {
            const int zeros = __builtin_clzll(a);
            mantissa = a << zeros;
            high = static_cast<u16>(16383 + 63 - zeros);
        }
        if (v.i < 0) high |= 0x8000;
    } else {
        u64 bits;
        memcpy(&bits, &v.d, 8);
        const int e = bits >> 52 & 0x7FF;
        u64 m = bits & 0xFFFFFFFFFFFFFull;
        if (e == 0x7FF) {
            high = 0x7FFF;
            mantissa = 1ull << 63 | m << 11;
        } else if (e) {
            high = static_cast<u16>(e - 1023 + 16383);
            mantissa = 1ull << 63 | m << 11;
        } else if (m) {
            const int zeros = __builtin_clzll(m);
            mantissa = m << zeros;
            high = static_cast<u16>(16383 - 1022 - 52 + 63 - zeros);
        }
        high |= static_cast<u16>(bits >> 63 << 15);
    }
    memcpy(to, &mantissa, 8);
    memcpy(to + 8, &high, 2);
}

static Real load_80(const u8* from) {
    u64 mantissa;
    u16 high;
    memcpy(&mantissa, from, 8);
    memcpy(&high, from + 8, 2);
    const int e = (high & 0x7FFF) - 16383 - 63;
    Real v;
    if ((high & 0x7FFF) == 0x7FFF) v.d = mantissa << 1 ? NAN : INFINITY;
    else v.d = ldexp(static_cast<double>(mantissa), e);
    if (e <= 0 && e > -64 && mantissa && (mantissa & ((e ? 1ull << -e : 1) - 1)) == 0) {
        const u64 whole = mantissa >> -e;
        if (whole < 1ull << 63) {
            v.whole = true;
            v.i = high & 0x8000 ? -static_cast<s64>(whole) : static_cast<s64>(whole);
        }
    }
    if (high & 0x8000) v.d = -v.d;
    return v;
}

// fxsave and fxrstor, in the kernel's layout.
void Cpu::save_floats() {
    if (ea % 16) throw Fault(text("fxsave to %08x isn't aligned", ea));
    u8* const to = memory + ea;
    memset(to, 0, 512);
    const u16 now = status();
    memcpy(to, &fcw, 2);
    memcpy(to + 2, &now, 2);
    to[4] = 0xFF;
    memcpy(to + 24, &mxcsr, 4);
    for (int i = 0; i < 8; ++i) {
        if (mmx) {  // a number whose exponent is all ones, as the CPU writes it
            memcpy(to + 32 + 16 * i, &mm[i], 8);
            memset(to + 40 + 16 * i, 0xFF, 2);
        } else {
            store_80(to + 32 + 16 * i, fp(i));
        }
        memcpy(to + 160 + 16 * i, &x[i], 16);
    }
}
void Cpu::load_floats() {
    const u8* const from = memory + ea;
    memcpy(&fcw, from, 2);
    memcpy(&fsw, from + 2, 2);
    top = fsw >> 11 & 7;
    memcpy(&mxcsr, from + 24, 4);
    mmx = true;
    for (int i = 0; i < 8; ++i) mmx &= from[40 + 16 * i] == 0xFF && from[41 + 16 * i] == 0xFF;
    for (int i = 0; i < 8; ++i) {
        if (mmx) memcpy(&mm[i], from + 32 + 16 * i, 8);
        else fp(i) = load_80(from + 32 + 16 * i);
        memcpy(&x[i], from + 160 + 16 * i, 16);
    }
}

void Cpu::x87(u8 op) {
    if (mmx) throw Fault(name(instruction_start) + " uses the x87 while MMX has its registers: emms is missing");
    modrm();
    const u32 at = ea;
    if (!is_register) {
        const auto operate = [&](double b) {
            if (reg == 2 || reg == 3) {
                compare_status(fp(0).d, b);
                if (reg == 3) fpop();
            } else {
                fp(0) = {arithmetic(reg, fp(0).d, b)};
            }
        };
        switch (op) {
            case 0xD8: return operate(load<float>(at));
            case 0xDC: return operate(load<double>(at));
            case 0xDA: return operate(load<s32>(at));
            case 0xDE: return operate(load<s16>(at));
            case 0xD9:
                switch (reg) {
                    case 0: return fpush(load<float>(at));
                    case 2: return store<float>(at, static_cast<float>(fp(0).d));
                    case 3: store<float>(at, static_cast<float>(fp(0).d)); return fpop();
                    case 4:
                        fcw = load<u16>(at);
                        fsw = load<u16>(at + 4);
                        top = fsw >> 11 & 7;
                        return;
                    case 5: fcw = load<u16>(at); return;
                    case 6:
                        store<u32>(at, fcw | 0xFFFF0000u);
                        store<u32>(at + 4, status() | 0xFFFF0000u);
                        store<u32>(at + 8, 0xFFFFFFFFu);
                        for (int i = 3; i < 7; ++i) store<u32>(at + 4 * i, 0);
                        return;
                    case 7: return store<u16>(at, fcw);
                }
                break;
            case 0xDB:
                switch (reg) {
                    case 0: return fpush(load<s32>(at));
                    case 1: store_whole(4, true); return fpop();
                    case 2: return store_whole(4, false);
                    case 3: store_whole(4, false); return fpop();
                    case 5: fpush(0); fp(0) = load_80(memory + at); return;
                    case 7: store_80(memory + at, fp(0)); return fpop();
                }
                break;
            case 0xDD:
                switch (reg) {
                    case 0: return fpush(load<double>(at));
                    case 1: store_whole(8, true); return fpop();
                    case 2: return store<double>(at, fp(0).d);
                    case 3: store<double>(at, fp(0).d); return fpop();
                    case 7: return store<u16>(at, status());
                }
                break;
            case 0xDF:
                switch (reg) {
                    case 0: return fpush(load<s16>(at));
                    case 1: store_whole(2, true); return fpop();
                    case 2: return store_whole(2, false);
                    case 3: store_whole(2, false); return fpop();
                    case 5: {
                        const s64 i = load<s64>(at);
                        fpush(static_cast<double>(i));
                        fp(0).whole = true;
                        fp(0).i = i;
                        return;
                    }
                    case 7: store_whole(8, false); return fpop();
                }
                break;
        }
        unknown(instruction_start);
    }
    Real& a = fp(0);
    Real& b = fp(rm);
    switch (op) {
        case 0xD8:
            if (reg == 2 || reg == 3) {
                compare_status(a.d, b.d);
                if (reg == 3) fpop();
            } else {
                a = {arithmetic(reg, a.d, b.d)};
            }
            return;
        case 0xDC:
        case 0xDE:
            if (op == 0xDE && reg == 3 && rm == 1) {
                compare_status(a.d, b.d);
                fpop();
                return fpop();
            }
            if (reg == 2 || reg == 3) break;
            // Here the two subtractions and the two divisions have changed places.
            b = {arithmetic(reg < 4 ? reg : reg ^ 1, b.d, a.d)};
            if (op == 0xDE) fpop();
            return;
        case 0xD9:
            switch (reg) {
                case 0: {
                    const Real v = b;
                    fpush(0);
                    fp(0) = v;
                    return;
                }
                case 1: return std::swap(a, b);
                case 2: return;
                case 4:
                    if (rm == 0) a = {-a.d};
                    else if (rm == 1) a = {fabs(a.d)};
                    else if (rm == 4) compare_status(a.d, 0);
                    else break;
                    return;
                case 5: {
                    static const double constants[] = {1.0, 3.321928094887362, 1.4426950408889634, 3.141592653589793,
                                                       0.3010299956639812, 0.6931471805599453, 0.0};
                    if (rm == 7) break;
                    return fpush(constants[rm]);
                }
                case 6:
                    if (rm == 0) a = {rounded(exp2(a.d) - 1)};
                    else if (rm == 1) b = {rounded(b.d * log2(a.d))}, fpop();
                    else break;
                    return;
                case 7:
                    if (rm == 5) a = {rounded(a.d * exp2(trunc(fp(1).d)))};
                    else if (rm == 2) a = {rounded(sqrt(a.d))};
                    else if (rm == 4) a = {to_whole(a.d, fcw >> 10 & 3)};
                    else break;
                    return;
            }
            break;
        case 0xDA:
            if (reg < 4) {
                if (reg == 0 ? cf : reg == 1 ? zf() : reg == 2 ? cf || zf() : pf()) a = b;
                return;
            }
            if (reg == 5 && rm == 1) {
                compare_status(a.d, b.d);
                fpop();
                return fpop();
            }
            break;
        case 0xDB:
            if (reg < 4) {
                if (!(reg == 0 ? cf : reg == 1 ? zf() : reg == 2 ? cf || zf() : pf())) a = b;
                return;
            }
            if (reg == 5 || reg == 6) return compare_flags(a.d, b.d);
            if (reg == 4 && rm == 2) return void(fsw = 0);
            if (reg == 4 && rm == 3) {
                fcw = 0x037F;
                fsw = 0;
                top = 0;
                return;
            }
            break;
        case 0xDD:
            if (reg == 0) return;
            if (reg == 2 || reg == 3) {
                b = Real(a);
                if (reg == 3) fpop();
                return;
            }
            if (reg == 4 || reg == 5) {
                compare_status(a.d, b.d);
                if (reg == 5) fpop();
                return;
            }
            break;
        case 0xDF:
            if (reg == 4 && rm == 0) return set_reg<u16>(EAX, status());
            if (reg == 5 || reg == 6) {
                compare_flags(a.d, b.d);
                return fpop();
            }
            break;
    }
    unknown(instruction_start);
}

void Cpu::sse(u8 op, u8 prefix) {
    const bool scalar = prefix == 0xF3;
    if (prefix == 0x66 || prefix == 0xF2) unknown(instruction_start);  // SSE2, which the console doesn't have
    modrm();
    Vector& to = x[reg];
    const auto source = [&](bool aligned) {
        if (is_register) return x[rm];
        Vector v = {};
        if (scalar) {
            v.u[0] = load<u32>(ea);
            return v;
        }
        if (aligned && ea % 16) throw Fault(text("access to %08x at %08x isn't aligned", ea, instruction_start));
        return load<Vector>(ea);
    };
    const auto each = [&](auto f) {
        const Vector v = source(true);
        for (int i = 0; i < (scalar ? 1 : 4); ++i) to.f[i] = f(to.f[i], v.f[i]);
    };
    switch (op) {
        case 0x10:
            if (scalar && !is_register) to = source(false);
            else if (scalar) to.u[0] = x[rm].u[0];
            else to = source(false);
            return;
        case 0x11:
            if (scalar) {
                if (is_register) x[rm].u[0] = to.u[0];
                else store<u32>(ea, to.u[0]);
            } else if (is_register) {
                x[rm] = to;
            } else {
                store<Vector>(ea, to);
            }
            return;
        case 0x12: to.q[0] = is_register ? x[rm].q[1] : load<u64>(ea); return;
        case 0x13: store<u64>(ea, to.q[0]); return;
        case 0x14: {
            const Vector v = source(true);
            to = {.u = {to.u[0], v.u[0], to.u[1], v.u[1]}};
            return;
        }
        case 0x15: {
            const Vector v = source(true);
            to = {.u = {to.u[2], v.u[2], to.u[3], v.u[3]}};
            return;
        }
        case 0x16: to.q[1] = is_register ? x[rm].q[0] : load<u64>(ea); return;
        case 0x17: store<u64>(ea, to.q[1]); return;
        case 0x28: to = source(true); return;
        case 0x29:
        case 0x2B:
            if (is_register) {
                x[rm] = to;
            } else {
                if (ea % 16) throw Fault(text("access to %08x at %08x isn't aligned", ea, instruction_start));
                store<Vector>(ea, to);
                if (op == 0x2B && cache) cache->replaced(ea, 16);  // movntps writes past the cache
            }
            return;
        case 0x2A:
            if (!scalar) break;
            to.f[0] = static_cast<float>(static_cast<s32>(get_rm<u32>()));
            return;
        case 0x2C:
        case 0x2D:
            if (!scalar) break;
            r[reg] = static_cast<u32>(to_s32(is_register ? x[rm].f[0] : load<float>(ea), op == 0x2C ? 3 : mxcsr >> 13 & 3));
            return;
        case 0x2E:
        case 0x2F: return compare_flags(to.f[0], is_register ? x[rm].f[0] : load<float>(ea));
        case 0x50: {
            u32 bits = 0;
            for (int i = 0; i < 4; ++i) bits |= (x[rm].u[i] >> 31) << i;
            r[reg] = bits;
            return;
        }
        case 0x51: return each([](float, float b) { return sqrtf(b); });
        case 0x52: return each([](float, float b) { return 1.0f / sqrtf(b); });  // the console has 12 bits of it
        case 0x53: return each([](float, float b) { return 1.0f / b; });
        case 0x54:
        case 0x55:
        case 0x56:
        case 0x57: {
            const Vector v = source(true);
            for (int i = 0; i < 4; ++i) {
                u32& a = to.u[i];
                a = op == 0x54 ? a & v.u[i] : op == 0x55 ? ~a & v.u[i] : op == 0x56 ? a | v.u[i] : a ^ v.u[i];
            }
            return;
        }
        case 0x58: return each([](float a, float b) { return a + b; });
        case 0x59: return each([](float a, float b) { return a * b; });
        case 0x5C: return each([](float a, float b) { return a - b; });
        case 0x5D: return each([](float a, float b) { return a < b ? a : b; });
        case 0x5E: return each([](float a, float b) { return a / b; });
        case 0x5F: return each([](float a, float b) { return a > b ? a : b; });
        case 0xC2: {
            const Vector v = source(true);
            const u8 how = fetch<u8>();
            for (int i = 0; i < (scalar ? 1 : 4); ++i) {
                const float a = to.f[i], b = v.f[i];
                const int kind = how & 3;
                bool yes = kind == 0 ? a == b : kind == 1 ? a < b : kind == 2 ? a <= b : a != a || b != b;
                if (how & 4) yes = !yes;
                to.u[i] = yes ? 0xFFFFFFFFu : 0;
            }
            return;
        }
        case 0xC6: {
            const Vector v = source(true), a = to;
            const u8 how = fetch<u8>();
            to = {.u = {a.u[how & 3], a.u[how >> 2 & 3], v.u[how >> 4 & 3], v.u[how >> 6]}};
            return;
        }
    }
    unknown(instruction_start);
}

// What src/sdk/thp/picture.cpp has, and the same with memory
void Cpu::simd64(u8 op) {
    if (op == 0x77) return void(mmx = false);
    modrm();
    mmx = true;
    switch (op) {
        case 0x2D: {
            const u64 v = is_register ? x[rm].q[0] : load<u64>(ea);
            float f[2];
            memcpy(f, &v, sizeof f);
            const int how = mxcsr >> 13 & 3;
            mm[reg] = u64{static_cast<u32>(to_s32(f[1], how))} << 32 | static_cast<u32>(to_s32(f[0], how));
            return;
        }
        case 0x67:
        case 0x6B: {
            const u64 from[2] = {mm[reg], is_register ? mm[rm] : load<u64>(ea)};
            u64 out = 0;
            if (op == 0x67) {
                for (int i = 0; i < 8; ++i) {
                    const s32 v = static_cast<s16>(from[i / 4] >> (i % 4 * 16));
                    out |= u64{static_cast<u8>(v < 0 ? 0 : v > 255 ? 255 : v)} << (i * 8);
                }
            } else {
                for (int i = 0; i < 4; ++i) {
                    const s32 v = static_cast<s32>(from[i / 2] >> (i % 2 * 32));
                    out |= u64{static_cast<u16>(v < -32768 ? -32768 : v > 32767 ? 32767 : v)} << (i * 16);
                }
            }
            mm[reg] = out;
            return;
        }
        case 0x6E: mm[reg] = get_rm<u32>(); return;
        case 0x7E: return set_rm<u32>(static_cast<u32>(mm[reg]));
        case 0x6F: mm[reg] = is_register ? mm[rm] : load<u64>(ea); return;
        case 0x7F:
            if (is_register) mm[rm] = mm[reg];
            else store<u64>(ea, mm[reg]);
            return;
    }
    unknown(instruction_start);
}

void Cpu::escape_0f(u8 prefix) {
    const u8 op = fetch<u8>();
    if ((op & 0xF0) == 0x80) {
        const u32 by = fetch<u32>();
        if (condition(op & 15)) ip += by;
        return;
    }
    if ((op & 0xF0) == 0x40) {
        modrm();
        if (wide) {
            const u32 v = get_rm<u32>();
            if (condition(op & 15)) r[reg] = v;
        } else {
            const u16 v = get_rm<u16>();
            if (condition(op & 15)) set_reg<u16>(reg, v);
        }
        return;
    }
    if ((op & 0xF0) == 0x90) {
        modrm();
        return set_rm<u8>(condition(op & 15));
    }
    if (op >= 0xC8 && op <= 0xCF) {
        r[op & 7] = __builtin_bswap32(r[op & 7]);
        return;
    }
    const auto sized = [&](auto f) { return !(op & 1) ? f(u8{}) : wide ? f(u32{}) : f(u16{}); };
    const auto bits = [&](int kind, u32 n) {
        if (!is_register && wide) ea += static_cast<u32>(static_cast<s32>(n) >> 5) * 4;
        const u32 v = wide ? get_rm<u32>() : get_rm<u16>(), bit = 1u << (n & (wide ? 31 : 15));
        cf = v & bit;
        const u32 out = kind == 1 ? v | bit : kind == 2 ? v & ~bit : v ^ bit;
        if (kind == 0) return;
        if (wide) set_rm<u32>(out);
        else set_rm<u16>(static_cast<u16>(out));
    };
    switch (op) {
        case 0x08:
        case 0x09:  // wbinvd
            if (cache) cache->write_back();
            return;
        case 0x18:
        case 0x1F: return modrm();
        case 0xA2:  // cpuid: a Pentium III without a name
            r[EAX] = r[EAX] ? 0x68A : 2;
            r[EBX] = 0;
            r[ECX] = 0;
            r[EDX] = 0x383F9FF;
            return;
        case 0xA3: modrm(); return bits(0, r[reg]);
        case 0xAB: modrm(); return bits(1, r[reg]);
        case 0xB3: modrm(); return bits(2, r[reg]);
        case 0xBB: modrm(); return bits(3, r[reg]);
        case 0xBA: {
            modrm();
            const u32 n = fetch<u8>() & (wide ? 31 : 15);
            return bits(reg & 3, n);
        }
        case 0xA4:
        case 0xA5:
        case 0xAC:
        case 0xAD: {
            if (!wide) break;
            modrm();
            const u32 n = (op & 1 ? r[ECX] : fetch<u8>()) & 31;
            if (!n) return;
            const u32 a = get_rm<u32>(), b = r[reg];
            const u32 out = op < 0xA8 ? a << n | b >> (32 - n) : a >> n | b << (32 - n);
            cf = op < 0xA8 ? a >> (32 - n) & 1 : a >> (n - 1) & 1;
            of = (a ^ out) >> 31;
            result<u32>(out);
            return set_rm<u32>(out);
        }
        case 0xAE:
            modrm();
            if (is_register) return;  // fences
            if (reg < 2) return reg == 0 ? save_floats() : load_floats();
            if (reg == 2) mxcsr = load<u32>(ea);
            else if (reg == 3) store<u32>(ea, mxcsr);
            else break;
            return;
        case 0xAF: {
            modrm();
            if (wide) {
                const s64 v = s64{static_cast<s32>(r[reg])} * static_cast<s32>(get_rm<u32>());
                r[reg] = static_cast<u32>(v);
                cf = of = v != static_cast<s32>(v);
            } else {
                const s32 v = s32{get_reg<s16>(reg)} * get_rm<s16>();
                set_reg<u16>(reg, static_cast<u16>(v));
                cf = of = v != static_cast<s16>(v);
            }
            return;
        }
        case 0xB0:
        case 0xB1:
            modrm();
            return sized([&](auto zero) {  // cmpxchg
                using T = decltype(zero);
                const T a = get_rm<T>();
                math<T>(7, get_reg<T>(EAX), a);
                if (zf()) set_rm<T>(get_reg<T>(reg));
                else set_reg<T>(EAX, a);
            });
        case 0xC0:
        case 0xC1:
            modrm();
            return sized([&](auto zero) {  // xadd
                using T = decltype(zero);
                const T a = get_rm<T>(), sum = math<T>(0, a, get_reg<T>(reg));
                set_reg<T>(reg, a);
                set_rm<T>(sum);
            });
        case 0xC7: {  // cmpxchg8b
            modrm();
            if (is_register || (reg & 7) != 1) break;
            const u64 have = load<u64>(ea), wanted = u64{r[EDX]} << 32 | r[EAX];
            const bool same = have == wanted;
            zr = !same;  // the other flags stay
            if (same) store<u64>(ea, u64{r[ECX]} << 32 | r[EBX]);
            else r[EAX] = static_cast<u32>(have), r[EDX] = static_cast<u32>(have >> 32);
            return;
        }
        case 0xB6: modrm(); return wide ? set_reg<u32>(reg, get_rm<u8>()) : set_reg<u16>(reg, get_rm<u8>());
        case 0xB7: modrm(); return set_reg<u32>(reg, get_rm<u16>());
        case 0xBE:
            modrm();
            return wide ? set_reg<u32>(reg, static_cast<u32>(s32{get_rm<s8>()})) : set_reg<u16>(reg, static_cast<u16>(get_rm<s8>()));
        case 0xBF: modrm(); return set_reg<u32>(reg, static_cast<u32>(s32{get_rm<s16>()}));
        case 0xBC:
        case 0xBD: {
            modrm();
            const u32 v = wide ? get_rm<u32>() : get_rm<u16>();
            zr = v ? 1 : 0;
            if (v) r[reg] = op == 0xBC ? static_cast<u32>(__builtin_ctz(v)) : 31u - static_cast<u32>(__builtin_clz(v));
            return;
        }
        case 0x20: modrm(); return set_rm<u32>(reg ? 0 : cr0);
        case 0x22: modrm(); if (!reg) cr0 = get_rm<u32>(); return;
        case 0x32:  // rdmsr. The one that src/hw/clock.cpp reads has the multiplier of the bus, 5.5
            r[EAX] = r[ECX] == 0x2A ? 0x01000000 : 0, r[EDX] = 0;
            return;
        case 0x31: {
            if (!io) break;
            const u64 v = io->cycles();
            r[EAX] = static_cast<u32>(v);
            r[EDX] = static_cast<u32>(v >> 32);
            return;
        }
        case 0x0B: throw Fault(text("ud2 at %08x: code that can't be reached was", instruction_start));
    }
    if (!prefix && (op == 0x2D || op == 0x67 || op == 0x6B || op == 0x6E || op == 0x6F || op == 0x77 || op == 0x7E || op == 0x7F)) return simd64(op);
    if ((op >= 0x10 && op <= 0x17) || (op >= 0x28 && op <= 0x2F) || (op >= 0x50 && op <= 0x5F) || op == 0xC2 || op == 0xC6) {
        return sse(op, prefix);
    }
    unknown(instruction_start);
}

void Cpu::give_back() {
    const u32 place = r[ESP], to = pop();
    if (frames.empty() && to >= kMachine) return (void)(ip = to);  // the end of a thread
    if (frames.empty() || frames.back().place != place || frames.back().back != to) {
        const Frame f = frames.empty() ? Frame{} : frames.back();
        if (f.back == to && name(f.function).starts_with("___chkstk")) return frames.pop_back(), void(ip = to);  // makes room for a big frame
        throw Fault(name(instruction_start) + text(" returns to a wrong place, %08x: ", to) +
                    (f.place == place ? "the address was written over" : text("the stack is %d bytes from where it was at the call of ",
                                                                             static_cast<s32>(place - f.place)) + name(f.function)) +
                    (f.pointer ? ". The last that it called through a pointer: " + name(f.pointer) : ""));
    }
    frames.pop_back();
    ip = to;
}

void Cpu::step() {
    instruction_start = ip;
    if (__builtin_expect(costs != nullptr, 0) && costs->begins(ip, memory + ip)) {
        ++costs->looks;
        std::set<u32> once;
        for (const Frame& f : frames) if (f.place >= r[ESP] && once.insert(f.function).second) ++costs->under[f.function];
    }
    segment = 0;
    wide = true;
    u8 prefix = 0;
    int repeat = 0;
    u8 op;
    for (;;) {
        op = fetch<u8>();
        if (op == 0x66) wide = false, prefix = op;
        else if (op == 0xF3) repeat = 1, prefix = op;
        else if (op == 0xF2) repeat = 2, prefix = op;
        else if (op == 0x64) segment = fs;
        else if (op != 0xF0 && op != 0x2E && op != 0x3E && op != 0x36 && op != 0x26) break;
    }
    if (op == 0x0F) return escape_0f(prefix);
    if (op < 0x40 && (op & 7) < 6) {
        const int kind = op >> 3 & 7;
        const auto run = [&](auto zero) {
            using T = decltype(zero);
            if ((op & 7) >= 4) {
                const T v = math<T>(kind, get_reg<T>(EAX), fetch<T>());
                if (kind != 7) set_reg<T>(EAX, v);
                return;
            }
            modrm();
            if (op & 2) {
                const T v = math<T>(kind, get_reg<T>(reg), get_rm<T>());
                if (kind != 7) set_reg<T>(reg, v);
            } else {
                const T v = math<T>(kind, get_rm<T>(), get_reg<T>(reg));
                if (kind != 7) set_rm<T>(v);
            }
        };
        return !(op & 1) ? run(u8{}) : wide ? run(u32{}) : run(u16{});
    }
    const auto sized = [&](auto f) { return !(op & 1) ? f(u8{}) : wide ? f(u32{}) : f(u16{}); };
    switch (op >> 3) {
        case 0x40 >> 3:
        case 0x48 >> 3: {
            const bool carry = cf;  // which these leave alone
            const int kind = op < 0x48 ? 0 : 5;
            if (wide) r[op & 7] = math<u32>(kind, r[op & 7], 1);
            else set_reg<u16>(op & 7, math<u16>(kind, get_reg<u16>(op & 7), 1));
            cf = carry;
            return;
        }
        case 0x50 >> 3: return push(r[op & 7]);
        case 0x58 >> 3: {
            const u32 v = pop();
            r[op & 7] = v;
            return;
        }
        case 0x70 >> 3:
        case 0x78 >> 3: {
            const s32 by = fetch<s8>();
            if (condition(op & 15)) ip += static_cast<u32>(by);
            return;
        }
        case 0x90 >> 3:
            if (op == 0x90) return;
            if (wide) std::swap(r[EAX], r[op & 7]);
            else {
                const u16 a = get_reg<u16>(EAX);
                set_reg<u16>(EAX, get_reg<u16>(op & 7));
                set_reg<u16>(op & 7, a);
            }
            return;
        case 0xB0 >> 3: return set_reg<u8>(op & 7, fetch<u8>());
        case 0xB8 >> 3:
            if (wide) r[op & 7] = fetch<u32>();
            else set_reg<u16>(op & 7, fetch<u16>());
            return;
        case 0xD8 >> 3: return x87(op);
    }
    switch (op) {
        case 0x60: {
            const u32 sp = r[ESP];
            for (int i = 0; i < 8; ++i) push(i == ESP ? sp : r[i]);
            return;
        }
        case 0x61:
            for (int i = 7; i >= 0; --i) {
                const u32 v = pop();
                if (i != ESP) r[i] = v;
            }
            return;
        case 0x68: return push(fetch<u32>());
        case 0x6A: return push(static_cast<u32>(s32{fetch<s8>()}));
        case 0x69:
        case 0x6B: {
            modrm();
            if (!wide) {
                const s32 v = s32{get_rm<s16>()} * (op == 0x69 ? fetch<s16>() : s16{fetch<s8>()});
                set_reg<u16>(reg, static_cast<u16>(v));
                cf = of = v != static_cast<s16>(v);
                return;
            }
            const s64 a = static_cast<s32>(get_rm<u32>());
            const s64 v = a * (op == 0x69 ? fetch<s32>() : s32{fetch<s8>()});
            r[reg] = static_cast<u32>(v);
            cf = of = v != static_cast<s32>(v);
            return;
        }
        case 0x80:
        case 0x81:
        case 0x83:
            modrm();
            return sized([&](auto zero) {
                using T = decltype(zero);
                const T a = get_rm<T>();
                const T b = op == 0x83 ? static_cast<T>(s32{fetch<s8>()}) : fetch<T>();
                const T v = math<T>(reg, a, b);
                if (reg != 7) set_rm<T>(v);
            });
        case 0x84:
        case 0x85:
            modrm();
            return sized([&](auto zero) { math<decltype(zero)>(4, get_rm<decltype(zero)>(), get_reg<decltype(zero)>(reg)); });
        case 0x86:
        case 0x87:
            modrm();
            return sized([&](auto zero) {
                using T = decltype(zero);
                const T a = get_rm<T>();
                set_rm<T>(get_reg<T>(reg));
                set_reg<T>(reg, a);
            });
        case 0x88:
        case 0x89:
            modrm();
            return sized([&](auto zero) { set_rm<decltype(zero)>(get_reg<decltype(zero)>(reg)); });
        case 0x8A:
        case 0x8B:
            modrm();
            return sized([&](auto zero) { set_reg<decltype(zero)>(reg, get_rm<decltype(zero)>()); });
        case 0x8D: {
            segment = 0;
            modrm();
            if (is_register) break;
            return wide ? set_reg<u32>(reg, ea) : set_reg<u16>(reg, static_cast<u16>(ea));
        }
        case 0x8F: {
            const u32 v = pop();
            modrm();
            return set_rm<u32>(v);
        }
        case 0x98:
            if (wide) r[EAX] = static_cast<u32>(s32{get_reg<s16>(EAX)});
            else set_reg<u16>(EAX, static_cast<u16>(get_reg<s8>(EAX)));
            return;
        case 0x99:
            if (wide) r[EDX] = static_cast<u32>(static_cast<s32>(r[EAX]) >> 31);
            else set_reg<u16>(EDX, static_cast<u16>(get_reg<s16>(EAX) >> 15));
            return;
        case 0x9B: return;
        case 0x9C: return push(flags());
        case 0x9D: return set_flags(pop());
        case 0x9E: {
            const u32 v = flags();
            return set_flags((v & ~0xD5u) | (r[EAX] >> 8 & 0xD5));
        }
        case 0x9F: return set_reg<u8>(4, static_cast<u8>(flags()));
        case 0xA0:
        case 0xA1:
            ea = fetch<u32>() + segment;
            return sized([&](auto zero) { set_reg<decltype(zero)>(EAX, load<decltype(zero)>(ea)); });
        case 0xA2:
        case 0xA3:
            ea = fetch<u32>() + segment;
            return sized([&](auto zero) { store<decltype(zero)>(ea, get_reg<decltype(zero)>(EAX)); });
        case 0xA4:
        case 0xA5:
        case 0xA6:
        case 0xA7:
        case 0xAA:
        case 0xAB:
        case 0xAC:
        case 0xAD:
        case 0xAE:
        case 0xAF: return sized([&](auto zero) { strings<decltype(zero)>(op, repeat); });
        case 0xA8:
        case 0xA9: return sized([&](auto zero) { math<decltype(zero)>(4, get_reg<decltype(zero)>(EAX), fetch<decltype(zero)>()); });
        case 0xC0:
        case 0xC1:
        case 0xD0:
        case 0xD1:
        case 0xD2:
        case 0xD3:
            modrm();
            return sized([&](auto zero) {
                using T = decltype(zero);
                const u32 n = op < 0xC2 ? fetch<u8>() : op < 0xD2 ? 1 : r[ECX];
                set_rm<T>(shift<T>(reg, get_rm<T>(), n));
            });
        case 0xC2: {
            const u16 n = fetch<u16>();
            give_back();
            r[ESP] += n;
            return;
        }
        case 0xC3: return give_back();
        case 0xC6:
        case 0xC7:
            modrm();
            return sized([&](auto zero) { set_rm<decltype(zero)>(fetch<decltype(zero)>()); });
        case 0xC9:
            r[ESP] = r[EBP];
            r[EBP] = pop();
            return;
        case 0xCC: throw Fault(text("int3 at %08x: fell off the end of a function", instruction_start));
        case 0xD7: return set_reg<u8>(EAX, load<u8>(r[EBX] + (r[EAX] & 0xFF) + segment));
        case 0xE3: {
            const s32 by = fetch<s8>();
            if (!r[ECX]) ip += static_cast<u32>(by);
            return;
        }
        case 0xE8: {
            const u32 by = fetch<u32>();
            push(ip);
            ip += by;
            called(ip);
            return;
        }
        case 0xE9: {
            const u32 by = fetch<u32>();
            ip += by;
            return;
        }
        case 0xEB: {
            const s32 by = fetch<s8>();
            ip += static_cast<u32>(by);
            return;
        }
        case 0xE4:
        case 0xE5:
        case 0xE6:
        case 0xE7:
        case 0xEC:
        case 0xED:
        case 0xEE:
        case 0xEF: {
            if (!io) break;
            const u32 port = op & 8 ? r[EDX] & 0xFFFF : fetch<u8>();
            return sized([&](auto zero) {
                using T = decltype(zero);
                if (op & 2) io->port_out(port, static_cast<u32>(get_reg<T>(EAX)), sizeof(T));
                else set_reg<T>(EAX, static_cast<T>(io->port_in(port, sizeof(T))));
            });
        }
        case 0xF5: cf = !cf; return;
        case 0xF6:
        case 0xF7: modrm(); return sized([&](auto zero) { group3<decltype(zero)>(); });
        case 0xF8: cf = false; return;
        case 0xF9: cf = true; return;
        case 0xFA: interrupts = false; return;
        case 0xFB: interrupts = true; return;
        case 0xFC: df = false; return;
        case 0xFD: df = true; return;
        case 0xFE:
        case 0xFF:
            modrm();
            if (reg < 2) {
                const bool carry = cf;
                sized([&](auto zero) {
                    using T = decltype(zero);
                    set_rm<T>(math<T>(reg == 0 ? 0 : 5, get_rm<T>(), T{1}));
                });
                cf = carry;
                return;
            }
            if (op == 0xFE) break;
            if (reg == 2) {
                const u32 to = get_rm<u32>();
                push(ip);
                ip = to;
                called(ip, true);
                return;
            }
            if (reg == 4) return void(ip = get_rm<u32>());
            if (reg == 6) return push(get_rm<u32>());
            break;
    }
    unknown(instruction_start);
}

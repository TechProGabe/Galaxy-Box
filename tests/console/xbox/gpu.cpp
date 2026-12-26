// SPDX-License-Identifier: GPL-3.0-only
//
// Register numbers: xemu's nv2a_regs.h and RXDK's Direct3D source.
#include "gpu.h"

#include <algorithm>

namespace {

enum : u32 {
    kMcInterrupt = 0x100,
    kPut = 0x3240, kGet = 0x3244, kUserPut = 0x800040, kUserGet = 0x800044,
    kHashTable = 0x2210, kInstances = 0x700000,
    kWriteCombining = 0x100410,
    kGrInterrupt = 0x400100, kGrSource = 0x400108, kGrStatus = 0x400700, kTrappedMethod = 0x400704, kTrappedData = 0x400708,
    kGrIncrement = 0x40071C, kGrFifo = 0x400720, kPattern = 0x400B10, kColorClear = 0x40186C, kDepthClear = 0x401A88,
    kCrtcInterrupt = 0x600100,
};
constexpr u32 kRegisters = 0xFD000000;
constexpr u64 kPatience = 50'000'000;     // the longest the chip lets words lie that nobody asks about
constexpr u32 kTable = 0x6813C0;            // VGA's registers for the table of colors
constexpr u32 kFullEnough = 384 * 1024;   // bytes pushed without a flip

}  // namespace

Gpu::Gpu(Machine& m) : m_(m) {
    m_.commit(kRegisters, 0x1000000);
    m_.set_io(this);
    m_.store<u32>(kRegisters + 0x0, 0x02A000A1);         // the chip and its revision
    m_.store<u32>(kRegisters + 0x100200, 0x03070103);    // PFB_CFG0: 4 partitions
    m_.store<u32>(kRegisters + 0x100204, 0x11448000);
    m_.store<u32>(kRegisters + 0x10020C, 64 << 20);      // CSTATUS: memory
    m_.store<u32>(kRegisters + 0x680500, 0x00011C01);    // NVPLL: 233 MHz
    m_.store<u32>(kRegisters + 0x3214, 0x10);            // PFIFO_CACHE1_STATUS: empty
    m_.store<u32>(kRegisters + 0x680600, 0x00100130);    // the DAC: 8 bits a color
    for (u32 i = 0; i < 768; ++i) table[i] = static_cast<u8>(i / 3 * (i / 3) / 255);  // as if the program before had left it
    m_.store<u32>(kRegisters + 0x2400, 0x10);            // PFIFO_RUNOUT_STATUS: empty
    kernel();
}

void Gpu::kernel() {
    using T = Thread&;
    const auto arg = [](T t, int i) { return Machine::arg(t, i); };
    m_.import(109, 7, [this, arg](T t) {     // KeInitializeInterrupt
        interrupt_ = arg(t, 0), routine_ = arg(t, 1), context_ = arg(t, 2);
        return 0;
    });
    m_.import(98, 1, [this](T) {             // KeConnectInterrupt
        wake_ = 0xFE0F0000;
        m_.store<u32>(wake_, 1), m_.store<u32>(wake_ + 4, 0);
        interrupts_ = &m_.start("interrupts", [this](Script& s) {
            for (;;) {
                s.call(m_.exported(159), {wake_, 0, 0, 0, 0});
                s.t.irql = 2;
                interrupt_raised_ = false;
                if (pending_interrupts()) s.call_back(routine_, {interrupt_, context_});
                while (!dpcs_.empty()) {
                    const std::array<u32, 3> dpc = dpcs_.front();
                    dpcs_.pop_front();
                    const std::array<u32, 2> to = dpc_routines_.at(dpc[0]);
                    s.call_back(to[0], {dpc[0], to[1], dpc[1], dpc[2]});
                }
                s.t.irql = 0;
                raise();
            }
            return 0;
        }, 31);
        return 1;
    });
    m_.import(100, 1, [](T) { return 0; });  // KeDisconnectInterrupt
    m_.import(107, 3, [this, arg](T t) { dpc_routines_[arg(t, 0)] = {arg(t, 1), arg(t, 2)}; return 0; });
    m_.import(119, 3, [this, arg](T t) {
        dpcs_.push_back({arg(t, 0), arg(t, 1), arg(t, 2)});
        if (m_.current != interrupts_) m_.signal_event(wake_);
        return 1;
    });
    m_.import(44, 2, [this, arg](T t) { m_.store<u8>(arg(t, 1), 0); return 0x33; });
    m_.import(45, 4, [this, arg](T t) {      // HalReadSMBusValue: the Conexant answers, nobody else
        m_.store<u32>(arg(t, 3), 0);
        return arg(t, 0) == 0x8A ? 0u : 0xC0000010u;
    });
    // The kernel's video: whatever mode is asked for is set.
    m_.import(1, 0, [](T) { return 0; });    // AvGetSavedDataAddress
    m_.import(2, 4, [this, arg](T t) {       // AvSendTVEncoderOption
        // The cable, region and settings: standard AV, NTSC, 60 Hz. As XGetVideoFlags wants them
        if (arg(t, 3)) m_.store<u32>(arg(t, 3), arg(t, 1) == 6 ? 0x00400101u : 0u);
        return 0;
    });
    m_.import(3, 6, [](T) { return 0; });    // AvSetDisplayMode
    m_.import(4, 1, [](T) { return 0; });    // AvSetSavedDataAddress
    m_.import(168, 2, [this, arg](T t) {     // MmClaimGpuInstanceMemory: 64 KB at the top of memory, less what the kernel keeps
        m_.store<u32>(arg(t, 1), 0);
        return 0x84000000u;
    });
    m_.after(blank_ns(), [this] {
        // Every blank sets up the next, from the start of the machine to its end.
        struct Next {
            static void blank(Gpu* g) {
                ++g->blanks;
                if (g->blank) g->blank();
                g->screen_interrupt_ = 1;
                g->raise();
                g->m_.after(g->blank_ns(), [g] { blank(g); });
            }
        };
        Next::blank(this);
    });
}

u32 Gpu::pending_interrupts() const {
    if (!reg(0x140)) return 0;
    return (graphics_interrupt_ ? 1u << 12 : 0) | (screen_interrupt_ && reg(0x600140) ? 1u << 24 : 0);
}

void Gpu::raise() {
    if (!interrupts_ || interrupt_raised_ || !pending_interrupts()) return;
    interrupt_raised_ = true;
    m_.signal_event(wake_);
}

// --- registers --------------------------------------------------------------------------------------------------------------

u32 Gpu::read(u32 at, int bytes) {
    const u32 offset = at - kRegisters;
    switch (offset) {
        case kMcInterrupt: return (graphics_interrupt_ ? 1u << 12 : 0) | (screen_interrupt_ ? 1u << 24 : 0);
        case kGet:
        case kUserGet: return get_;
        case kPut:
        case kUserPut: return put_;
        case kGrInterrupt: return graphics_interrupt_;
        case kCrtcInterrupt: return screen_interrupt_;
        case kGrStatus: return 0;
        case kTable + 9: return table[table_at_ < 768 ? table_at_++ : (table_at_ = 1, 0)];
    }
    u32 v = 0;
    memcpy(&v, m_.memory + at, static_cast<size_t>(bytes));
    return v;
}

void Gpu::write(u32 at, u32 v, int bytes) {
    const u32 offset = at - kRegisters;
    switch (offset) {
        case kPut:
        case kUserPut:
            put_ = v & 0x0FFFFFFF;
            return look();
        case kGet:
        case kUserGet: get_ = seen_ = v & 0x0FFFFFFF; return;
        case kGrInterrupt:
            graphics_interrupt_ &= ~v;
            if (!graphics_interrupt_ && (reg(kGrFifo) & 1)) start_at(1000);
            return;
        case kCrtcInterrupt: screen_interrupt_ &= ~v; return;
        case kTable + 7:                              // where to read, and where to write
        case kTable + 8: table_at_ = (v & 0xFF) * 3; return;
        case kTable + 9: table[table_at_++ % 768] = static_cast<u8>(v); return;
        case kWriteCombining: v &= ~0x10000u; break;  // emptied at once
        case kGrIncrement:
            if (v & 2) {
                flip_read_ = (flip_read_ + 1) % flip_modulo_;
                if (stalled_) start_at(1000);
            }
            return;
    }
    memcpy(m_.memory + at, &v, static_cast<size_t>(bytes));
    if (offset == kGrFifo && (v & 1) && !graphics_interrupt_) start_at(1000);
    if (offset == 0x140 || offset == 0x600140) raise();
}

u32 Gpu::port_in(u32 port, int) {
    if (port == 0x80C0) return blanks & 1 ? 0x20 : 0;  // which field
    return 0;
}
void Gpu::port_out(u32, u32, int) {}

// --- the push buffer --------------------------------------------------------------------------------------------------------

namespace {
struct Header {
    enum { kMethods, kJump } kind;
    u32 to, words, subchannel, step;
};
Header header(u32 v, u32 at) {
    if ((v & 0xE0000003) == 0x20000000) return {Header::kJump, v & 0x1FFFFFFC, 0, 0, 0};
    if ((v & 3) == 1) return {Header::kJump, v & 0xFFFFFFFC, 0, 0, 0};
    // The console stopped at the second one of a run: the chip comes back, but still believes that it is away (docs/renderer.md)
    if ((v & 3) == 2) throw Fault(text("a call, %08x at %08x: the chip can't take two of them", v, at));
    if ((v & 0xA0030003) || !(v >> 18 & 0x7FF)) throw Fault(text("the push buffer has %08x at %08x, which isn't a header", v, at));
    return {Header::kMethods, v & 0x1FFC, v >> 18 & 0x7FF, v >> 13 & 7, v & 0x40000000 ? 0u : 4u};
}
}  // namespace

void Gpu::look() {
    if (running_) return;
    if (seen_ == get_ && get_ != put_) held_since_ = m_.now;
    while (seen_ != put_ && !flip_seen_) {
        const Header h = header(word(seen_), seen_);
        if (h.kind != Header::kMethods) {
            seen_ = h.to;
            continue;
        }
        const u32 at = seen_ + 4;
        seen_ = at + h.words * 4;
        work_.words += h.words + 1;
        if (h.subchannel) continue;
        for (u32 i = 0, method = h.to; i < h.words; ++i, method += h.step) {
            const u32 v = word(at + 4 * i);
            if (method == 0x17FC && !v) ++work_.draws;
            if (method == 0x17D0) work_.counts = true;
            if (method == 0x0210) {
                if (v != seen_surface_ && !after_flip_) work_.copies = true;
                seen_surface_ = v;
                after_flip_ = false;
            }
            if (method == 0x0130) flip_seen_ = after_flip_ = true;
        }
    }
    if (seen_ == get_) return;
    const u64 cost = ns_word * work_.words + ns_draw * work_.draws;
    const u32 held = seen_ > get_ ? seen_ - get_ : 0;
    if (flip_seen_ || urgent_ || held > kFullEnough || m_.now >= held_since_ + kPatience) {
        work_.whole = flip_seen_;
        running_ = true;
        end_ = seen_;
        start_at(cost + (flip_seen_ ? ns_picture : 0));
    } else if (!deadline_) {
        deadline_ = true;
        m_.after(held_since_ + kPatience - m_.now, [this] {
            deadline_ = false;
            look();
        });
    }
}

void Gpu::asked(u32 time) {
    if (!semaphore_object_ || !get_) return;
    if (static_cast<s32>(m_.load<u32>(semaphore()) - time) >= 0) return;
    urgent_ = true;
    look();
}

void Gpu::start_at(u64 ns) {
    if (!running_) return;
    const u64 mine = ++work_number_;
    m_.after(ns, [this, mine] {
        if (mine == work_number_) run();
    });
}

void Gpu::run() {
    if (stalled_ && flip_read_ == flip_write_) return;
    stalled_ = false;
    if (work_.words) {
        if (work_begins) work_begins(work_);
        work_ = {};
    }
    while (get_ != end_) {
        if (graphics_interrupt_ || !(reg(kGrFifo) & 1)) return;  // write() goes on
        if (!one()) return;
    }
    running_ = flip_seen_ = urgent_ = false;
    look();
}

bool Gpu::one() {
    if (get_ == mark_) library_done = true;
    const Header h = header(word(get_), get_);
    if (reads) reads(get_, 4 + (h.kind == Header::kMethods ? h.words * 4 : 0), "words");
    if (h.kind != Header::kMethods) {
        get_ = h.to;
        return true;
    }
    const u32 at = get_ + 4;
    get_ = at + h.words * 4;
    words_run += h.words + 1;
    for (u32 i = 0, method_at = h.to; i < h.words; ++i, method_at += h.step) {
        const u32 v = word(at + 4 * i);
        if (h.subchannel == 5 && method_at == 0x310) m_.store<u32>(kRegisters + kPattern, v);  // half of a fence
        else if (method_at == 0) continue;  // an object for the subchannel
        else if (h.subchannel) {
            // Direct3D sets its 2D objects up when it starts. Any drawing with them is news to this model.
            if (method_at < 0x180 || (method_at >= 0x200 && method_at != 0x2FC)) {
                throw Fault(text("method %04x of subchannel %u, which nothing here knows", method_at, h.subchannel));
            }
        } else three_d(method_at, v);
    }
    return !stalled_ && !graphics_interrupt_;
}

// An object of the kind Direct3D makes for memory, found by its name as the chip does: 8 bytes an entry, name and place.
// Where the memory object with that number begins
u32 Gpu::object(u32 handle, const char* what) const {
    const u32 table = kInstances + ((reg(kHashTable) >> 4 & 0x1F) << 12);
    for (u32 at = table; at < table + 0x1000; at += 8) {
        if (reg(at) != handle || !handle) continue;
        const u32 object = kInstances + ((reg(at + 4) & 0xFFFF) << 4);
        return 0x80000000 + ((reg(object + 8) & 0xFFFFF000) | reg(object) >> 20);
    }
    throw Fault(text("the memory object for %s isn't in the chip's table", what));
}
u32 Gpu::semaphore() const { return object(semaphore_object_, "the fences") + semaphore_offset_; }

void Gpu::three_d(u32 at, u32 v) {
    switch (at) {
        case 0x0100:                           // NO_OPERATION with a number calls the program
            if (!v) break;
            graphics_interrupt_ = 1 << 20;
            m_.store<u32>(kRegisters + kGrSource, 1);
            m_.store<u32>(kRegisters + kTrappedMethod, at);
            m_.store<u32>(kRegisters + kTrappedData, v);
            if ((v & 31) == 1) {
                ++flips;
                if (flipped) flipped(surface_);
            }
            raise();
            return;
        case 0x0120: flip_read_ = v; break;
        case 0x0124: flip_write_ = v; break;
        case 0x0128: flip_modulo_ = std::max(v, 1u); break;
        case 0x012C: flip_write_ = (flip_write_ + 1) % flip_modulo_; break;
        case 0x0130: stalled_ = flip_read_ == flip_write_; break;
        case 0x01A4: semaphore_object_ = v; break;
        case 0x01A8: report_object_ = v; break;
        case 0x0210: surface_ = v; break;
        case 0x17D0: {                         // GET_REPORT: when, how many, and that it is there
            const u32 to = object(report_object_, "the reports") + (v & 0xFFFFFF);
            m_.store<u32>(to, static_cast<u32>(m_.now)), m_.store<u32>(to + 4, static_cast<u32>(m_.now >> 32));
            m_.store<u32>(to + 8, counted ? counted() : 0), m_.store<u32>(to + 12, 0);
            break;
        }
        case 0x1D6C: semaphore_offset_ = v; break;
        case 0x1D70: m_.store<u32>(semaphore(), v); break;
        case 0x1D8C: m_.store<u32>(kRegisters + kDepthClear, v); break;
        case 0x1D90: m_.store<u32>(kRegisters + kColorClear, v); break;
    }
    if (method) method(at, v);
}

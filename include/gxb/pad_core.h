// What src/hw/pad.cpp decides, without a console: which ports have a pad, dead zones, thresholds, when to send rumble. Shared with
// tests/input/. Everyone else uses gxb/pad.h.
//
// `Usb` is the driver: src/hw/pad.cpp has the real one, the tests a made-up one. Only open() and close() may wait.
//   uint32_t ports()                      a bit for each port with a pad in it
//   bool open(int port, bool control, bool again)   again: the same pad, only to send another way. control: see Motors
//   void close(int port)                  after this nobody writes to what send() used, also when no answer ever came
//   bool read(int port, RawPad& out)      false: no answer
//   bool motors_busy(int port)            the last send() isn't done
//   uint32_t motor_error(int port)        it is done: 0, or what went wrong
//   void send(int port, uint16_t speed)
//   uint32_t now_ms()
//   void note(int port, const char* what)
//   void motor_note(int port, const Motors& motors, const char* what, bool news)   news: not the same as the last time
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "gxb/pad.h"

namespace gxb::core {

struct RawPad {
    uint16_t buttons;
    uint8_t pressure[8];
    int16_t stick[4];  // left x, left y, right x, right y
};

// Buttons rest at 0 but a neighbor can push them to 30 (XINPUT_GAMEPAD_MAX_CROSSTALK), so letting go is above that. Triggers
// are pulled by accident more easily.
constexpr uint8_t kPress = 48, kRelease = 32, kTriggerPress = 64, kTriggerRelease = 40;
constexpr int kDeadZone = 7849;       // of 32767, Microsoft's advice for the left stick
constexpr int kFirstReach = 22000;    // a stick counts as pushed all the way here until it was seen going further
constexpr int kFailedReads = 6;       // so many reads in a row without an answer mean unplugged: 100 ms
constexpr int kFailedSends = 10;      // so many in a row, and the other way is tried, then only one a second
constexpr uint32_t kSendMs = 100;     // a pad answers in 20. A send that takes longer counts as lost
constexpr uint32_t kRetryMs = 1000;
constexpr uint32_t kNoMotors = 50;    // ERROR_NOT_SUPPORTED: the pad says itself that it takes nothing
constexpr uint32_t kQuitMs = 333;

// Rumble goes to a pad by its interrupt pipe or by its control pipe. Every Xbox game used the first, and some pads by other makers
// only listen there. Others have no such pipe: then the library takes the control pipe by itself.
struct Motors {
    bool control = false;
    bool waiting = false;     // for the answer to the last send
    bool late = false;        // for longer than kSendMs
    bool none = false;        // the pad has no motors
    bool tried = false;       // a send with a speed above 0 got a result
    int failed = 0;           // in a row
    int sent = -1;            // the speed the pad was last told. -1: unknown, also at first, because a pad that only stopped
                              // answering, or that comes from another program, may still be shaking
    uint32_t sent_at = 0, took = 0, error = 0, last = ~0u;  // last: the result that was noted last
    uint32_t sends = 0, good = 0;
};

// How far this very stick goes in each of the four directions. Worn and third-party sticks stop well before 32767, and not
// at the same place on both sides, so the end is learned from the pad, from two reads in a row to ignore a spike.
class Stick {
public:
    void reset() { *this = Stick(); }

    void read(int x, int y, int dead_zone, float& out_x, float& out_y) {
        float nx = axis(0, x), ny = axis(1, y);
        float raw = sqrtf(static_cast<float>(x) * x + static_cast<float>(y) * y);
        out_x = out_y = 0.0f;
        if (raw <= dead_zone) return;
        float length = sqrtf(nx * nx + ny * ny);
        float dead = dead_zone * length / raw;  // the dead zone is about the center's wear, so it doesn't scale with the reach
        float wanted = dead < 1.0f ? (length - dead) / (1.0f - dead) : 1.0f;
        if (wanted > 1.0f) wanted = 1.0f;
        // The direction is the stick's own. Taken from nx and ny it would bend while one side's end isn't known yet.
        out_x = x / raw * wanted;
        out_y = y / raw * wanted;
    }

private:
    float axis(int which, int value) {
        int side = value < 0, size = side ? -value : value;
        int before = last_[which] < 0 ? (side ? -last_[which] : 0) : (side ? 0 : last_[which]);
        last_[which] = value;
        int sure = size < before ? size : before;
        if (sure > reach_[which][side]) reach_[which][side] = sure;
        // 5% short of the furthest, so that a full push is a full push every time.
        float end = reach_[which][side] * 0.95f;
        return value / (end > kFirstReach ? end : kFirstReach);
    }

    int reach_[2][2] = {};
    int last_[2] = {};
};

template <class Usb>
class Pads {
public:
    explicit Pads(Usb& usb) : usb_(usb) {}

    void poll() {
        uint32_t present = usb_.ports();
        for (int i = 0; i < GXB_PADS; ++i) {
            Port& port = ports_[i];
            if (port.open && !(present >> i & 1)) lose(i);
            if (!port.open && (present >> i & 1)) {
                // The interrupt pipe can be refused when a hub is full: every fourth try does without.
                port.motors.control = ++port.opens % 4 == 0;
                port.open = usb_.open(i, port.motors.control, false);
            }
            if (port.open) read(i);
            if (port.open) motors(i, true);
        }
        watch_quit();
    }

    const GxbPad& pad(int i) const { return ports_[i & 3].pad; }
    bool quit() const { return quit_; }
    // Half of the quit buttons, both triggers of one pad. A softmod that knows these buttons too resets the console inside of the read
    // that finds them all, so this is the last that we ever see.
    bool triggers() const {
        constexpr uint32_t both = GXB_PAD_L | GXB_PAD_R;
        for (const Port& port : ports_) {
            if ((port.pad.held & both) == both) return true;
        }
        return false;
    }

    void rumble(int i, int percent) {
        if (!stopped_ && ports_[i & 3].pad.connected) ports_[i & 3].wanted = clamp(percent);
    }
    void strength(int percent) { strength_ = clamp(percent); }
    void dead_zone(int percent) { dead_zone_ = clamp(percent) * 32767 / 100; }

    const Motors& motors_of(int i) const { return ports_[i & 3].motors; }

    // Sends the other way from now on. Waits for the pad. Not while the control pipe is stuck: opening asks the pad something there.
    bool other_way(int i) {
        Port& port = ports_[i & 3];
        if (!port.open || (port.motors.control && port.motors.late)) return false;
        const bool control = !port.motors.control;
        usb_.close(i);
        port.motors = Motors();
        port.motors.control = control;
        port.open = usb_.open(i, control, true);
        if (!port.open) usb_.note(i, "can't be opened again"), forget(i);
        return port.open;
    }

    // Motors off, whatever is asked from now on. True once every pad has heard it.
    bool stop_motors() {
        stopped_ = true;
        bool quiet = true;
        for (int i = 0; i < GXB_PADS; ++i) {
            ports_[i].wanted = 0;
            if (!ports_[i].open) continue;
            motors(i, false);
            quiet = quiet && !ports_[i].motors.waiting;
        }
        return quiet;
    }

    // The quit buttons, read here and now without touching the snapshot.
    bool quit_held_now() {
        for (int i = 0; i < GXB_PADS; ++i) {
            RawPad raw;
            if (!ports_[i].open || !usb_.read(i, raw)) continue;
            if ((buttons(raw, 0) & GXB_PAD_QUIT) == GXB_PAD_QUIT) return true;
        }
        return false;
    }

private:
    struct Port {
        GxbPad pad = {};
        Stick left, right;
        bool open = false;
        int failed_reads = 0, opens = 0;
        int wanted = 0;  // percent
        Motors motors;
    };

    static int clamp(int percent) { return percent < 0 ? 0 : percent > 100 ? 100 : percent; }

    static uint32_t buttons(const RawPad& raw, uint32_t before) {
        uint32_t held = raw.buttons & 0xFFu;
        for (int i = 0; i < 8; ++i) {
            uint32_t bit = static_cast<uint32_t>(GXB_PAD_A) << i;
            bool trigger = i >= 6;
            int limit = before & bit ? (trigger ? kTriggerRelease : kRelease) : (trigger ? kTriggerPress : kPress);
            if (raw.pressure[i] >= limit) held |= bit;
        }
        return held;
    }

    void read(int i) {
        Port& port = ports_[i];
        RawPad raw;
        if (!usb_.read(i, raw)) {
            // Until then the last snapshot stays: one lost answer must not make Mario stumble.
            if (++port.failed_reads >= kFailedReads) lose(i);
            return;
        }
        port.failed_reads = 0;
        GxbPad& pad = port.pad;
        if (!pad.connected) {
            pad.connected = 1;
            ++pad.times;
            usb_.note(i, "plugged in");
        }
        pad.held = buttons(raw, pad.held);
        memcpy(pad.pressure, raw.pressure, sizeof pad.pressure);
        port.left.read(raw.stick[0], raw.stick[1], dead_zone_, pad.lx, pad.ly);
        port.right.read(raw.stick[2], raw.stick[3], dead_zone_, pad.rx, pad.ry);
    }

    void lose(int i) {
        Port& port = ports_[i];
        if (port.pad.connected) usb_.note(i, port.failed_reads ? "stopped answering" : "unplugged");
        usb_.close(i);
        forget(i);
    }

    void forget(int i) {
        Port& port = ports_[i];
        uint32_t times = port.pad.times;
        port = Port();
        port.pad.times = times;
    }

    void motors(int i, bool may_wait) {
        Port& port = ports_[i];
        Motors& m = port.motors;
        const uint32_t now = usb_.now_ms();
        if (usb_.motors_busy(i)) {
            // What was sent still belongs to the library, so nothing else can be sent until the pad answers or is closed.
            if (!m.waiting || now - m.sent_at < kSendMs) return;
            if (!m.late) m.late = true, result(i, now, "no answer yet", ~1u);
            if (!m.control && may_wait) usb_.motor_note(i, m, "trying the control pipe", true), other_way(i);
            return;
        }
        if (m.waiting) {
            m.waiting = false;
            m.error = usb_.motor_error(i);
            result(i, now, m.error == kNoMotors ? "this pad has no motors" : m.error ? "failed" : m.late ? "answered late" : "ok", m.error);
            m.late = false;
            if (m.error) {
                m.sent = -1;  // send it again, above all a stop
                m.none = m.error == kNoMotors;
                if (++m.failed == kFailedSends) {
                    if (!m.control && may_wait && !m.none) {
                        usb_.motor_note(i, m, "failed ten times, trying the control pipe", true);
                        other_way(i);
                        return;
                    }
                    usb_.motor_note(i, m, "failed ten times, from now on one try a second", true);
                }
            } else {
                m.failed = 0, ++m.good;
            }
        }
        if (m.none || (m.failed >= kFailedSends && now - m.sent_at < kRetryMs)) return;
        const int speed = port.wanted * strength_ * 65535 / 10000;
        if (speed == m.sent) return;
        m.sent = speed;
        m.sent_at = now;
        m.waiting = true;
        ++m.sends;
        usb_.send(i, static_cast<uint16_t>(speed));
    }

    // The first of its kind is news, and the first one that should be felt.
    void result(int i, uint32_t now, const char* what, uint32_t code) {
        Motors& m = ports_[i].motors;
        m.took = now - m.sent_at;
        const bool felt = m.sent > 0 && !m.tried;
        m.tried = m.tried || felt;
        usb_.motor_note(i, m, what, felt || code != m.last);
        m.last = code;
    }

    void watch_quit() {
        bool held = false;
        for (const Port& port : ports_) held = held || (port.pad.held & GXB_PAD_QUIT) == GXB_PAD_QUIT;
        if (!held) {
            quit_ = quit_waiting_ = false;
            return;
        }
        uint32_t now = usb_.now_ms();
        if (!quit_waiting_) quit_since_ = now;
        quit_waiting_ = true;
        if (now - quit_since_ >= kQuitMs) quit_ = true;
    }

    Usb& usb_;
    Port ports_[GXB_PADS];
    int strength_ = 100, dead_zone_ = kDeadZone;
    bool stopped_ = false, quit_ = false, quit_waiting_ = false;
    uint32_t quit_since_ = 0;
};

}  // namespace gxb::core

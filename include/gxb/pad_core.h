// What src/hw/pad.cpp decides, without a console: which ports have a pad, dead zones, thresholds, when to send rumble. Shared with
// tests/input/. Everyone else uses gxb/pad.h.
//
// `Usb` is the driver: src/hw/pad.cpp has the real one, the tests a made-up one. Only open() and close() may wait.
//   uint32_t ports()                      a bit for each port with a pad in it
//   bool open(int port), void close(int port)
//   bool read(int port, RawPad& out)      false: no answer
//   bool motors_busy(int port)            the last send() isn't done
//   bool motors_failed(int port)          it is done, and didn't work
//   void send(int port, uint16_t speed)
//   uint32_t now_ms()
//   void note(int port, const char* what)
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
constexpr int kFailedSends = 10;      // then this pad's motors are left alone: some pads have none
constexpr uint32_t kQuitMs = 333;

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
            if (!port.open && (present >> i & 1)) port.open = usb_.open(i);
            if (port.open) read(i);
            if (port.open) motors(i);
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

    // Motors off, whatever is asked from now on. True once every pad has heard it.
    bool stop_motors() {
        stopped_ = true;
        bool quiet = true;
        for (int i = 0; i < GXB_PADS; ++i) {
            ports_[i].wanted = 0;
            if (!ports_[i].open) continue;
            motors(i);
            quiet = quiet && !ports_[i].waiting;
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
        int failed_reads = 0, failed_sends = 0;
        int wanted = 0;  // percent
        int sent = -1;   // the speed the pad was last told. -1: unknown, also at first, because a pad that only stopped
                         // answering, or that comes from another program, may still be shaking
        bool waiting = false;  // for the answer to that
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
        uint32_t times = port.pad.times;
        port = Port();
        port.pad.times = times;
    }

    void motors(int i) {
        Port& port = ports_[i];
        if (port.failed_sends >= kFailedSends || usb_.motors_busy(i)) return;
        if (port.waiting) {
            port.waiting = false;
            bool failed = usb_.motors_failed(i);
            port.failed_sends = failed ? port.failed_sends + 1 : 0;
            if (failed) port.sent = -1;  // send it again, above all a stop
            if (port.failed_sends >= kFailedSends) return;
        }
        int speed = port.wanted * strength_ * 65535 / 10000;
        if (speed == port.sent) return;
        usb_.send(i, static_cast<uint16_t>(speed));
        port.sent = speed;
        port.waiting = true;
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

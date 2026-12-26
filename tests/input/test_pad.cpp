// What src/hw/pad.cpp decides (gxb/pad_core.h), on made-up controllers: random plugs, reads that fail, slow motors, worn sticks.
#include "gxb/pad_core.h"

#include <cstdio>
#include <cstdlib>
#include <new>
#include <random>

#define CHECK(what) \
    do { \
        if (!(what)) std::printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #what), std::exit(1); \
    } while (0)

// Reading a pad may not allocate.
void* operator new(std::size_t) { std::abort(); }
void operator delete(void*) noexcept {}

using namespace gxb::core;

namespace {

std::mt19937 rng(1);
int pick(int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); }

// Four ports the way RXDK behaves: a handle dies with its pad, also when a new pad is in the port at once.
struct FakeUsb {
    struct Port {
        bool present = false, open = false, dead = false;
        bool refuses[2] = {}, mute[2] = {};  // by the interrupt pipe, by the control pipe
        uint32_t says = 1117;                // the error of one that refuses
        int slow = 0;                        // polls that each answer takes longer
        bool control = false;
        RawPad raw = {};
        int silent = 0;             // reads that get no answer
        int pending = 0;            // polls until the last send() is done
        bool failed = false;
        int next = 0, motor = 0;
    } port[GXB_PADS];
    uint32_t clock = 5;
    int opens = 0, closes = 0, sends = 0, refuse_open = 0, news = 0;
    bool full = false;  // no room for an interrupt pipe
    const char* said = "";

    bool steady = false;  // nothing fails by chance

    void plug(int i) { port[i].present = true, port[i].motor = 0, port[i].raw = {}; }
    void pull(int i) {
        port[i].present = false, port[i].motor = 0;
        if (port[i].open) port[i].dead = true;
        if (port[i].pending) port[i].pending = 0, port[i].failed = true;
    }
    void step() {
        for (Port& p : port) {
            if (p.pending && !p.mute[p.control] && !--p.pending) {
                p.failed = p.refuses[p.control] || (!steady && pick(20) == 0);
                if (!p.failed) p.motor = p.next;
            }
        }
        clock += 16;
    }

    uint32_t ports() {
        uint32_t mask = 0;
        for (int i = 0; i < GXB_PADS; ++i) mask |= static_cast<uint32_t>(port[i].present) << i;
        return mask;
    }
    bool open(int i, bool control, bool) {
        CHECK(!port[i].open);
        if (full && !control) return false;
        port[i].control = control;
        if (refuse_open && refuse_open--) return false;
        ++opens;
        port[i].open = true, port[i].dead = false, port[i].failed = false;
        return true;
    }
    void close(int i) {
        CHECK(port[i].open);
        ++closes;
        port[i].open = false, port[i].pending = 0;
    }
    bool read(int i, RawPad& out) {
        CHECK(port[i].open);
        if (port[i].dead) return false;
        if (port[i].silent) return --port[i].silent, false;
        out = port[i].raw;
        return true;
    }
    bool motors_busy(int i) { return port[i].pending > 0; }
    uint32_t motor_error(int i) { return port[i].failed ? port[i].says : 0; }
    void send(int i, uint16_t speed) {
        CHECK(port[i].open && !port[i].pending);
        ++sends;
        port[i].next = speed;
        port[i].pending = port[i].dead ? 0 : 1 + pick(3) + port[i].slow;
        port[i].failed = port[i].dead;
    }
    uint32_t now_ms() { return clock; }
    void note(int, const char*) {}
    void motor_note(int, const Motors&, const char* what, bool is_news) { said = what, news += is_news; }
};

struct Rig {
    FakeUsb usb;
    Pads<FakeUsb> pads{usb};
    void poll(int times = 1) {
        while (times--) usb.step(), pads.poll();
    }
};

void plugs() {
    Rig r;
    r.usb.plug(2);  // there at power-on, but the first polls don't see it yet
    r.usb.refuse_open = 2;
    r.poll(2);
    CHECK(!r.pads.pad(2).connected);
    r.poll();
    CHECK(r.pads.pad(2).connected && r.pads.pad(2).times == 1);

    r.usb.port[2].raw.buttons = GXB_PAD_START;
    r.poll();
    r.usb.port[2].silent = kFailedReads - 1;  // a short silence isn't an unplug, and nothing is let go
    r.poll(kFailedReads - 1);
    CHECK(r.pads.pad(2).connected && r.pads.pad(2).held == GXB_PAD_START);
    r.poll();
    CHECK(r.pads.pad(2).connected && r.usb.closes == 0);
    r.usb.port[2].silent = kFailedReads;
    r.poll(kFailedReads);
    CHECK(!r.pads.pad(2).connected && r.pads.pad(2).held == 0);
    r.poll();
    CHECK(r.pads.pad(2).connected && r.pads.pad(2).times == 2);

    r.usb.pull(2);
    r.poll();
    CHECK(!r.pads.pad(2).connected && r.usb.closes == 2);

    // Swapped between two polls: the port never looked empty.
    r.usb.plug(2);
    r.poll();
    unsigned times = r.pads.pad(2).times;
    r.usb.pull(2), r.usb.plug(2);
    r.poll(kFailedReads + 1);
    CHECK(r.pads.pad(2).connected && r.pads.pad(2).times == times + 1);
}

void buttons() {
    Rig r;
    r.usb.plug(0);
    for (int i = 0; i < 8; ++i) {
        const unsigned bit = static_cast<unsigned>(GXB_PAD_A) << i;
        const int press = i < 6 ? kPress : kTriggerPress, release = i < 6 ? kRelease : kTriggerRelease;
        auto held = [&](int pressure) {
            r.usb.port[0].raw.pressure[i] = static_cast<uint8_t>(pressure);
            r.poll();
            CHECK(r.pads.pad(0).pressure[i] == pressure);
            return r.pads.pad(0).held == bit;
        };
        CHECK(!held(30) && !held(press - 1) && held(press) && held(release) && !held(release - 1) && !held(press - 1));
        CHECK(held(255) && !held(0));
    }
}

void sticks() {
    // A stick that ends early and unevenly, off center, with a little noise.
    for (int reach = 23200; reach <= 32767; reach += 1100) {
        Stick stick;
        float x, y;
        for (int turn = 0; turn < 3; ++turn) {
            for (int degree = 0; degree < 360; degree += 2) {
                float angle = degree * 3.14159265f / 180, right = degree < 90 || degree > 270 ? 1.0f : 0.95f;
                int raw_x = static_cast<int>(cosf(angle) * reach * right) + pick(200) - 100, raw_y = static_cast<int>(sinf(angle) * reach);
                stick.read(raw_x < -32768 ? -32768 : raw_x > 32767 ? 32767 : raw_x, raw_y, kDeadZone, x, y);
                float length = sqrtf(x * x + y * y);
                CHECK(length <= 1.0001f);
                if (turn) CHECK(length > 0.995f);  // full speed all around, once each side was used
                CHECK(fabsf(x - cosf(angle)) < 0.09f && fabsf(y - sinf(angle)) < 0.09f);
            }
        }
        stick.read(6000, -3000, kDeadZone, x, y);  // resting off center
        CHECK(x == 0 && y == 0);
        // From the dead zone outward: starts at zero, never goes back.
        float before = 0;
        for (int raw = kDeadZone; raw <= reach; raw += 50) {
            stick.read(0, raw, kDeadZone, x, y);
            CHECK(x == 0 && y >= before && y - before < 0.01f);
            before = y;
        }
        CHECK(before == 1.0f);
    }
    // One wild value doesn't change what a full push is.
    Stick stick;
    float x, y;
    for (int i = 0; i < 3; ++i) stick.read(25000, 0, kDeadZone, x, y);
    stick.read(-32768, 32767, kDeadZone, x, y);
    stick.read(32767, 0, kDeadZone, x, y);
    stick.read(25000, 0, kDeadZone, x, y);
    CHECK(x == 1.0f);
}

void rumble() {
    Rig r;
    r.usb.plug(1);
    r.pads.rumble(1, 100);  // no pad yet: forgotten
    r.poll(20);
    CHECK(r.usb.port[1].motor == 0 && r.usb.sends <= 3);  // told to be quiet, more than once only if that failed
    r.pads.rumble(1, 100);
    r.poll(20);
    CHECK(r.usb.port[1].motor == 65535);
    r.pads.strength(50);
    r.poll(20);
    CHECK(r.usb.port[1].motor == 65535 / 2);
    int sends = r.usb.sends;
    r.poll(50);
    CHECK(r.usb.sends == sends);  // nothing is sent while nothing changes
    r.usb.pull(1), r.poll(), r.usb.plug(1), r.poll(20);
    CHECK(r.usb.port[1].motor == 0);  // a new pad doesn't start shaking

    // It says no every time: asked ten times each way, then once a second
    r.usb.port[1].refuses[0] = r.usb.port[1].refuses[1] = true;
    r.pads.rumble(1, 100);
    sends = r.usb.sends;
    r.poll(200);
    CHECK(r.usb.sends - sends >= 2 * kFailedSends && r.usb.sends - sends <= 2 * kFailedSends + 4);

    r.usb.pull(1), r.poll(), r.usb.plug(1), r.usb.port[1].refuses[0] = r.usb.port[1].refuses[1] = false, r.poll();
    r.pads.strength(100), r.pads.rumble(1, 100), r.poll(20);
    CHECK(r.usb.port[1].motor == 65535);
    int tries = 0;
    while (!r.pads.stop_motors() && ++tries < 50) r.usb.step();
    CHECK(tries < 50 && r.usb.port[1].motor == 0);
    r.pads.rumble(1, 100), r.poll(20);
    CHECK(r.usb.port[1].motor == 0);
}

// Pads as other makers build them.
void hard_motors() {
    auto rig = [](Rig& r) {
        r.usb.steady = true;
        r.usb.plug(0), r.poll(20);
        r.usb.port[0].raw.buttons = GXB_PAD_START, r.poll();
        r.pads.rumble(0, 100);
    };
    auto pad_is_there = [](Rig& r) { return r.pads.pad(0).connected && r.pads.pad(0).times == 1 && r.pads.pad(0).held == GXB_PAD_START; };
    {   // never answers by the interrupt pipe
        Rig r;
        r.usb.port[0].mute[0] = true;
        rig(r);
        r.poll(20);
        CHECK(r.usb.port[0].control && r.usb.port[0].motor == 65535 && pad_is_there(r) && r.usb.opens == 2);
    }
    {   // never answers at all: one send each way and no more opening, buttons go on, and leaving doesn't wait for ever
        Rig r;
        r.usb.port[0].mute[0] = r.usb.port[0].mute[1] = true;
        rig(r);
        r.poll(1000);
        CHECK(r.usb.sends == 2 && r.usb.opens == 2 && pad_is_there(r) && r.pads.motors_of(0).late && r.usb.news <= 4);
        CHECK(!r.pads.other_way(0) && r.usb.opens == 2 && !r.pads.stop_motors());
        r.usb.port[0].mute[1] = false;  // it does after all
        r.poll(10);
        CHECK(!r.pads.motors_of(0).late && r.usb.port[0].motor == 0);
        r.usb.pull(0), r.poll();
        CHECK(!r.pads.pad(0).connected);
    }
    {   // says no by the interrupt pipe only
        Rig r;
        r.usb.port[0].refuses[0] = true;
        rig(r);
        r.poll(60);
        CHECK(r.usb.port[0].control && r.usb.port[0].motor == 65535 && pad_is_there(r));
    }
    {   // says no while it starts, both ways, and works a little later
        Rig r;
        r.usb.port[0].refuses[0] = r.usb.port[0].refuses[1] = true;
        rig(r);
        r.poll(300);
        CHECK(r.usb.port[0].motor == 0 && r.usb.news <= 8);
        r.usb.port[0].refuses[1] = false;
        r.poll(70);
        CHECK(r.usb.port[0].motor == 65535 && pad_is_there(r));
        r.pads.rumble(0, 0), r.poll(8);
        CHECK(r.usb.port[0].motor == 0);
    }
    {   // answers late, by both pipes, but does
        Rig r;
        r.usb.port[0].slow = 12;
        rig(r);
        r.poll(60);
        CHECK(r.usb.port[0].control && r.usb.port[0].motor == 65535 && pad_is_there(r));
        r.pads.rumble(0, 0), r.poll(40);
        CHECK(r.usb.port[0].motor == 0 && r.usb.opens == 2);
    }
    {   // has no motors: asked once
        Rig r;
        r.usb.port[0].refuses[0] = r.usb.port[0].refuses[1] = true, r.usb.port[0].says = kNoMotors;
        rig(r);
        r.poll(300);
        CHECK(r.usb.sends == 1 && r.usb.opens == 1 && r.pads.motors_of(0).none && pad_is_there(r));
        CHECK(r.pads.stop_motors());
    }
    {   // the interrupt pipe can't be opened
        Rig r;
        r.usb.full = true;
        rig(r);
        r.poll(10);
        CHECK(r.usb.port[0].control && r.usb.port[0].motor == 65535 && pad_is_there(r));
    }
    {   // after a crash nothing is opened or closed, also with a pad that hangs
        Rig r;
        r.usb.port[0].mute[0] = true;
        r.usb.plug(0), r.poll(1);
        for (int i = 0; i < 50; ++i) r.usb.step(), r.pads.stop_motors();
        CHECK(r.usb.opens == 1 && r.usb.closes == 0);
    }
    {   // pulled while it is opened the other way
        Rig r;
        r.usb.port[0].mute[0] = true;
        rig(r);
        r.usb.refuse_open = 1;
        r.poll(10);
        CHECK(r.usb.opens - r.usb.closes == 1);
        r.usb.pull(0), r.poll(2);
        CHECK(!r.pads.pad(0).connected && r.usb.opens == r.usb.closes);
    }
}

void quit() {
    Rig r;
    r.usb.plug(0), r.usb.plug(3);
    RawPad& raw = r.usb.port[3].raw;
    raw.buttons = GXB_PAD_BACK, raw.pressure[4] = raw.pressure[6] = 255;
    r.usb.port[0].raw.pressure[7] = 255;  // three on one pad and one on another isn't it
    r.poll(100);
    CHECK(!r.pads.quit() && !r.pads.quit_held_now() && !r.pads.triggers());
    raw.pressure[7] = 255;
    r.poll(15);
    CHECK(!r.pads.quit() && r.pads.quit_held_now() && r.pads.triggers());
    raw.pressure[7] = 0, r.poll(), raw.pressure[7] = 255;  // let go for a moment: starts over
    r.poll(15);
    CHECK(!r.pads.quit());
    r.poll(10);
    CHECK(r.pads.quit());
    raw.buttons = 0, raw.pressure[4] = 0, r.poll();
    CHECK(!r.pads.quit() && r.pads.triggers());
    r.usb.pull(3), r.poll();
    CHECK(!r.pads.quit() && !r.pads.quit_held_now() && !r.pads.triggers());
}

// Anything at all, checked against a plain model of the same rules.
void random_play() {
    Rig r;
    struct Model {
        int silent = 0, wait = 0, wanted = 0;
        bool live = false;
        unsigned held = 0;
    } model[GXB_PADS];
    long plugged = 0;
    for (int step = 0; step < 300000; ++step) {
        for (int i = 0; i < GXB_PADS; ++i) {
            FakeUsb::Port& port = r.usb.port[i];
            Model& m = model[i];
            if (pick(300) == 0) {
                if (port.present) r.usb.pull(i); else r.usb.plug(i);
            } else if (port.present) {
                if (pick(400) == 0) port.silent = pick(12);
                if (pick(4) == 0) port.raw.buttons = static_cast<uint16_t>(rng());  // the unused upper bits too
                if (pick(3) == 0) port.raw.pressure[pick(8)] = static_cast<uint8_t>(rng());
                if (pick(3) == 0) port.raw.stick[pick(4)] = static_cast<int16_t>(rng());
            }
            if (pick(10) == 0) {
                m.wanted = pick(101);
                r.pads.rumble(i, m.wanted);
                if (!m.live) m.wanted = 0;
            }
        }
        bool answers[GXB_PADS];
        for (int i = 0; i < GXB_PADS; ++i) answers[i] = r.usb.port[i].silent == 0;
        r.poll();
        for (int i = 0; i < GXB_PADS; ++i) {
            const FakeUsb::Port& port = r.usb.port[i];
            const GxbPad& pad = r.pads.pad(i);
            Model& m = model[i];
            if (!port.present) {
                m = Model();
            } else if (!answers[i]) {
                if (++m.silent >= kFailedReads) m = Model();
            } else {
                m.live = true, m.silent = 0;
                unsigned held = port.raw.buttons & 0xFFu;
                for (int b = 0; b < 8; ++b) {
                    const unsigned bit = static_cast<unsigned>(GXB_PAD_A) << b;
                    const int p = port.raw.pressure[b];
                    const int press = b < 6 ? kPress : kTriggerPress, release = b < 6 ? kRelease : kTriggerRelease;
                    if (p >= press || (p >= release && (m.held & bit))) held |= bit;
                }
                m.held = held;
            }
            CHECK(pad.connected == m.live && pad.held == m.held);
            CHECK(sqrtf(pad.lx * pad.lx + pad.ly * pad.ly) <= 1.0001f && sqrtf(pad.rx * pad.rx + pad.ry * pad.ry) <= 1.0001f);
            if (!m.live) CHECK(pad.lx == 0 && pad.ly == 0 && pad.rx == 0 && pad.ry == 0 && (port.present || port.motor == 0));
            // Within ten polls the motors do what was asked last.
            const int speed = m.wanted * 65535 / 100;
            m.wait = m.live && port.motor != speed ? m.wait + 1 : 0;
            CHECK(m.wait < 40);
            plugged += m.live;
        }
    }
    CHECK(r.usb.opens > 1000 && r.usb.opens - r.usb.closes <= GXB_PADS && plugged > 100000);
}

}  // namespace

int main() {
    plugs();
    buttons();
    sticks();
    rumble();
    hard_motors();
    quit();
    random_play();
    std::printf("pads: plugs, buttons, sticks, rumble, hard motors, quit, 300000 random steps: ok\n");
}

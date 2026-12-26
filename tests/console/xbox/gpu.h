// SPDX-License-Identifier: GPL-3.0-only
//
// The graphics chip as Direct3D's library sees it (card H02): its registers, the push buffer, fences, flips, and the two interrupts,
// vertical blank and software method. The library's own code starts it, as on a console; nothing of it is replaced.
// What the methods mean and draw is somebody else's work: see `method`.
//
// Timing is made up but always the same, and doesn't depend on what is drawn. The chip starts on a picture when all of it is pushed,
// or when the program asks for a fence, needs the room, or lets it wait too long. So whoever draws knows before the first
// draw whether the picture copies the screen.
#pragma once

#include "machine.h"

class Gpu : public Io {
  public:
    explicit Gpu(Machine& m);

    // Called in the push buffer's order. Of the 3D class; anything else than the pattern color, which fences use, is a Fault.
    std::function<void(u32 method, u32 value)> method;
    std::function<void(u32 at, u32 bytes, const char* what)> reads;  // told of the words that it runs
    struct Work {
        bool whole;    // up to the flip
        bool copies;   // draws into something that isn't the screen
        bool counts;   // asks how many pixels passed the depth test
        u32 words, draws;
    };
    std::function<void(const Work&)> work_begins;
    std::function<u32()> counted;  // pixels that passed since CLEAR_REPORT_VALUE
    std::function<void()> blank;  // each vertical blank
    std::function<void(u32 surface)> flipped;  // that picture is ready, and nothing has drawn over it

    u32 blanks = 0, flips = 0;
    u64 words_run = 0;
    u64 ns_word = 10, ns_draw = 2000, ns_picture = 300'000;  // how slow the chip is
    std::function<u64()> blank_ns = [] { return u64{16'683'350}; };

    // Everything pushed so far is Direct3D's, setting itself up. What comes after is the program's.
    void library_is_done() { mark_ = put_; }
    bool library_done = false;

    void asked(u32 time);  // the program looks whether this fence is done, so it won't push more until it is

    std::array<u8, 768> table;  // what the DAC makes of 0 to 255 in red, green and blue. The pictures here are from before it
    u32 reg(u32 offset) const { return m_.load<u32>(0xFD000000 + offset); }

    // Io
    u32 read(u32 at, int bytes) override;
    void write(u32 at, u32 v, int bytes) override;
    u32 port_in(u32 port, int bytes) override;
    void port_out(u32 port, u32 v, int bytes) override;
    u64 cycles() override { return m_.now; }  // one a nanosecond. The game never counts them: only the libraries do

  private:
    void kernel();
    void look();        // at what was pushed, and decides when to run it
    void start_at(u64 ns);
    void run();
    bool one();         // one header with its words. False: the chip has to wait
    void three_d(u32 at, u32 v);
    void raise();
    u32 pending_interrupts() const;
    u32 word(u32 gpu) const { return m_.load<u32>(0x80000000 + gpu); }
    u32 object(u32 handle, const char* what) const;
    u32 semaphore() const;

    Machine& m_;
    u32 get_ = 0, put_ = 0;
    u32 mark_ = ~0u;
    // what look() has seen of it
    u32 seen_ = 0, seen_surface_ = 0;
    bool flip_seen_ = false, after_flip_ = false, urgent_ = false, deadline_ = false;
    Work work_{};
    u64 held_since_ = 0;
    bool running_ = false;
    u32 end_ = 0;       // of the work that runs
    u64 work_number_ = 0;
    // registers with a mind of their own
    u32 graphics_interrupt_ = 0, screen_interrupt_ = 0;
    u32 flip_read_ = 0, flip_write_ = 0, flip_modulo_ = 1;
    bool stalled_ = false;
    u32 semaphore_object_ = 0, semaphore_offset_ = 0, report_object_ = 0;
    u32 surface_ = 0;
    // the kernel's side
    u32 interrupt_ = 0, routine_ = 0, context_ = 0;
    bool interrupt_raised_ = false;
    std::deque<std::array<u32, 3>> dpcs_;
    std::map<u32, std::array<u32, 2>> dpc_routines_;
    Thread* interrupts_ = nullptr;
    u32 wake_ = 0;      // the interrupt thread's event
    u32 table_at_ = 0;
};

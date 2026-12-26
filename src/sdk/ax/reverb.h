// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Wii's effect lines, on the CPU (reverb.cpp). For voices.cpp and ai.cpp, on the audio thread.
#pragma once

// What a channel plays in this step and how much of it goes into the lines. The volumes are the mixer's: 0x10000 would be 1.0.
struct GxbSend {
    unsigned address;               // the wave, in the sample memory
    unsigned place, part;           // where the step begins: sample, and 1/4096 of one
    unsigned pitch;                 // 0x1000 is 1.0
    unsigned loop_start, end;       // in samples, whole blocks
    bool loops;
    unsigned left, right;
    unsigned cutoff;                // in Hz, 0: none
};

void gxbReverbForget(int channel);  // a new note: nothing of the old one's wave is still right
void gxbReverbSend(int channel, const GxbSend& send);  // before the channel moves on
void gxbReverbStep();               // after all channels
void gxbReverbLook(bool lost);      // once for each round
void gxbReverbReport();             // a line in the log every minute, if there was any

struct GxbReverbStats {
    unsigned allowed;   // voices that may have one at a time. 0: it was too expensive
    unsigned restarts;  // how often the chip was somewhere else than it should
    int ahead;          // samples between the chip and what is written; 0: nothing is
};
GxbReverbStats gxbReverbStats();

// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which of the game's samples are in the sample memory (waves.cpp). For voices.cpp, on the audio thread.
#pragma once

enum { kWaveUnknown = -1, kWaveNoRoom = -2 };
// Which wave is at an address of the game's: to be asked once, when the note begins. An address belongs to another file as soon as the
// game has dropped the one that had it, but a note that waits still wants its own wave.
struct WaveKey { unsigned sector, offset, bytes; };  // the file, and the place in it. bytes 0: there is none
WaveKey gxbWaveFind(unsigned address, unsigned bytes);
// Its slot, which then can't be given to another wave until everybody has left it.
// kWaveUnknown: there is no such wave, or it can't be read. kWaveNoRoom: ask again in the next step.
int gxbWaveTake(const WaveKey& wave);
void gxbWaveShare(int slot);  // one more who uses it
void gxbWaveLeave(int slot);

enum WaveState { kWaveComing, kWaveThere, kWaveBroken };
WaveState gxbWaveState(int slot);
unsigned gxbWavePlace(int slot);  // in the sample memory

void gxbWaveWasLate(unsigned steps);
void gxbWaveMissed();

void gxbWavesWork();    // once for each round
void gxbWavesReport();  // a line in the log every minute, if there is anything to tell

// Addresses from here on are places in the sample memory itself. The game's own heap of addresses ends before.
constexpr unsigned kWavePhysical = 0x03800000;

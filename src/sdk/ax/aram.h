// SPDX-License-Identifier: GPL-3.0-or-later
//
// The sample memory, for the other files of this folder. Addresses are offsets, as the game's.
#pragma once

unsigned char* gxbAramBlock();  // where it lies, for gxb_audio_open(). For addresses, not for reading or writing
void gxbAramWrite(unsigned address, const void* from, unsigned bytes);  // not checked
void gxbAramRead(unsigned address, void* to, unsigned bytes);  // the same. Slow: for a block here and there
void gxbAramClear(unsigned address, unsigned bytes);  // silence. Not checked

// The reserved part, GXB_ARAM_RESERVED: 4,096 bytes of silence, then these. 256 are left.
constexpr unsigned kOscillatorPlace = 4096;    // 8 of 144 bytes: voices.cpp
constexpr unsigned kReverbPlace = 5248;        // 2 rings of 128 blocks: reverb.cpp
constexpr unsigned kRemotePlace = 14464;       // 1 ring of 32 blocks: remote.cpp
constexpr unsigned kMoviePlace = 15616;        // 2 rings of 64 blocks: src/sdk/thp/sound.cpp
constexpr unsigned kPlacesEnd = 20224;

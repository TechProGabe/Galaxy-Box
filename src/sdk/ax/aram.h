// SPDX-License-Identifier: GPL-3.0-or-later
//
// The sample memory, for the other files of this folder. Addresses are offsets, as the game's.
#pragma once

unsigned char* gxbAramBlock();  // where it lies, for gxb_audio_open(). For addresses, not for reading or writing
void gxbAramWrite(unsigned address, const void* from, unsigned bytes);  // not checked
void gxbAramClear(unsigned address, unsigned bytes);  // silence. Not checked

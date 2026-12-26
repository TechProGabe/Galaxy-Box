// SPDX-License-Identifier: GPL-3.0-only
//
// What the game's own save classes ask beyond NAND* (port/patches/src/Game/System/). The disc's messages about errors
// speak of the Wii, so the words are ours: text.cpp. The patch of NANDErrorSequence.hpp declares the same two.
#pragma once

// Our text for one of the game's message names, with "_Yes" or "_No" for a button, in the console's language. Null when the
// disc's own is right. The last four names are ours, not on the disc.
//   NAND_02          no room for the first save. Yes quits
//   NAND_07          the save is damaged. Yes deletes it
//   System_Save01    saving
//   System_Save04    go on without saving?
//   System_Save05    deleted
//   GXB_Save         a save failed. Yes tries again
//   GXB_Drive        the drive can't be used at start. Yes tries again
//   GXB_Newer        the save is from a later version. Yes tries again
//   GXB_Older        the newest save was damaged and an older one is used
extern "C" const wchar_t* gxb_save_text(const char* name);

// After a load: the newest copy was damaged, so an older one was read. Asking clears it.
extern "C" bool gxb_save_is_older(void);

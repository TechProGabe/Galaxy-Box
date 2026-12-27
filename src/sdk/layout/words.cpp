// SPDX-License-Identifier: GPL-3.0-or-later
//
// Our own lines in the game's messages (U08): hands a file of messages that the game has loaded to src/port/words.cpp. Only in the Xbox build.
#ifndef GXB_HOST
#include "gxb/words.h"

#include "Game/System/MessageHolder.hpp"
#include "gxb/log.h"
#include "gxb/prompts_game.h"

#include <revolution/sc.h>

void gxbWordsMessages(const MessageData* messages) {
    const MessageInfoBlock* const infos = messages->mInfoBlock;
    GxbMessages of;
    of.texts = reinterpret_cast<u8*>(messages->mDataBlock + 1);
    of.entries = messages->getMessageInfoTool(0);
    of.count = infos->mItemCount, of.size = infos->mItemSize;
    of.find = [](const void* in, const char* name) -> int { return static_cast<const MessageData*>(in)->findMessageIndex(name); };
    of.of = messages;
    const u8 language = SCGetLanguage();
    const unsigned changed = gxb_words(&of, language == SC_LANG_FRENCH ? GXB_WORDS_FRENCH : language == SC_LANG_SPANISH ? GXB_WORDS_SPANISH : GXB_WORDS_ENGLISH);
    if (changed) gxb_log("words: %u messages speak of the pad", changed);
}

void gxbWordsAsked([[maybe_unused]] const MessageData* messages, [[maybe_unused]] int number, [[maybe_unused]] const void* text) {
#if GXB_DEVELOPER
    if (*static_cast<const u16*>(text)) return;
    for (unsigned i = 0; const char* const name = gxb_words_lent(i); ++i)
        if (messages->findMessageIndex(name) == number) gxb_log("words: %s was asked for and is lent out", name);
#endif
}
#endif

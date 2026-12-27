// SPDX-License-Identifier: GPL-3.0-or-later
//
// Xbox controls in the game's own prompts (U07): finds the font's characters, the layouts' pictures and the messages in what the game has
// loaded. src/port/prompts.cpp changes them. Only in the Xbox build.
#ifndef GXB_HOST
#include "gxb/prompts_game.h"

#include "Game/System/MessageHolder.hpp"
#include "gxb/log.h"
#include "gxb/prompts.h"

#include <cstring>
#include <nw4r/ut/ResFont.h>
#include <revolution/tpl.h>

void gxbPromptsFont(const nw4r::ut::ResFont* pictures) {
    int drawn = 0;
    for (unsigned i = 0; const unsigned character = gxb_prompts_char(i); ++i) {
        const u16 code = static_cast<u16>(character);
        if (!pictures->HasGlyph(code)) continue;
        nw4r::ut::Glyph glyph;
        pictures->GetGlyph(&glyph, code);
        drawn += gxb_prompts_glyph(glyph.pTexture, glyph.cellX, glyph.cellY, static_cast<unsigned>(pictures->GetCellWidth()), glyph.height, character);
    }
    gxb_log("prompts: %d characters of the picture font are ours", drawn);
}

void gxbPromptsPicture(const char* file, void* data) {
    if (!data || !strstr(file, ".tpl")) return;
    TPLPalettePtr const pictures = static_cast<TPLPalettePtr>(data);
    TPLBind(pictures);
    const TPLDescriptorPtr first = TPLGet(pictures, 0);
    if (!first->textureHeader || !gxb_prompts_picture(gxb_prompts_name(file), first->textureHeader->data)) return;
#if GXB_DEVELOPER
    gxb_log("prompts: a layout's picture is ours");
#endif
}

void gxbPromptsMessages(const MessageData* messages) {
    unsigned changed = 0;
    for (unsigned i = 0; const char* const name = gxb_prompts_message(i); ++i) {
        const int number = messages->findMessageIndex(name);  // not getMessageDirect(), which would count as asking (gxbWordsAsked())
        if (number < 0 || number >= messages->mInfoBlock->mItemCount) continue;
        changed += gxb_prompts_text(i, reinterpret_cast<uint16_t*>(reinterpret_cast<u8*>(messages->mDataBlock + 1) +
                                                                   *reinterpret_cast<const u32*>(messages->getMessageInfoTool(number))));
    }
    if (changed) gxb_log("prompts: %u pictures in the messages became others", changed);
}
#endif

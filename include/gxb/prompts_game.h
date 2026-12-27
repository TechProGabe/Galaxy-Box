// What the patched game calls when it has loaded something that may show a control (U07). src/sdk/layout/prompts.cpp, gxb/prompts.h.
#pragma once

class MessageData;
namespace nw4r {
    namespace ut {
        class ResFont;
    }
}

void gxbPromptsFont(const nw4r::ut::ResFont* pictures);
void gxbPromptsPicture(const char* file, void* data);  // any file of a layout's archive but the layouts and their animations
void gxbPromptsMessages(const MessageData* messages);
void gxbWordsMessages(const MessageData* messages);  // U08, src/sdk/layout/words.cpp. Before the pictures: it knows a text by them
void gxbWordsAsked(const MessageData* messages, int number, const void* text);  // a developer build says if nobody should have

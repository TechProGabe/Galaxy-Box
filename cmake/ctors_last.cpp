// Linked just after the game's last file: see ctors_first.cpp.
extern "C" [[gnu::constructor, gnu::used]] void gxb_game_ctors_last() { __asm__ volatile("nop; nop"); }

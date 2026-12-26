// Linked just before the game's first file, so its constructor marks where the game's begin (cmake/ctors.cpp). The body only
// keeps the optimizer from dropping an empty constructor, and differs from the one in ctors_last.cpp so they stay two.
extern "C" [[gnu::constructor, gnu::used]] void gxb_game_ctors_first() { __asm__ volatile("nop"); }

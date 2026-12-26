// Linked just before the game's first file, so its constructor marks where the game's begin (cmake/ctors.cpp). The body only
// keeps the optimizer from dropping an empty constructor, and differs from the one in ctors_last.cpp so they stay two.
extern "C" [[gnu::constructor, gnu::used]] void gxb_game_ctors_first() { __asm__ volatile("nop"); }

#if GXB_CRASH_TEST
// The crash test's division, eax by ecx. It is here because here the game's code begins, and only the game may divide by 0.
extern "C" [[gnu::naked, gnu::used]] void gxb_divide_test() { __asm__ volatile("cltd\n\tidivl %ecx\n\tretl"); }
#endif

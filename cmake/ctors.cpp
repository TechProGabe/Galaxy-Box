// Runs constructors, in place of the C library's version, which runs every one before main() and in reverse link order.
//
// The game's must run in link order, as on the Wii: 47 files have one, and some use what an earlier one made. They must
// also wait until the port has set up memory and the pack, and not run at all in a build that doesn't start the game.
// The linker lists all constructors in link order, and two marks tell where the game's are (ctors_first.cpp, ctors_last.cpp).
// Built without LTO, because the compiler adds the call to __main() after LTO.

typedef void (*Constructor)();

extern "C" {
// Made by the linker: one unused word, the constructors, and a null.
extern const Constructor __CTOR_LIST__[];
void gxb_game_ctors_first();
void gxb_game_ctors_last();
void xbox_init_timezone();  // the C library's, from its own __main()

// The compiler makes main() call this first.
void __wrap___main() {
    static bool done;
    if (done) return;
    done = true;
    xbox_init_timezone();
    int count = 0;
    while (__CTOR_LIST__[count + 1]) ++count;
    bool game = false;
    for (int i = count; i > 0; --i) {
        if (__CTOR_LIST__[i] == gxb_game_ctors_last) game = true;
        if (!game) __CTOR_LIST__[i]();
        if (__CTOR_LIST__[i] == gxb_game_ctors_first) game = false;
    }
}

// Call once, right before gxbGameMain().
void gxb_run_game_ctors() {
    const Constructor* next = __CTOR_LIST__ + 1;
    while (*next != gxb_game_ctors_first) ++next;
    while (*++next != gxb_game_ctors_last) (*next)();
}
}

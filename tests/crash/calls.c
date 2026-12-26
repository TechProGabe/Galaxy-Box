/* Real i686 code for test_crash.py: every way to call that the compiler uses, with a crash at the end of the chain.
 * Never run; the test reads its bytes. */
typedef void (*Action)(int);
struct Actor {
    Action* table;
    int data[40];
    Action far_away;
};

extern volatile int sink;
volatile int sink;
__declspec(dllimport) void imported(int);

__attribute__((noinline)) void inner(int x) {
    char block[64];
    for (int i = 0; i < 64; ++i) ((volatile char*)block)[i] = (char)(x + i);
    *(volatile int*)4 = block[x & 63];
    sink = x;
}
__attribute__((noinline)) void unrelated(int x) {
    inner(x + 1);
    sink += x;
}
__attribute__((noinline)) void direct(int x) {
    inner(x * 3);
    ++sink;
}
__attribute__((noinline)) void through_table(struct Actor* actor) {
    actor->table[3](1);
    ++sink;
}
__attribute__((noinline)) void through_field(struct Actor* actor, int i) {
    actor->far_away(2);
    ++sink;
    actor[i].table[i](i);
    ++sink;
}
__attribute__((noinline)) void through_register(Action action) {
    action(3);
    action(4);
    ++sink;
}
__attribute__((noinline)) void through_import(void) {
    imported(5);
    ++sink;
}
/* Ends in a jump, so it is missing from the stack. */
__attribute__((noinline)) void jumps(int x) {
    ++sink;
    direct(x);
}
void entry(struct Actor* actor) {
    jumps(7);
    ++sink;
    through_table(actor);
    through_field(actor, sink);
    through_register(actor->far_away);
    through_import();
    unrelated(sink);
    ++sink;
}
const char build[] __asm__("gxb_build_id=1.2.3 0123456789 test") = "1.2.3 0123456789 test";
const char* keep = build;
void gxb_log(void) { sink = 1; }
void gxb_crash_guard(void) { sink = 2; }
void gxb_fatal(void) { sink = 3; }

// How long the copies, fills and comparisons of src/hw/string.c take on a console, beside what RXDK's do (one byte at a time) and beside the two
// ways ours could do them. Runs only in a build made with GXB_CACHE_TEST=1, once, after the cache-mode test, and writes a table to boot.log;
// nothing in a normal build calls it, so the linker drops it. docs/performance.md, "Copies and fills", says how to read the table.
//
// Memory: 24 KB from the "frame" line, given back at the end.
#include <stdint.h>
#include <string.h>

#include "gxb/clock.h"
#include "gxb/log.h"
#include "gxb/mem.h"

namespace {

constexpr uint32_t kSizes[] = {4, 8, 16, 32, 64, 96, 128, 192, 256, 512, 1024, 4096};
constexpr uint32_t kRoom = 8 * 1024;
constexpr uint32_t kBytes = 512 * 1024;  // that each line of the table moves, or 20,000 calls

typedef uint32_t __attribute__((aligned(1), may_alias)) Word;

// As RXDK's picolibc has them
__attribute__((noinline)) void copy_bytes(uint8_t* d, const uint8_t* s, uint32_t n) { __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory"); }
__attribute__((noinline)) void fill_bytes(uint8_t* d, const uint8_t*, uint32_t n) { __asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(0) : "memory"); }
__attribute__((noinline)) void compare_bytes(uint8_t* d, const uint8_t* s, uint32_t n) {
    __asm__ volatile("repe cmpsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory", "cc");
}
// The two ways between which kLong in string.c chooses. All sizes here are whole words
__attribute__((noinline)) void copy_loop(uint8_t* d, const uint8_t* s, uint32_t n) {
    for (; n; n -= 4, d += 4, s += 4) {
        *reinterpret_cast<Word*>(d) = *reinterpret_cast<const Word*>(s);
        __asm__ volatile("" : : : "memory");  // or the compiler makes a memcpy of it
    }
}
__attribute__((noinline)) void copy_rep(uint8_t* d, const uint8_t* s, uint32_t n) {
    n /= 4;
    __asm__ volatile("rep movsl" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
}
__attribute__((noinline)) void fill_loop(uint8_t* d, const uint8_t*, uint32_t n) {
    for (; n; n -= 4, d += 4) {
        *reinterpret_cast<Word*>(d) = 0;
        __asm__ volatile("" : : : "memory");
    }
}
__attribute__((noinline)) void fill_rep(uint8_t* d, const uint8_t*, uint32_t n) {
    n /= 4;
    __asm__ volatile("rep stosl" : "+D"(d), "+c"(n) : "a"(0) : "memory");
}

using Way = void (*)(uint8_t*, const uint8_t*, uint32_t);

// Called like the others, so that all pay for one call: three words on the stack. memset takes the source's address for its value, which is as good
// as any. Volatile, or the compiler puts its own short copies here.
Way volatile copy_ours = reinterpret_cast<Way>(reinterpret_cast<void*>(memcpy));
Way volatile fill_ours = reinterpret_cast<Way>(reinterpret_cast<void*>(memset));
Way volatile compare_ours = reinterpret_cast<Way>(reinterpret_cast<void*>(memcmp));

// Nanoseconds for a call
unsigned time(Way way, uint8_t* to, const uint8_t* from, uint32_t bytes) {
    const uint32_t calls = kBytes / bytes < 20000 ? kBytes / bytes : 20000;
    for (int i = 0; i < 4; ++i) way(to, from, bytes);  // into the caches
    const unsigned long long start = gxb_time_ns();
    for (uint32_t i = 0; i < calls; ++i) way(to, from, bytes);
    return static_cast<unsigned>((gxb_time_ns() - start) / calls);
}

}  // namespace

extern "C" void gxb_string_test(void) {
    uint8_t* const cached = static_cast<uint8_t*>(gxb_mem_take("frame", "string test", GXB_POOL("frame", 2 * kRoom), 0, GXB_MEM_CACHED));
    uint8_t* const combined = static_cast<uint8_t*>(gxb_mem_take("frame", "string test", GXB_POOL("frame", kRoom), 0, GXB_MEM_COMBINED));
    uint8_t* const other = cached + kRoom;
    memset(cached, 0, 2 * kRoom);
    gxb_log("[string] ns a call: 1 byte at a time as RXDK's, ours, a loop of words, rep of words");
    for (const uint32_t n : kSizes) {
        for (uint32_t off = 0; off < 2; ++off) {  // the source's place in its word
            gxb_log("[string] copy bytes=%u off=%u rxdk=%u ours=%u loop=%u rep=%u", static_cast<unsigned>(n), static_cast<unsigned>(off), time(copy_bytes, cached, other + off, n),
                    time(copy_ours, cached, other + off, n), time(copy_loop, cached, other + off, n), time(copy_rep, cached, other + off, n));
        }
        gxb_log("[string] copy-to-combined bytes=%u rxdk=%u ours=%u loop=%u rep=%u", static_cast<unsigned>(n), time(copy_bytes, combined, other, n),
                time(copy_ours, combined, other, n), time(copy_loop, combined, other, n), time(copy_rep, combined, other, n));
        gxb_log("[string] fill bytes=%u rxdk=%u ours=%u loop=%u rep=%u", static_cast<unsigned>(n), time(fill_bytes, cached, other, n), time(fill_ours, cached, other, n),
                time(fill_loop, cached, other, n), time(fill_rep, cached, other, n));
        memset(cached, 0, 2 * kRoom);
        gxb_log("[string] compare bytes=%u rxdk=%u ours=%u", static_cast<unsigned>(n), time(compare_bytes, cached, other, n), time(compare_ours, cached, other, n));
    }
    gxb_mem_give(combined);
    gxb_mem_give(cached);
    gxb_log("[string] done");
}

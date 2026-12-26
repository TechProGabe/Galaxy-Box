/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Read before every one of the game's sources: its `new` and `delete` get names of their own, so that they end in this test's
 * memory and the test program's own containers don't. */
#ifdef __cplusplus
#ifdef __APPLE__
#define GXB_NAMED(name) __asm__("_gxb_game_" name)
#else
#define GXB_NAMED(name) __asm__("gxb_game_" name)
#endif
void* operator new(__SIZE_TYPE__ size) GXB_NAMED("new");
void* operator new[](__SIZE_TYPE__ size) GXB_NAMED("new_array");
void operator delete(void* memory) noexcept GXB_NAMED("delete");
void operator delete[](void* memory) noexcept GXB_NAMED("delete_array");
#undef GXB_NAMED
#endif

/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Between the two halves of this test. game_side.cpp is compiled like the game, with Petari's headers; the others are ordinary C++.
 * Only plain types cross. */
#ifndef GXB_TESTS_PARTICLE_BRIDGE_H
#define GXB_TESTS_PARTICLE_BRIDGE_H
#ifdef __cplusplus
extern "C" {
#endif

/* gxb_fatal() ends here and must not return. */
extern void (*b_stop)(const char* message);
/* Bytes that anyone has asked for with `new` or from a heap, both halves of the test together */
extern unsigned long b_taken;

/* The archive that `file` came from: what it says about its size. */
void b_archive(const void* file, unsigned size);
/* EffectSystem::entry: a manager with one file, and its pools */
void* b_open(const void* jpc, int particles, int emitters);
/* The same with room for the effects of so many emitters */
void* b_open_with(const void* jpc, int particles, int emitters, int pool);
void* b_open_closed(const void* jpc, int particles, int emitters); /* its pool is in a heap that gives nothing afterwards, and ends the test if it is asked */
void* b_emit(void* manager, int effect, const float at[3], int group);     /* NULL: no such effect, or no emitter is free */
struct BridgeEmitter {
    float turn[3][4], size[3], particle[2];
    unsigned char first[4], second[4];
    int times;                                  /* each picture is drawn so often */
};
void b_change(void* emitter, const struct BridgeEmitter* to);
void b_stop_emitting(void* emitter);
void b_step(void* manager, int group);
/* as ParticleDrawExecutor: the camera, and what throws a picture on the particles */
void b_draw(void* manager, const float eye[3][4], const float light[3][4], int group);
void b_delete(void* manager, void* emitter);
/* src/sdk/particle/pool.cpp: how many effects are in memory, and with emitters; the bytes of all pieces of the pool */
struct BridgePool { unsigned held, live, bytes, made, different; };
void b_pool(void* manager, struct BridgePool* pool);
extern unsigned b_pictures;                     /* the number of the picture */
extern char b_log[4096];                        /* what it told the log, line by line */
int b_particles(void* manager);                 /* in the pool's use, all emitters together */
void b_hide(void* emitter, int every);          /* one particle in so many, as the game's callbacks do it */

struct BridgeSize { const char* name; unsigned size, wii; };
extern const struct BridgeSize b_sizes[];

#ifdef __cplusplus
}
#endif
#endif

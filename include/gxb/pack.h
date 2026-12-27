/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The game pack: finding files, reading them in the background, checking them (card S05). The format is in docs/prep-tool.md.
 *
 * Works from C and C++, in game code too, so it uses only built-in types. src/hw/pack.cpp on the console, src/host/pack.cpp in
 * the host build; the logic of both is gxb/pack_core.h. */
#ifndef GXB_PACK_H
#define GXB_PACK_H

#ifdef __cplusplus
extern "C" {
#endif

#define GXB_PACK_SECTOR 2048u  /* files start on these */
#define GXB_PACK_ALIGN 32u     /* memory on this boundary is read into without a copy */

/* --- what can be wrong ------------------------------------------------------------------------------------------------- */

/* The number is the code on the error screen and in the log ("P04"). Add, don't renumber. */
enum GxbPackError {
    GXB_PACK_OK = 0,
    GXB_PACK_MISSING = 1,       /* no GALAXY.GXP */
    GXB_PACK_PART_MISSING = 2,
    GXB_PACK_PART_SIZE = 3,     /* not copied whole */
    GXB_PACK_UNFINISHED = 4,    /* no pack, or one whose making was stopped */
    GXB_PACK_BAD_HEADER = 5,
    GXB_PACK_OLD = 6,           /* the pack is older than this program */
    GXB_PACK_NEW = 7,           /* the program is older than the pack */
    GXB_PACK_MIXED = 8,         /* a part of another pack */
    GXB_PACK_WRONG_DISC = 9,
    GXB_PACK_BAD_TABLE = 10,
    GXB_PACK_BAD_DATA = 11,     /* only gxb_pack_check finds it */
    GXB_PACK_DISK_ERROR = 12,
    GXB_PACK_NO_MEMORY = 13,
    GXB_PACK_NO_SAVE_ROOM = 14, /* not the pack's fault: too little room on E: */
    GXB_PACK_STOPPED = 15       /* the player ended the check */
};

typedef struct GxbPackProblem {
    int error;
    unsigned part;      /* which file: 0 is GALAXY.GXP, 1 is GALAXY.001 */
    unsigned parts;     /* how many there should be; 0 if not known */
    unsigned bad_parts; /* BAD_DATA: how many parts have damage. `part` is the first */
    unsigned bad_chunks; /* and how many MiB, while gxb_pack_check() runs too */
    unsigned found, expected; /* PART_SIZE: bytes. OLD and NEW: format versions */
    char tool[17];      /* version of the prep tool that made it, "" if not known */
    char file[256];     /* BAD_DATA, DISK_ERROR: a file in the pack that has the bad place, "" if not known */
} GxbPackProblem;

/* --- opening ----------------------------------------------------------------------------------------------------------- */

/* Finds GALAXY.GXP and its other parts beside default.xbe, does the quick check (sizes, headers, the table's hash) and starts the
 * thread that reads. Returns a GxbPackError; `problem` may be null. After an error nothing stays allocated or open. */
int gxb_pack_open(GxbPackProblem* problem);
int gxb_pack_is_open(void);
/* Unfinished reads end as cancelled. */
void gxb_pack_close(void);

typedef struct GxbPackInfo {
    unsigned parts, files, kept;      /* kept: files that gxb_pack_find knows. The others are inside archives */
    unsigned data_mib;                /* rounded up */
    unsigned table_bytes, all_bytes;  /* memory: the table alone, and everything while the pack is open */
    unsigned disk_reads, retries;     /* since the pack was opened */
    unsigned long long disk_bytes, disk_ns;
    unsigned char root[20];           /* names the contents, not the way they are cut into parts */
    char tool[17];
} GxbPackInfo;
void gxb_pack_info(GxbPackInfo* info);
/* A line in the log about the disk since the last one: how much, how fast, the longest read. The model of a stock
 * disk in tests/disk/ has 10 to 14 ms a read, that of a newer one 5 to 6. The time is that of the whole request, so what others wanted from the disk meanwhile is in it. */
void gxb_pack_report(const char* what);

/* --- files ------------------------------------------------------------------------------------------------------------- */

typedef struct GxbPackFile {
    unsigned sector;  /* where it starts. An archive's files follow its list: docs/prep-tool.md, "Archives" */
    unsigned size;
    unsigned kind;    /* `Kind` in prep/core/src/pack/format.rs */
    int gpu;          /* load it into the contiguous block */
} GxbPackFile;

/* `path` as the game has it: capitals and leading slashes don't matter. 1 if found. Files inside archives are not: the archive's
 * list has their places. Any thread, no disk access. */
int gxb_pack_find(const char* path, GxbPackFile* file);
/* Sectors from a file that gxb_pack_find gave to the next one: its own, and for an archive all that is in it. No disk access, but it
 * looks through the whole table. */
unsigned gxb_pack_sectors(unsigned sector);

/* --- reading ----------------------------------------------------------------------------------------------------------- */

enum GxbPackPriority {
    GXB_PACK_STREAM,     /* music, movies: goes before the others at the next step, at most 128 KB of reading away */
    GXB_PACK_LOAD,
    GXB_PACK_BACKGROUND
};
enum GxbPackState {
    GXB_PACK_IDLE,
    GXB_PACK_WAITING,    /* the memory and this struct belong to the reader */
    GXB_PACK_DONE,       /* from here on they are the caller's again */
    GXB_PACK_FAILED,     /* only with may_fail */
    GXB_PACK_CANCELLED
};

/* One read. The caller owns it, so nothing is allocated. Zero it, fill in the first part, hand it to gxb_pack_read. */
typedef struct GxbPackRead {
    unsigned sector;     /* GxbPackFile.sector, or one counted on from there */
    unsigned offset;     /* bytes from that sector on, any number */
    void* to;
    unsigned size;
    int priority;        /* GxbPackPriority */
    int may_fail;        /* 0: a disk error that stays after some retries ends the program with the file's name.
                            1: the read ends as FAILED, and the caller must deal with it */
    void (*done)(struct GxbPackRead* read); /* may be null. Runs on the reading thread, so it must be short and may not wait for a
                                               read. It may start new ones, also with the same struct */
    void* user;

    /* The reader's. */
    volatile int state;  /* GxbPackState. Without `done` it may be polled */
    volatile int cancel;
    unsigned finished;   /* bytes */
    int job;
    struct GxbPackRead* next;
    void* waiter;
} GxbPackRead;

/* Fast: whole sectors into memory on a 32-byte boundary. They go there straight from the disk; the rest is copied. Small reads one
 * after another in the pack's order are served from one big disk read. */
void gxb_pack_read(GxbPackRead* read);
/* Until the read has ended; returns its state. Only for reads without `done`, by one thread. */
int gxb_pack_wait(GxbPackRead* read);
/* Asks for an end and returns at once. The memory is the caller's again after gxb_pack_wait or `done`, a few milliseconds later. A
 * read that was just finishing may still end as DONE. */
void gxb_pack_cancel(GxbPackRead* read);

/* The file at this sector will be loaded next. When nobody wants anything, its first 128 KB are read into the reader's own buffer, so the
 * disk works while the CPU finishes the last load. Only a hint: the last one counts, and nothing has to follow. */
void gxb_pack_soon(unsigned sector);

/* The simple way: reads and waits. A disk error ends the program with the file's name. */
void gxb_pack_read_now(unsigned sector, unsigned offset, void* to, unsigned size);

/* --- checking ---------------------------------------------------------------------------------------------------------- */

/* Compares the pack's data with its SHA-1s, one for each 1 MiB; sector_count 0 means all of it, names too. For a single file, pass its
 * sector and its size in sectors: the whole chunks around it are checked. Takes 264 KB while it runs. Calls gxb_watchdog_progress after
 * each chunk and `progress` (may be null) after each read, up to 128 KB; if that returns 1 the check ends with STOPPED. Returns a GxbPackError. */
int gxb_pack_check(unsigned first_sector, unsigned sector_count, int (*progress)(unsigned done, unsigned all), GxbPackProblem* problem);

/* Whether a full check passed before and the files haven't changed since. A failed read takes the mark away. */
int gxb_pack_was_checked(void);
void gxb_pack_mark_checked(int passed);

/* The path of the file at a sector, read from the disk: slow, for messages. 0 if it can't be found. */
int gxb_pack_name_at(unsigned sector, char* out, unsigned size);

/* KB free on E:, or 0xFFFFFFFF if there's no telling. */
unsigned gxb_save_room_kb(void);

/* --- at start, src/port/boot_check.cpp --------------------------------------------------------------------------------- */

enum { GXB_BOOT_A = 1, GXB_BOOT_B = 2, GXB_BOOT_CHECK = 4 /* L + R + Y */, GXB_BOOT_QUIT = 8 /* L + R + Back + Black */ };

typedef struct GxbBootScreen {
    /* Draws one picture and waits until it is showing. `error` null: a step and its progress, 0 to 1000. */
    void (*show)(const char* step, int progress, const char* error);
    unsigned (*buttons)(void);  /* what is held now */
    int starts_game;            /* 0: a program that can do without a pack. Problems then are only lines in the log */
    int quick;                  /* show() never waits, but with an error. So it is called after every read of the check, else twice a second */
    void (*damaged)(int progress);  /* the check has found something, 0 to 1000 of its way. May be null */
    int (*may_ask)(void);      /* 1 while the player still has time to ask for a check, with show(null, 0, null) meanwhile. May be null */
} GxbBootScreen;

/* Opens the pack, runs the full check when it is due or asked for, looks at the room for saves, and says on the screen what is wrong
 * and what to do. 1: go on. 0: the player wants to leave; the pack may be closed. */
int gxb_boot_check(const GxbBootScreen* screen);

/* The text of the error screen. */
void gxb_boot_message(const GxbPackProblem* problem, char* out, unsigned size);

#ifdef __cplusplus
}
#endif

#endif

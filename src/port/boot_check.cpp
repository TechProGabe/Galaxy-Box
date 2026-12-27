// The pack at start (S05): opens it, checks it, and tells the player in plain words what is wrong and what to do. In both builds;
// drawing and buttons come from the caller, src/hw/main.cpp or src/host/main.cpp. The interface is at the end of gxb/pack.h.
//
// Memory: 608 bytes of text. The full check takes 264 KB while it runs (gxb/pack_core.h).
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gxb/clock.h"
#include "gxb/log.h"
#include "gxb/pack.h"
#include "gxb/watchdog.h"

namespace {

// Root hashes of the packs made from the right disc, one for each release of the prep tool that changed the contents. Empty until the
// first real pack (P08): then every pack is let through, and the log has its root. tests/pack fills it with its own.
#ifndef GXB_PACK_ROOTS
#define GXB_PACK_ROOTS
#endif
struct Root { unsigned char sha1[20]; };
const Root kRoots[] = {GXB_PACK_ROOTS {}};
constexpr unsigned kRootCount = sizeof kRoots / sizeof kRoots[0] - 1;

// A save is written as a new file beside the old one (S07), and the log takes up to 512 KB twice. A guess until S07 knows its sizes.
constexpr unsigned kSaveRoomKb = 2048;

const char kLeave[] = "L + R + BACK + BLACK QUITS";
const char kLeaveOrPlay[] = "A PLAYS ANYWAY";

// GALAXY.GXP, GALAXY.001, ...
struct PartName {
    char text[16];
    explicit PartName(unsigned part) {
        if (part) snprintf(text, sizeof text, "GALAXY.%03u", part % 1000);
        else snprintf(text, sizeof text, "GALAXY.GXP");
    }
};

const GxbBootScreen* screen;
uint64_t next_picture;
unsigned long long started;
const GxbPackProblem* checking;
unsigned bad_seen;

// Two lines of 33 characters are all that the screen has room for at 640x480 (splash_simple.cpp). More, and the second is lost.
void progress_text(unsigned left, char* text, size_t size) {
    if (left > 99 * 60 + 59) left = 99 * 60 + 59;
    if (left) snprintf(text, size, "CHECKING THE FILES, %u:%02u LEFT\nB SKIPS IT THIS TIME", left / 60, left % 60);
    else snprintf(text, size, "CHECKING THE FILES\nB SKIPS IT THIS TIME");
}

// While the check runs. A picture waits for the display, and meanwhile nothing would be hashed: two a second cost about 3%.
int show_progress(unsigned done, unsigned all) {
    const uint64_t now = gxb_time_ns();
    const unsigned held = screen->buttons();
    const int progress = static_cast<int>(static_cast<uint64_t>(done) * 1000 / all);
    if (checking->bad_chunks != bad_seen) {
        bad_seen = checking->bad_chunks;
        if (screen->damaged) screen->damaged(progress);
    }
    static char text[96];  // the screen keeps the pointer
    if (now >= next_picture) {
        next_picture = now + 500000000u;
        unsigned seconds = static_cast<unsigned>((now - started) / 1000000000u);
        // Opening the sound takes 3 seconds on a console, so time can pass before anything is done
        unsigned left = seconds >= 3 && done ? static_cast<unsigned>(static_cast<uint64_t>(all - done) * seconds / done) : 0;
        progress_text(left, text, sizeof text);
        if (!screen->quick) screen->show(text, progress, nullptr);
    }
    if (screen->quick) screen->show(text, progress, nullptr);
    return (held & (GXB_BOOT_B | GXB_BOOT_QUIT)) != 0 && (held & GXB_BOOT_CHECK) == 0;
}

bool may_play_anyway(int error) { return error == GXB_PACK_BAD_DATA || error == GXB_PACK_NO_SAVE_ROOM; }

// The error screen until the player decides. True: go on.
bool ask(const GxbPackProblem& problem, bool go_on) {
    static char text[512];  // the screen keeps the pointer
    gxb_boot_message(&problem, text, sizeof text);
    bool released = false;  // a button still held from before doesn't count
    for (;;) {
        screen->show(go_on ? kLeaveOrPlay : kLeave, 0, text);
        const unsigned held = screen->buttons();
        if (held & GXB_BOOT_QUIT) return false;
        if (!(held & GXB_BOOT_A)) released = true;
        else if (released && go_on) return true;
    }
}

void log_problem(const GxbPackProblem& p) {
    char text[512];
    gxb_boot_message(&p, text, sizeof text);
    for (char* c = text; *c; ++c) {
        if (*c == '\n') *c = ' ';
    }
    gxb_log("[pack] %.200s", text);
    gxb_log("[pack] P%02d: part %u of %u, damaged parts %u, found %u, expected %u, made by %s, file %.150s", p.error, p.part, p.parts, p.bad_parts,
            p.found, p.expected, p.tool[0] ? p.tool : "?", p.file[0] ? p.file : "?");
}

bool accepted(const unsigned char* root) {
    for (unsigned i = 0; i < kRootCount; ++i) {
        if (!memcmp(kRoots[i].sha1, root, 20)) return true;
    }
    return kRootCount == 0;
}

void log_pack(const GxbPackInfo& info, unsigned ms) {
    char root[41];
    for (int i = 0; i < 20; ++i) snprintf(root + 2 * i, 3, "%02x", info.root[i]);
    gxb_log_fact("[pack] root %s, made by %s", root, info.tool);
    gxb_log("[pack] %u MiB in %u parts, %u files, %u of them not in archives, table %u bytes, %u bytes in all, opened in %u ms", info.data_mib,
            info.parts, info.files, info.kept, info.table_bytes, info.all_bytes, ms);
}

}  // namespace

extern "C" void gxb_boot_message(const GxbPackProblem* problem, char* out, unsigned size) {
    const GxbPackProblem& p = *problem;
    const PartName part(p.part);
    const char* tool = p.tool[0] ? p.tool : "?";
    char text[400] = "";
    switch (p.error) {
        case GXB_PACK_MISSING:
            snprintf(text, sizeof text, "GALAXY.GXP is missing.\nMake it with Galaxy-Box Prep on your computer and copy it next to default.xbe.");
            break;
        case GXB_PACK_PART_MISSING:
            snprintf(text, sizeof text, "%s is missing.\nThe game has %u GALAXY files. Copy all of them next to default.xbe.", part.text, p.parts);
            break;
        case GXB_PACK_PART_SIZE:
            snprintf(text, sizeof text, "%s has the wrong size.\nIt was not copied whole. Copy it to the Xbox again, in binary mode.", part.text);
            break;
        case GXB_PACK_UNFINISHED:
            snprintf(text, sizeof text, "%s is not finished.\nGalaxy-Box Prep was stopped too early. Make the game files again.", part.text);
            break;
        case GXB_PACK_BAD_HEADER:
        case GXB_PACK_BAD_TABLE:
            snprintf(text, sizeof text, "%s is damaged.\nCopy it to the Xbox again. If that doesn't help, make it again.", part.text);
            break;
        case GXB_PACK_OLD:
            snprintf(text, sizeof text, "The GALAXY files are too old (made by Prep %s).\nMake them again with the Prep that came with this version.", tool);
            break;
        case GXB_PACK_NEW:
            snprintf(text, sizeof text, "This default.xbe is too old for the GALAXY files (made by Prep %s).\nCopy the new default.xbe too.", tool);
            break;
        case GXB_PACK_MIXED:
            snprintf(text, sizeof text, "%s doesn't belong to the other files.\nCopy all GALAXY files again, from one folder.", part.text);
            break;
        case GXB_PACK_WRONG_DISC:
            snprintf(text, sizeof text, "The GALAXY files were not made from the right disc.\nOnly the USA version, RMGE01, works.");
            break;
        case GXB_PACK_BAD_DATA:
            if (p.bad_parts > 1) snprintf(text, sizeof text, "%s and %u more are damaged.\nCopy all GALAXY files to the Xbox again.", part.text, p.bad_parts - 1);
            else snprintf(text, sizeof text, "%s is damaged.\nCopy it to the Xbox again. If that doesn't help, make it again.", part.text);
            break;
        case GXB_PACK_DISK_ERROR:
            snprintf(text, sizeof text, "The disk can't read %s.\nCopy the file again, or clean the disc. If it comes back, the drive may be failing.", part.text);
            break;
        case GXB_PACK_NO_MEMORY:
            snprintf(text, sizeof text, "Not enough memory to open the game files.\nTurn the Xbox off and on and try again.");
            break;
        case GXB_PACK_NO_SAVE_ROOM:
            snprintf(text, sizeof text, "Drive E is full: %u KB are free, saving needs %u KB.\nDelete something there, or play without saving.", p.found, p.expected);
            break;
        default:
            snprintf(text, sizeof text, "The game files can't be used.");
            break;
    }
    snprintf(out, size, "%s\nCode P%02d", text, p.error);
}

extern "C" int gxb_boot_check(const GxbBootScreen* with) {
    screen = with;
    const bool asked = (screen->buttons() & GXB_BOOT_CHECK) != 0;
    // The first console tests run without any pack, so a problem is only shown if the game needs it or the player asked.
    const bool strict = screen->starts_game || asked;

    const uint64_t start = gxb_time_ns();
    GxbPackProblem problem;
    gxb_watchdog_loading(1);  // a failing disk can take many seconds to say so
    int error = gxb_pack_open(&problem);
    gxb_watchdog_loading(0);
    if (error == GXB_PACK_MISSING && !strict) {
        gxb_log("[pack] P%02d no GALAXY.GXP beside default.xbe. This program does without", error);
        return 1;
    }
    if (!error) {
        GxbPackInfo info;
        gxb_pack_info(&info);
        log_pack(info, static_cast<unsigned>((gxb_time_ns() - start) / 1000000u));
        if (!accepted(info.root)) {
            memcpy(problem.tool, info.tool, sizeof problem.tool);
            error = problem.error = GXB_PACK_WRONG_DISC;
            gxb_pack_close();
        } else if (!kRootCount) {
            gxb_log("[pack] this build has no list of roots, so any is accepted");
        }
    }
    bool due = !error && strict && (asked || !gxb_pack_was_checked());
    // Whoever wants the check has as long as the loading screen's first line stands. It takes that time anyway
    while (!error && strict && !due && screen->may_ask && screen->may_ask()) {
        screen->show(nullptr, 0, nullptr);
        due = (screen->buttons() & GXB_BOOT_CHECK) != 0;
    }
    if (due) {
        started = gxb_time_ns();
        next_picture = 0;
        checking = &problem, bad_seen = problem.bad_chunks;
        gxb_watchdog_loading(1);
        error = gxb_pack_check(0, 0, show_progress, &problem);
        gxb_watchdog_loading(0);
        if (error == GXB_PACK_OK) {
            gxb_pack_mark_checked(1);
        } else if (error == GXB_PACK_STOPPED) {
            gxb_log("[pack] check skipped by the player");
            error = GXB_PACK_OK;
        }
    }
    if (error) {
        log_problem(problem);
        if (!strict) return 1;
        // Without the game, going on is always possible: this program has other things to show.
        const bool go_on = !screen->starts_game || may_play_anyway(error);
        if (!ask(problem, go_on)) return 0;
        if (go_on) gxb_log("[pack] going on anyway");
    }

    const unsigned room = gxb_save_room_kb();
    gxb_log("[save] %u KB free on E:", room);
    if (room < kSaveRoomKb) {
        problem = GxbPackProblem();
        problem.error = GXB_PACK_NO_SAVE_ROOM;
        problem.found = room;
        problem.expected = kSaveRoomKb;
        log_problem(problem);
        if (screen->starts_game && !ask(problem, true)) return 0;
    }
    return 1;
}

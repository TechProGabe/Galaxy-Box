// SPDX-License-Identifier: GPL-3.0-only
//
// The list of stages: buttons, the loop, and what the log says. stage_list.h has the overview.
//
// A visit is one stage from the list to the list. Its scene is still there while the list is open; the next choice is the game's change of
// the scene, so nothing is loaded in between. While the list is open it holds the game's main thread between two pictures, as the options
// screen does: no step runs, the other threads and the music go on, and the watchdog hears of every wait.
//
// Memory: 1 KB of statics.
#include "port/stage_list.h"

#include <stdio.h>
#include <string.h>

#include "gxb/autopad.h"
#include "gxb/clock.h"
#include "gxb/frame.h"
#include "gxb/log.h"
#include "gxb/mem.h"
#ifndef GXB_HOST
#include <xtl.h>

#include "gxb/video.h"
#include "hw/video.h"
#include "sdk/wpad/remote.h"

extern "C" void GXDrawDone(void);
#endif

namespace gxb {
namespace {

constexpr uint32_t kRepeatFirstMs = 400, kRepeatMs = 70;
constexpr float kPush = 0.5f;
constexpr int kPage = 10;

// One direction at a time: a bit of the D-pad, or of a trigger.
unsigned direction(const OptionsInput& in) {
    static constexpr unsigned kDirections[] = {GXB_PAD_UP, GXB_PAD_DOWN, GXB_PAD_LEFT, GXB_PAD_RIGHT, GXB_PAD_L, GXB_PAD_R};
    for (const unsigned bit : kDirections) {
        if (in.held & bit) return bit;
    }
    const float x = in.x < 0 ? -in.x : in.x, y = in.y < 0 ? -in.y : in.y;
    if (x < kPush && y < kPush) return 0;
    if (y >= x) return in.y > 0 ? GXB_PAD_UP : GXB_PAD_DOWN;
    return in.x > 0 ? GXB_PAD_RIGHT : GXB_PAD_LEFT;
}

}  // namespace

void StageList::open(int count, const StageRow* rows, unsigned held) {
    rows_ = rows;
    count_ = count;
    if (cursor_ >= count_) cursor_ = top_ = 0;
    if (!count_ || scenario_ > rows_[cursor_].scenarios) scenario_ = 1;
    before_ = held;
    direction_ = 0;
    changed_ = true;
}

void StageList::move(int by, bool round) {
    int to = cursor_ + by;
    if (round) to = (to + count_) % count_;
    if (to < 0) to = 0;
    if (to >= count_) to = count_ - 1;
    if (to == cursor_) return;
    cursor_ = to;
    if (cursor_ < top_) top_ = cursor_;
    if (cursor_ >= top_ + kStageLines) top_ = cursor_ - kStageLines + 1;
    scenario_ = 1;
    changed_ = true;
}

StageListEvent StageList::update(const OptionsInput& input, uint32_t now_ms) {
    const unsigned pressed = input.held & ~before_;
    before_ = input.held;
    if (pressed & GXB_PAD_B) return StageListEvent::kClose;
    if (!count_) return StageListEvent::kNone;
    if (pressed & GXB_PAD_A) return StageListEvent::kStart;
    if (pressed & GXB_PAD_Y) luigi_ = !luigi_, changed_ = true;

    const unsigned now = direction(input);
    const bool fresh = now != direction_;
    if (!now || (!fresh && static_cast<int32_t>(now_ms - repeat_at_) < 0)) {
        direction_ = now;
        return StageListEvent::kNone;
    }
    direction_ = now;
    repeat_at_ = now_ms + (fresh ? kRepeatFirstMs : kRepeatMs);
    if (now == GXB_PAD_UP || now == GXB_PAD_DOWN) move(now == GXB_PAD_UP ? -1 : 1, fresh);  // a held button stops at the ends
    if (now == GXB_PAD_L || now == GXB_PAD_R) move(now == GXB_PAD_L ? -kPage : kPage, false);
    if (now == GXB_PAD_LEFT || now == GXB_PAD_RIGHT) {
        const int to = scenario_ + (now == GXB_PAD_LEFT ? -1 : 1);
        if (to >= 1 && to <= rows_[cursor_].scenarios) scenario_ = to, changed_ = true;
    }
    return StageListEvent::kNone;
}

namespace {

struct Need {
    const char* stage;
    int scenario;
    unsigned kb;
};
// The first row is for nobody, so that the array is never empty
constexpr Need kNeeds[] = {{"", 0, 0},
#include "port/stage_needs.inc"
};

unsigned lacks(const char* stage, int scenario) {
    for (const Need& need : kNeeds) {
        if (need.scenario == scenario && !strcmp(need.stage, stage)) return need.kb;
    }
    return 0;
}

#if GXB_DEVELOPER
bool scripted() { return gxb_autopad_on(); }
void tell(const char* place) { gxb_autopad_again(place); }
#else
bool scripted() { return false; }
void tell(const char*) {}
#endif

// A script needs no setting
bool allowed() { return gxb_setting(GXB_SET_DEBUG_MODE) || scripted(); }

StageList list;
StageRow rows[kStagesMost];

enum class State {
    kIdle,     // the game is the player's
    kAsked,    // a stage was chosen, and loads
    kPlaying,
    kOver,     // the list opens as soon as it can
} state;
bool ours;     // we ask for the change of scene ourselves
int where;  // gxb_stage_list_step()
bool saves_off;

// The visit
struct Visit {
    unsigned number;
    char stage[32];
    int scenario;
    unsigned long long asked, scene, last;  // ns: chosen, the scene began to run, the last picture
    unsigned long long shown;               // ns, of all its pictures
    unsigned pictures, late, worst_us;
    const char* end;
} visit;

const char* const kMoves[] = {"goes on", "script", "choice of a star", "back to the observatory", "star", "miss", "a save was loaded", "title"};
enum { kMoving, kSync, kSelect, kAstroDome, kAfterClear, kAfterMiss, kAfterLoading, kTitle };

// The game's heaps in as many lines as they need. Free bytes when a scene starts: the same stage has to find the same every time.
void heaps(const char* what, bool peaks) {
    char line[200];
    int length = 0;
    const char* id;
    uint32_t size, used, peak;
    for (int i = 0; gxb_mem_heap_at(i, &id, &size, &used, &peak); ++i) {
        char one[64];
        const int n = peaks ? snprintf(one, sizeof one, " %s=%u/%u", id, static_cast<unsigned>(peak), static_cast<unsigned>(size))
                            : snprintf(one, sizeof one, " %s=%u", id, static_cast<unsigned>(size - used));
        if (length + n >= static_cast<int>(sizeof line)) {
            gxb_log("[stages] %u %s:%s", visit.number, what, line);
            length = 0;
        }
        memcpy(line + length, one, static_cast<size_t>(n) + 1);
        length += n;
    }
    if (length) gxb_log("[stages] %u %s:%s", visit.number, what, line);
}

unsigned tenths(unsigned long long ns) { return static_cast<unsigned>(ns / 100000000u); }

void over(const char* how) {
    const unsigned long long now = gxb_time_ns();
    const unsigned time = visit.scene ? tenths(now - visit.scene) : 0;
    const unsigned average = visit.pictures ? static_cast<unsigned>(visit.shown / visit.pictures / 1000) : 0;
    gxb_log("[stages] %u %s:%d over: %s, %u.%u s, %u pictures, average %u.%u ms, worst %u.%u ms, %u late", visit.number, visit.stage,
            visit.scenario, how, time / 10, time % 10, visit.pictures, average / 1000, average / 100 % 10, visit.worst_us / 1000,
            visit.worst_us / 100 % 10, visit.late);
    heaps("peaks", true);
}

// The words of the row under the cursor, only when it changed: the game looks them up in its file of messages.
void draw(const GxbOptionsHost*) {
    StageListWords words = {};
    words.back = state == State::kOver;
    words.saves_off = saves_off;
    if (list.count()) {
        const char* const name = list.rows()[list.cursor()].name;
        gxb_stage_list_names(name, list.scenario(), words.galaxy, words.scenario, sizeof words.galaxy);
        words.lacks_kb = lacks(name, list.scenario());
    }
#ifndef GXB_HOST
    GXDrawDone();
    for (const video::Picture& picture : video::pictures) {
        if (picture.pixels) stage_list_draw(picture.pixels, picture.pitch, list, words);
    }
#endif
}

bool start() {
    const StageRow& row = list.rows()[list.cursor()];
    ours = true;
    gxb_stage_list_player(list.luigi());
    const int answer = gxb_stage_list_start(row.name, list.scenario());
    ours = false;
    if (answer <= 0) {
        gxb_log("[stages] %s:%d can't be started now", row.name, list.scenario());
        return false;
    }
    const unsigned number = visit.number + 1;
    visit = Visit();
    visit.number = number;
    visit.scenario = list.scenario();
    snprintf(visit.stage, sizeof visit.stage, "%s", row.name);
    visit.asked = gxb_time_ns();
    state = State::kAsked;
    gxb_log("[stages] %u %s:%d starts%s%s", number, visit.stage, visit.scenario, list.luigi() ? " with Luigi" : "", lacks(visit.stage, visit.scenario) ? ", which needs more memory" : "");
    return true;
}

void hold(const GxbOptionsHost* host) {
    constexpr unsigned kButtons = GXB_PAD_A | GXB_PAD_B | GXB_PAD_X | GXB_PAD_Y | GXB_PAD_BACK | GXB_PAD_START | GXB_PAD_UP | GXB_PAD_DOWN |
                                  GXB_PAD_LEFT | GXB_PAD_RIGHT | GXB_PAD_L | GXB_PAD_R;
    const int count = gxb_stage_list_rows(rows, kStagesMost);
    gxb_log("[stages] the list is open, %d stages", count);
    tell("list");
    host->stop_rumble();
    OptionsInput input = {};
    host->poll(&input);
    list.open(count, rows, input.held);
    for (;;) {
        const StageListEvent event = list.update(input, host->time_ms());
        if (event == StageListEvent::kStart) {
            // Before the change is asked for, which already writes into the game's data in memory. The list opens only when no save is
            // under way, and no step has run since, so none can be waiting either.
            if (!saves_off) {
                saves_off = true;
                gxb_save_off();
                gxb_mem_peaks_by_scene();
                gxb_log("[stages] from here to the end of the program the game's saves are not written");
            }
            if (start()) break;
        }
        if (event == StageListEvent::kClose) {
            if (state == State::kOver) {
                ours = true;
                gxb_stage_list_title();
                ours = false;
            }
            state = State::kIdle;
            gxb_log("[stages] the list is closed");
            break;
        }
        if (list.changed()) draw(host);
        host->wait();
        host->poll(&input);
    }
    while (input.held & kButtons) {  // the game never sees what was used here
        host->wait();
        host->poll(&input);
    }
    gxb_options_wanted();  // nor does Back open the options now
#ifndef GXB_HOST
    gxb_video_borders();  // the list may have been wider or higher than the game's picture
#endif
}

}  // namespace
}  // namespace gxb

using namespace gxb;

extern "C" {

void gxb_stage_list_step(int now) {
    where = now;
    if (where != 1 || state != State::kPlaying) return;
    over("reset");  // the only way to the title that isn't asked for
    state = State::kIdle;
}

void gxb_stage_list_scene(const char* stage, int scenario) {
    if (state != State::kAsked && state != State::kPlaying) return;
    const unsigned long long now = gxb_time_ns();
    const unsigned load = tenths(now - visit.asked);
    visit.last = 0;  // the time of loading is no picture's
    if (!visit.scene) visit.scene = now;
    if (state == State::kAsked) gxb_log("[stages] %u %s:%d plays after %u.%u s", visit.number, stage, scenario, load / 10, load % 10);
    else gxb_log("[stages] %u goes on in %s:%d", visit.number, stage, scenario);
    state = State::kPlaying;
    heaps("free", false);
    tell("visit");
}

int gxb_stage_list_move(unsigned type, const char* stage, int scenario) {
    if (state == State::kIdle || ours) return 0;
    if (state != State::kPlaying) return 1;  // some of the game's states ask again in every step until their scene is gone
    if (type == kMoving || type == kSync || type == kSelect || type == kAfterLoading) {
        gxb_log("[stages] %u asks for %s:%d, %s", visit.number, stage ? stage : "-", scenario, kMoves[type]);
        visit.last = 0;
        return 0;
    }
    over(type <= kTitle ? kMoves[type] : "?");
    state = State::kOver;
    return 1;
}

void gxb_stage_list_between(const GxbOptionsHost* host) {
    const unsigned long long now = gxb_time_ns();
    if (state == State::kPlaying) {
        if (visit.last) {
            const unsigned us = static_cast<unsigned>((now - visit.last) / 1000);
            visit.shown += now - visit.last;
            ++visit.pictures;
            if (us > visit.worst_us) visit.worst_us = us;
            if (gxb_frame_last_steps() > 2) ++visit.late;  // it stood longer than two sixtieths of a second
        }
        visit.last = now;
    }
    if (state != State::kOver) {
        if (state != State::kIdle || where != 1 || !allowed()) return;
        OptionsInput input;
        gxb_options_read_pads(&input);
        constexpr unsigned kBoth = GXB_PAD_X | GXB_PAD_Y;
        if ((input.held & kBoth) != kBoth) return;
    }
    if (gxb_stage_list_can_leave()) hold(host);
}

void gxb_stage_list_held() { visit.last = 0; }

#ifndef GXB_HOST
// Called for each picture that is shown, so never for a step without one
static void hint() {
    static bool drawn;
    if (!video::device) return;  // tests run the program without one
    const bool opens = where == 1 && allowed();
    if (state != State::kIdle || !(opens || (where && saves_off))) {
        if (drawn) gxb_video_borders();  // it can be below the game's picture
        drawn = false;
        return;
    }
    drawn = true;
    GXDrawDone();
    // The buffer that is about to be shown
    const video::Picture back = video::begin();
    stage_list_hint(back.pixels, back.pitch, opens, saves_off);
}

void gxb_stage_list_install() {
    gxb_frame_before_show(GXB_SHOW_STAGE_LIST, hint);
    if (!gxb::remote_hooks.step) gxb::remote_hooks.step = gxb_stages_step;  // else a developer build's script has it, and calls that too
}
#endif

}  // extern "C"

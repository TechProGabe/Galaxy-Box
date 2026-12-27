// SPDX-License-Identifier: GPL-3.0-only
//
// src/port/shaders.cpp on the made-up FATX drive of tests/nand/: the list of programs through restarts, damage and power cuts.
// The GX layer behind it is tested in tests/gx; here it is the list alone.
#include "drive_io.h"
#include "gxb/shaders.h"
#include "sdk/gx/shader_list.h"

static constexpr unsigned kSize = 16 * 1024;
#define FILE0 "E:\\TDATA\\47580001\\shaders\\0.bin"
#define FILE1 "E:\\TDATA\\47580001\\shaders\\1.bin"

using gxb::gx::ShaderList;
static ShaderList list;
alignas(4) static unsigned char memory[kSize];
static bool started, saving;
static unsigned made, stages, key;  // key: what the stage that runs needs, 0 nothing
static bool news;

namespace gxb::gx {
void* gx_list(uint32_t* bytes) { return *bytes = kSize, started ? list.block() : nullptr; }
uint32_t gx_list_taken() { return list.taken(); }
void gx_list_seal() { list.seal(), news = false; }
bool gx_list_note() {
    if (key) news |= list.mark(key, 0, &key, 4);
    return news;
}
bool gx_list_stage(uint32_t name) {
    const bool had = gx_list_note();
    key = 0, made = 0, ++stages;
    list.stage(name);
    return had;
}
bool gx_list_make(unsigned most) {
    while (most-- && list.next()) ++made;
    return false;
}
}  // namespace gxb::gx
extern "C" bool gxb_save_busy(void) { return saving; }

// The file has its state in statics: a restart is a new process on the console, and this here.
void restart_shaders();

static bool woken, started_before;  // started_before: the list was read, at the first picture
static void picture() {  // and the drive's thread, which here always has its turn right after
    gxb_shaders_picture();
    if (woken) woken = false, gxb_shaders_work();
}
static void restart() {
    restart_shaders();
    list.init(memory, kSize);
    std::memset(memory + 1024, 0xEE, kSize - 1024);
    key = made = stages = 0, news = woken = false;
    started = true, started_before = false;
    gxb_shaders_writer([] { woken = true; });
}
// How many programs the stage finds in the list; it needs the one of this number in the end
constexpr int kStay = 320;  // pictures: longer than a stage's load, when nothing is saved
static unsigned visit(const char* name, unsigned needs) {
    gxb_shaders_stage("Game", name);
    const long before = drive->steps;
    for (int i = 0; i < 250; ++i) picture();
    CHECK(!started_before || drive->steps == before);
    for (int i = 250; i < kStay; ++i) picture();
    started_before = true;
    const unsigned found = made;
    key = needs;
    return found;
}

int main(int argc, char** argv) {
    const bool quick = argc > 1 && !std::strcmp(argv[1], "quick");
    namespace io = gxb::settings_io;
    const auto format = [](Drive& d) {
        drive = &d;
        for (const char* path : {"E:\\TDATA", "E:\\TDATA\\47580001"}) CHECK(io::folder(path) == io::Io::kOk);
        d.mark();
    };
    {   // before GXInit, without a thread, and the first run
        Drive d(400);
        format(d);
        restart_shaders();
        started = false;
        gxb_shaders_stage("Logo", "");
        gxb_shaders_picture();
        CHECK(!stages);
        list.init(memory, kSize), started = true;
        for (int i = 0; i < 5; ++i) gxb_shaders_picture();
        CHECK(stages == 1);
        const long steps = d.steps;
        restart();
        CHECK(visit("A", 11) == 0 && visit("B", 12) == 0 && visit("A", 13) == 1);
        CHECK(d.steps > steps);
        // B left: A's second program isn't saved yet. After a minute in the stage it is
        for (int i = 0; i < 1900; ++i) picture();
        restart();
        CHECK(visit("A", 0) == 2 && visit("B", 0) == 1 && visit("C", 0) == 0);
        const long quiet = d.steps;
        for (int i = 0; i < 9; ++i) visit("A", 11);
        for (int i = 0; i < 4000; ++i) picture();
        CHECK(d.steps == quiet);  // nothing new, nothing written
        saving = true;            // the game's own save goes first
        visit("A", 14), visit("B", 12);
        CHECK(d.steps == quiet);
        saving = false, picture();
        CHECK(d.steps > quiet);
        d.refuse_writes = true;   // one try, then never again
        visit("D", 15), visit("E", 16), visit("F", 17), visit("D", 0);
        CHECK(logged.find("can't be saved") != std::string::npos && logged.find("can't be saved") == logged.rfind("can't be saved"));
        CHECK(made == 1);         // in memory it goes on
    }
    // Damage in either file: the other one counts. In both: an empty list
    std::mt19937 random(5);
    for (int turn = 0; turn < (quick ? 30 : 300); ++turn) {
        Drive d(400, 9 + turn);
        format(d);
        restart();
        visit("A", 1), visit("B", 2), visit("A", 3), visit("B", 0);  // two saves at least
        d.mark();
        const int which = turn % 3;
        for (int file = 0; file < 2; ++file) {
            if (which != 2 && file != which) continue;
            const std::vector<unsigned> sectors = d.sectors_of(file ? FILE1 : FILE0);
            const unsigned sector = sectors[random() % 4];
            if (random() % 2) d.bad_reads[sector] = 1000;
            else d.platter(sector)[random() % 512] ^= static_cast<unsigned char>(1 + random() % 255);
        }
        restart();
        const unsigned found = visit("A", 0);
        CHECK(which == 2 ? found <= 2 : found >= 1);
        CHECK(visit("B", 5) <= 1 && visit("A", 0) == found && visit("B", 0) >= 1);
    }
    // The power goes at every step of the saves: afterwards the list is the one from before or the new one, and a next save works
    long cuts = 0, broken = 0;
    for (long cut = 0;; ++cut) {
        bool done = false;
        for (int after = 0; after < (quick ? 2 : kAfters); ++after) {
            Drive d(400, 3);
            format(d);
            restart();
            visit("A", 1), visit("B", 2), visit("A", 0);
            d.mark();
            restart();
            CHECK(visit("A", 0) == 1);
            const long base = d.steps;
            d.cut_at = base + cut;
            try {
                visit("A", 3), visit("B", 0), visit("A", 4), visit("B", 0);
                done = true;
            } catch (const PowerCut&) {
                ++cuts;
            }
            if (done) break;
            d.cut_at = -1;
            d.lose_power(static_cast<After>(after), static_cast<unsigned>(cut * 7 + after));
            restart();
            const unsigned found = visit("A", 9);
            Drive::Entry entry;
            unsigned sector, at;
            if (!found && (drive->find(FILE0, entry, sector, at) != 1 || drive->find(FILE1, entry, sector, at) != 1)) {
                ++broken;  // the folder's own sector was being written: both files are gone, and nothing else is
                CHECK(io::folder("E:\\TDATA\\47580001") == io::Io::kOk);
                continue;
            }
            CHECK(found >= 1 && found <= 3);
            CHECK(visit("B", 0) == 1);
            d.mark();
            restart();
            CHECK(visit("A", 0) == found + 1);
        }
        if (done) break;
        if (quick) cut += 6;
    }
    CHECK(cuts > (quick ? 20 : 300) && broken * 20 < cuts);
    std::printf("shaders: restarts, damage in either file, %ld power cuts (%ld left the folder broken, a new list): fine\n", cuts, broken);
}

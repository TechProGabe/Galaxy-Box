// SPDX-License-Identifier: GPL-3.0-only
//
// src/sdk/nand/store.cpp on the made-up drive of fatx.h. Arguments: which test, how thorough (1 is everything).
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "fatx.h"
#include "sdk/nand/store.h"

using namespace gxb::save;

static bool loud;
extern "C" void gxb_log(const char* format, ...) {
    if (!loud) return;
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    puts("");
}

namespace {

constexpr unsigned kGame = 48640;  // what the game writes
unsigned size_now = kGame;
int every = 1;
long checks;
std::string where;

#define CHECK(what)                                                                          \
    do {                                                                                     \
        ++checks;                                                                            \
        if (!(what)) {                                                                       \
            printf("%s:%d: %s\n  %s\n", __FILE__, __LINE__, #what, where.c_str());           \
            exit(1);                                                                         \
        }                                                                                    \
    } while (0)

std::vector<unsigned char> game(unsigned version) {
    std::vector<unsigned char> data(size_now);
    unsigned x = version * 2654435761u + 1;
    // Like real saves: most of it is the same from one to the next.
    for (unsigned i = 0; i < size_now; ++i) {
        x = x * 1664525 + 1013904223;
        data[i] = static_cast<unsigned char>(i % 7 && i > 8 ? i * 31 : x >> 24);
    }
    memcpy(data.data(), &version, 4);
    return data;
}

struct Boot {  // the program from one power-on to the next
    Store store;
    Status write(unsigned version) { return store.write(game(version).data(), size_now, version); }
    // The version that is loaded, 0 for none, -1 for anything that isn't exactly what was saved once.
    long load(Status* why = nullptr) {
        const Status status = store.find();
        if (why) *why = status;
        if (status != Status::kOk) return 0;
        std::vector<unsigned char> data(size_now);
        if (store.bytes() != size_now || store.read(data.data(), size_now) != Status::kOk) return -1;
        unsigned version;
        memcpy(&version, data.data(), 4);
        return data == game(version) ? static_cast<long>(version) : -1;
    }
};

std::unique_ptr<Drive> fresh(unsigned clusters = 100, unsigned seed = 1) {
    auto made = std::make_unique<Drive>(clusters, seed);
    drive = made.get();
    return made;
}

const char* const kAfterNames[] = {"nothing", "all", "start", "some", "half", "garbage", "unreadable"};
const char* const kFiles[] = {GXB_SAVE_FOLDER "\\1\\GameData.bin", GXB_SAVE_FOLDER "\\2\\GameData.bin", GXB_SAVE_FOLDER "\\3\\GameData.bin",
                              GXB_SAVE_FOLDER "\\4\\GameData.bin"};

// The power goes at every single step from an empty drive through five saves, and in each way.
void every_step() {
    size_now = every > 1 ? 1500 : kGame;
    long steps;
    {
        auto disk = fresh();
        Boot boot;
        for (unsigned v = 1; v <= 5; ++v) CHECK(boot.write(v) == Status::kOk);
        steps = disk->steps;
    }
    long cuts = 0, broken = 0;
    for (long step = 0; step < steps; step += every) {
        auto disk = fresh();
        disk->cut_at = step;
        unsigned done = 0;
        try {
            Boot boot;
            for (unsigned v = 1; v <= 5; ++v) {
                CHECK(boot.write(v) == Status::kOk);
                done = v;
            }
        } catch (PowerCut) {
        }
        CHECK(done < 5);
        const Drive at_cut = *disk;
        for (int after = 0; after < kAfters; ++after) {
            for (unsigned seed = 0; seed < (after < 2 ? 1u : 3u); ++seed) {
                Drive copy = at_cut;
                drive = &copy;
                where = "cut at step " + std::to_string(step) + " after save " + std::to_string(done) + ", arrived: " + kAfterNames[after] +
                        " " + std::to_string(seed);
                copy.lose_power(static_cast<After>(after), static_cast<unsigned>(step) * 31 + seed);
                Boot boot;
                Status why;
                const long found = boot.load(&why);
                if (done) {
                    CHECK(found == done || found == done + 1);
                    // A cut that destroys no sector isn't damage, and nobody is told that it is.
                    CHECK(after >= 4 || !boot.store.fell_back());
                } else if (found) {
                    CHECK(found == 1);
                } else {
                    // Before the first save has ended, a cut can break the folder itself, if the drive brings its sectors in
                    // the wrong order. Then nothing can be saved until it is deleted, but nothing is lost either.
                    CHECK(why == Status::kNone || (after >= 3 && (why == Status::kDamaged || why == Status::kDrive)));
                }
                if (why == Status::kDamaged) CHECK(boot.store.erase() == Status::kOk);
                if (why == Status::kDrive || (!found && after >= 3 && boot.write(90) != Status::kOk)) {
                    ++broken;
                } else {
                    CHECK(boot.write(90) == Status::kOk);
                    Boot next;
                    CHECK(next.load() == 90 && (!next.store.fell_back() || (!done && after >= 3)));
                }
                ++cuts;
            }
        }
    }
    printf("every step: %ld steps, %ld power cuts, %ld in the very first save broke the folder\n", steps, cuts, broken);
}

// While a save is deleted: it is whole or gone, and no older one comes back.
void cut_erase() {
    size_now = 3000;
    long cuts = 0;
    for (unsigned saves = 1; saves <= 6; ++saves) {
        auto disk = fresh();
        for (unsigned v = 1; v <= saves; ++v) CHECK(Boot().write(v) == Status::kOk);
        const Drive before = *disk;
        for (long step = before.steps;; ++step) {
            Drive cut = before;
            drive = &cut;
            cut.cut_at = step;
            bool done = false;
            try {
                CHECK(Boot().store.erase() == Status::kOk);
                done = true;
            } catch (PowerCut) {
            }
            for (int after = 0; after < kAfters && !done; ++after) {
                Drive copy = cut;
                drive = &copy;
                where = "deleting " + std::to_string(saves) + " saves, step " + std::to_string(step - before.steps) + ", arrived: " + kAfterNames[after];
                copy.lose_power(static_cast<After>(after), static_cast<unsigned>(step));
                const long found = Boot().load();
                CHECK(found == 0 || found == saves);
                ++cuts;
            }
            if (done) {
                CHECK(Boot().load() == 0);
                break;
            }
        }
    }
    printf("deleting: %ld power cuts\n", cuts);
}

// One drive for a long time: saves, and a power cut in one of three, again and again.
void long_life() {
    size_now = 3000;
    int cuts = 0, silent = 0, worn = 0;
    for (unsigned seed = 1; seed <= 200u / static_cast<unsigned>(every) + 1; ++seed) {
        std::mt19937 random(seed);
        auto disk = fresh(100, seed);
        const bool lies = seed % 4 == 0;  // about flushing. Such a drive doesn't destroy sectors as well here
        unsigned version = 1, sure = 1;
        CHECK(Boot().write(version) == Status::kOk);
        disk->flush_lies = lies;
        auto boot = std::make_unique<Boot>();
        for (int round = 0; round < 300; ++round) {
            where = "life " + std::to_string(seed) + ", round " + std::to_string(round);
            const unsigned previous = sure;
            disk->mark();
            if (random() % 3 == 0) disk->cut_at = disk->steps + static_cast<long>(random() % 14);
            try {
                ++version;
                CHECK(boot->write(version) == Status::kOk);
                disk->cut_at = -1;
                sure = version;
            } catch (PowerCut) {
                disk->lose_power(static_cast<After>(random() % (lies ? 4 : kAfters)), static_cast<unsigned>(random()));
                boot = std::make_unique<Boot>();
                const long found = boot->load();
                // A drive that says "flushed" when it isn't can lose the save before too, but never the one before that.
                CHECK(found > 0);
                if (!lies) CHECK(found == sure || found == version);
                else silent += found != sure && found != version;
                CHECK(lies || found >= previous);
                sure = version = static_cast<unsigned>(found);
                ++version;
                ++cuts;
                // Cuts that destroy folders have left one copy. The next save has to make new files, which writes to the file
                // table that all copies hang on: a cut that destroys that sector too takes everything. No more is promised.
                int places = 0;
                for (const char* file : kFiles) places += !disk->sectors_of(file).empty();
                if (places < 2) {
                    ++worn;
                    break;
                }
            }
        }
    }
    printf("long life: %d power cuts, %d of them lost a save because the drive lied, %d drives lost three copies' folders to cuts\n", cuts, silent, worn);
}

// A save touches its own copy and the date in that copy's folder. Nothing else, so nothing else can break.
void touches_little() {
    size_now = kGame;
    auto disk = fresh();
    Boot boot;
    for (unsigned v = 1; v <= 4; ++v) CHECK(boot.write(v) == Status::kOk);
    for (unsigned v = 5; v <= 9; ++v) {
        disk->written.clear();
        CHECK(boot.write(v) == Status::kOk);
        const std::string mine = kFiles[(v - 1) % 4];
        const std::vector<unsigned> own = disk->sectors_of(mine);
        std::set<unsigned> allowed(own.begin(), own.end());
        allowed.insert(disk->entry_sector(mine));
        for (const auto& write : disk->written) CHECK(allowed.count(write.first));
        CHECK(disk->written.size() == 1 + kGame / 512 + 1);
    }
    std::set<unsigned> folders;
    for (const char* file : kFiles) folders.insert(disk->entry_sector(file));
    CHECK(folders.size() == 4);
    puts("touches little: a save writes 95 sectors of data, its header and one date");
}

// Every byte of a small save, header included, changed in three ways.
void damage() {
    size_now = 700;
    auto disk = fresh();
    {
        Boot boot;
        for (unsigned v = 1; v <= 2; ++v) CHECK(boot.write(v) == Status::kOk);
    }
    const Drive two = *disk;
    auto only = fresh();
    CHECK(Boot().write(1) == Status::kOk);
    const Drive one = *only;
    const unsigned total = 512 + size_now;
    for (unsigned at = 0; at < total; at += static_cast<unsigned>(every)) {
        for (const unsigned char change : {0xFF, 1 << at % 8, 0x80 >> at % 7}) {
            where = "byte " + std::to_string(at) + " changed by " + std::to_string(change);
            const unsigned offset = at < 512 ? at : kPage + at - 512;
            auto hurt = [&](Drive& copy, const char* file) {
                drive = &copy;
                copy.platter(copy.sectors_of(file)[offset / 512])[offset % 512] ^= change;
            };
            Drive copy = two;
            hurt(copy, kFiles[1]);
            Boot boot;
            CHECK(boot.load() == 1);
            CHECK(boot.store.fell_back());
            CHECK(boot.write(3) == Status::kOk);
            CHECK(!boot.store.fell_back());
            CHECK(Boot().load() == 3);

            Drive alone = one;
            hurt(alone, kFiles[0]);
            const std::vector<unsigned> own = alone.sectors_of(kFiles[0]);
            const std::vector<unsigned char> was(alone.platter(own[0]), alone.platter(own[0]) + 512);
            Boot second;
            Status why;
            CHECK(second.load(&why) == 0 && why == Status::kDamaged);
            CHECK(second.write(3) == Status::kDamaged);  // never over it, unless the player says so
            CHECK(!memcmp(was.data(), alone.platter(own[0]), 512));
            CHECK(second.store.erase() == Status::kOk);
            CHECK(second.load(&why) == 0 && why == Status::kNone);
            CHECK(second.write(3) == Status::kOk);
            CHECK(Boot().load() == 3);
        }
    }
    printf("damage: %u bytes, three changes each\n", total);
}

void full_drive() {
    size_now = kGame;
    for (unsigned leave = 0; leave <= 28; ++leave) {
        where = std::to_string(leave) + " clusters free";
        auto disk = fresh();
        disk->fill_up(leave);
        Boot boot;
        CHECK(boot.store.find() == Status::kNone);
        const Status status = boot.store.prepare();
        if (leave < kRoomBytes / 16384) {
            CHECK(status == Status::kFull);
            CHECK(disk->free_clusters() == leave);
            CHECK(boot.write(1) == Status::kFull);
        } else {
            CHECK(status == Status::kOk);
            disk->fill_up(0);
            for (unsigned v = 1; v <= 7; ++v) CHECK(boot.write(v) == Status::kOk);  // no later save needs room
            CHECK(Boot().load() == 7);
        }
    }
    puts("full drive: with 0 to 28 free clusters");
}

void bad_drive() {
    size_now = 5000;
    auto disk = fresh();
    Boot().write(1);
    Boot().write(2);
    const Drive good = *disk;
    auto file = [](int copy, unsigned sector) { return drive->sectors_of(kFiles[copy])[sector]; };
    const auto on = [&](const char* name, const std::function<void(Drive&)>& body) {
        where = name;
        Drive copy = good;
        drive = &copy;
        body(copy);
    };
    on("a read that fails twice", [&](Drive& d) {
        for (const unsigned sector : {0u, 8u, 12u}) d.bad_reads[file(1, sector)] = 2;
        Boot boot;
        CHECK(boot.load() == 2 && !boot.store.fell_back());
    });
    on("the newest can't be read", [&](Drive& d) {
        d.bad_reads[file(1, 9)] = 1000000;
        Boot boot;
        CHECK(boot.load() == 1 && boot.store.fell_back());
        CHECK(boot.write(3) == Status::kOk);
    });
    on("the newest goes bad between looking and reading", [&](Drive& d) {
        Boot boot;
        CHECK(boot.store.find() == Status::kOk);
        d.platter(file(1, 9))[0] ^= 1;
        CHECK(boot.load() == 1 && boot.store.fell_back());
    });
    on("nothing can be read", [&](Drive& d) {
        d.dead = true;
        Boot boot;
        Status why;
        CHECK(boot.load(&why) == 0 && why == Status::kDrive);
        CHECK(boot.write(3) == Status::kDrive);
        d.dead = false;
        boot.store.rescan();
        CHECK(boot.load() == 2);  // trying again helps
    });
    on("nothing can be written", [&](Drive& d) {
        d.refuse_writes = true;
        Boot boot;
        CHECK(boot.load() == 2);
        CHECK(boot.write(3) == Status::kDrive);
        CHECK(boot.load() == 2);
        d.refuse_writes = false;
        CHECK(boot.write(4) == Status::kOk);
        CHECK(Boot().load() == 4);
    });
    on("a copy that garbles what it stores", [&](Drive& d) {
        d.wrong_writes[file(2, 10)] = d.wrong_writes[file(3, 0)] = true;
        Boot boot;
        for (unsigned v = 3; v <= 12; ++v) {
            CHECK(boot.write(v) == Status::kOk);
            CHECK(Boot().load() == v);
        }
    });
    on("a copy with a bad sector", [&](Drive& d) {
        d.bad_writes[file(2, 10)] = true;
        Boot boot;
        for (unsigned v = 3; v <= 12; ++v) {
            CHECK(boot.write(v) == Status::kOk);
            CHECK(Boot().load() == v);
        }
    });
    on("an empty drive that can't be written", [&](Drive&) {
        auto empty = fresh();
        empty->refuse_writes = true;
        Boot boot;
        CHECK(boot.store.find() == Status::kNone && boot.store.prepare() == Status::kDrive && boot.write(1) == Status::kDrive);
    });
    on("copies deleted by hand", [&](Drive& d) {
        for (const int copy : {1, 2, 3}) d.remove(kFiles[copy]);
        d.flush();
        Boot boot;
        CHECK(boot.load() == 1);
        for (unsigned v = 3; v <= 6; ++v) CHECK(boot.write(v) == Status::kOk);
        CHECK(d.sectors_of(kFiles[1]).size() == 128 && d.sectors_of(kFiles[2]).empty());
        CHECK(Boot().load() == 6);
    });
    on("the save's name deleted by hand", [&](Drive& d) {
        d.remove(GXB_SAVE_FOLDER "\\SaveMeta.xbx");
        d.flush();
        Boot boot;
        CHECK(boot.load() == 2);
        CHECK(boot.write(3) == Status::kOk);
        CHECK(!d.sectors_of(GXB_SAVE_FOLDER "\\SaveMeta.xbx").empty());
    });
    on("a later version's save", [&](Drive& d) {
        unsigned char* sector = d.platter(file(2, 0));
        Header later = {};
        later.magic = kMagic;
        later.version = later.needs = kVersion + 1;
        later.number = 9;
        later.bytes = 1000000;
        later.crc = crc32(0, &later, sizeof later - 4);
        memcpy(sector, &later, sizeof later);
        Boot boot;
        Status why;
        CHECK(boot.load(&why) == 0 && why == Status::kNewer);
        CHECK(boot.write(4) == Status::kNewer);
        CHECK(!memcmp(d.platter(file(2, 0)), &later, sizeof later));
        // One that only adds something can still be read here.
        later.needs = kVersion;
        later.bytes = size_now;
        later.data_crc = crc32(0, game(77).data(), size_now);
        for (unsigned i = 0; i < size_now; ++i) d.platter(file(2, 8 + i / 512))[i % 512] = game(77)[i];
        later.crc = crc32(0, &later, sizeof later - 4);
        memcpy(sector, &later, sizeof later);
        CHECK(Boot().load() == 77);
    });
    puts("bad drive: 12 ways");
}

// What the dashboard and a computer see.
void layout() {
    unsigned long long hash = 0;  // XAPI's XapiSaveGameHashEncode
    for (const wchar_t* letter = kSaveName; *letter; ++letter) hash = ((hash << 16) + *letter) % 0xFFFFFFFFFFC5ull;
    char text[20];
    snprintf(text, sizeof text, "%012llX", hash);
    CHECK(std::string(GXB_SAVE_FOLDER) == std::string(GXB_SAVE_TITLE "\\") + text);
    CHECK(crc32(0, "123456789", 9) == 0xCBF43926);
    CHECK(crc32(crc32(0, "1234", 4), "56789", 5) == 0xCBF43926);

    size_now = 700;
    auto disk = fresh();
    CHECK(Boot().write(1) == Status::kOk);
    const auto bytes = [&](const char* path) {
        Drive::Entry entry;
        unsigned sector, at;
        CHECK(disk->find(path, entry, sector, at) == 1);
        std::vector<unsigned char> data;
        for (const unsigned own : disk->sectors_of(path)) data.insert(data.end(), disk->platter(own), disk->platter(own) + 512);
        data.resize(entry.bytes);
        return data;
    };
    const auto wide = [](const std::string& letters) {
        std::vector<unsigned char> data = {0xFF, 0xFE};
        for (const char letter : letters) data.push_back(static_cast<unsigned char>(letter)), data.push_back(0);
        return data;
    };
    CHECK(bytes(GXB_SAVE_FOLDER "\\SaveMeta.xbx") == wide("Name=Galaxy-Box\r\n"));
    CHECK(bytes(GXB_SAVE_TITLE "\\TitleMeta.xbx") == wide("TitleName=Galaxy-Box\r\n"));
    const std::vector<unsigned char> picture = bytes(GXB_SAVE_FOLDER "\\SaveImage.xbx");
    FILE* file = fopen("SaveImage.xbx", "rb");  // from save_image.py --xbx
    std::vector<unsigned char> want(5000);
    CHECK(file);
    want.resize(fread(want.data(), 1, want.size(), file));
    fclose(file);
    CHECK(picture == want);
    // Little-endian, whatever computer reads it.
    const std::vector<unsigned char> save = bytes(kFiles[0]);
    CHECK(save.size() == 65536 && !memcmp(save.data(), "GXSV\1\0\0\0\1\0\0\0\1\0\0\0\xBC\2\0\0", 20));
    CHECK(!memcmp(&save[4096], game(1).data(), size_now));
    const unsigned used = 100 - 1 - disk->free_clusters() - 2;  // without the root, UDATA and the title's folder
    CHECK(used * 16384 <= kRoomBytes);
    printf("layout: %u clusters of 16 KB in all\n", used);
}

}  // namespace

int main(int count, char** words) {
    const std::string only = count > 1 ? words[1] : "";
    every = count > 2 ? atoi(words[2]) : 1;
    loud = count > 3;
    const std::pair<const char*, void (*)()> tests[] = {{"steps", every_step}, {"erase", cut_erase}, {"life", long_life}, {"little", touches_little},
                                                       {"damage", damage}, {"full", full_drive}, {"bad", bad_drive}, {"layout", layout}};
    for (const auto& test : tests) {
        if (only.empty() || only == "all" || only == test.first) test.second();
    }
    printf("%ld checks\n", checks);
}

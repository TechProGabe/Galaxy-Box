// SPDX-License-Identifier: GPL-3.0-only
//
// The game's own loader on a made-up pack (card S06): default.xbe runs on the made-up console until its loader and heaps exist, and there this
// takes over the main thread and calls the game's functions.
//
//   test_load <folder with default.xbe> <GALAXY.GXP> <expected> <what>
//
// all      every file of every archive, by path, ID, type and index, with several loads under way
// cancel   scene changes in the middle of loads, reads from three threads, cancelled reads
// full     a heap that is too small: ends with a message
// rooms    the scene's two heaps: which one a file goes to, by its size, and that each gives back what it had (src/sdk/dvd/scene_files.cpp)
// neither  a file that fits neither of them: ends with a message
// damage   a list that has changed on the disk: ends with a message
// unread   the disk stops working: ends with a message
#include <stdio.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>

#include "../console/console.h"

namespace {

struct Part {
    std::string name;
    u32 at, size;
};
struct Item {
    std::string path;
    u32 at, size, id, attr;
    bool list, gpu;
    std::vector<Part> parts;
    std::vector<u8> unpacked;  // only of a file that lies packed in its archive
    std::vector<Item> inside;  // of an archive in an archive, in the order of its list
};
struct Archive {
    std::string path;
    u32 at, size;
    std::vector<Item> items;
};
std::vector<Archive> archives;
std::vector<Item> loose;
std::vector<std::string> folders;
std::vector<u8> pack;
u32 files_checked, files_unpacked;

void need(bool good, const std::string& what) {
    if (!good) throw std::runtime_error(what);
}

void read_expected(const char* path) {
    std::ifstream file(path);
    std::string line;
    std::vector<std::vector<Item>*> open;
    while (std::getline(file, line)) {
        std::istringstream words(line);
        std::string kind;
        words >> kind;
        if (kind == "A") {
            Archive a;
            words >> a.path >> a.at >> a.size;
            archives.push_back(a);
            open = {&archives.back().items};
        } else if (kind == "F") {
            Item i;
            words >> i.path >> i.at >> i.size >> i.id >> i.attr >> i.list >> i.gpu;
            open.back()->push_back(i);
        } else if (kind == "U") {
            std::string hex;
            words >> hex;
            for (size_t i = 0; i < hex.size(); i += 2) open.back()->back().unpacked.push_back(static_cast<u8>(std::stoul(hex.substr(i, 2), nullptr, 16)));
        } else if (kind == "P") {
            Part p;
            words >> p.name >> p.at >> p.size;
            open.back()->back().parts.push_back(p);
        } else if (kind == "N") {  // what follows is inside the last file
            open.push_back(&open.back()->back().inside);
        } else if (kind == "E") {
            open.pop_back();
        } else if (kind == "L") {
            Item i = {};
            words >> i.path >> i.at >> i.size;
            loose.push_back(i);
        } else if (kind == "D") {
            std::string name;
            words >> name;
            folders.push_back(name);
        }
    }
}

// What is in memory against the pack. The loader writes four words into it: the GPU's addresses.
void same(Machine& m, u32 at, const Item& item, const std::string& name) {
    need(at != 0, name + " wasn't found");
    std::vector<u8> is(m.memory + at, m.memory + at + item.size), should(pack.begin() + item.at, pack.begin() + item.at + item.size);
    if (item.list) {
        need(memcmp(is.data(), "GXAR", 4) == 0, name + " isn't a list");
        const u32 folders = m.load<u16>(at + 6), entries = m.load<u16>(at + 8);
        u32 next = 0;
        for (u32 i = 0; i < entries; ++i) {
            const u32 entry = at + 32 + 12 * folders + 20 * i;
            if (m.memory[entry + 19] & 2) continue;
            need(next < item.inside.size() && m.load<u32>(entry + 8) == item.inside[next].size, name + " has other files");
            same(m, m.load<u32>(entry + 12), item.inside[next], name + "/" + item.inside[next].path);
            ++next;
        }
        need(next == item.inside.size(), name + " has fewer files");
        ++files_checked;
        return;
    }
    if (!item.parts.empty()) {
        u32 records = 0;
        for (u32 i = 0; i + 4 <= item.size; i += 4) {
            const auto word = [&](const std::vector<u8>& v, u32 offset) {
                u32 w;
                memcpy(&w, v.data() + offset, 4);
                return w;
            };
            const auto check = [&](u32 field, u32 offset, u32 bytes, const char* part) {
                const u32 where = word(is, i + field);
                need(word(should, i + field) == 0, name + " has an address on the disk");
                need(where % 128 == 0 && where < 64 * 1024 * 1024, name + text(" has the GPU address %08x", where));
                for (const Part& p : item.parts) {
                    if (p.name != part) continue;
                    need(memcmp(m.memory + 0x80000000 + where, pack.data() + p.at + offset, bytes) == 0, name + ": wrong " + part);
                    ++records;
                }
                memset(&is[i + field], 0, 4);
            };
            if (word(should, i) == 0x54425847 && i + 64 <= item.size) check(0x2C, word(should, i + 0x24), word(should, i + 0x28), "pixels");
            if (word(should, i) == 0x4D425847 && i + 96 <= item.size) {
                for (const Part& p : item.parts) {
                    if (p.name == "vertices") check(88, 0, p.size, "vertices");
                    if (p.name == "commands") check(92, 0, p.size, "commands");
                }
            }
        }
        need(records >= 1, name + ": its parts were never used");
    }
    need(is == should, name + " isn't what the pack has");
    ++files_checked;
}

struct Game {
    Script& s;
    Machine& m;
    u32 root, heap = 0;

    explicit Game(Script& script) : s(script), m(script.m), root(m.load<u32>(m.load<u32>(m.symbol("SingletonHolder<HeapMemoryWatcher>::sInstance")) + 0x0C)) {}  // mGameHeapGDDR

    void open_heap(u32 bytes) {
        heap = s.call("JKRExpHeap::create(unsigned long, JKRHeap*, bool)", {bytes, root, 0});
        need(heap, "no heap");
    }
    u32 free_bytes() { return s.call("JKRExpHeap::do_getTotalFreeSize()", {}, heap); }
    void request(const Archive& a) { s.call("MR::mountAsyncArchive(char const*, JKRHeap*)", {s.string("/" + a.path), heap}); }
    u32 receive(const Archive& a) { return s.call("MR::receiveArchive(char const*)", {s.string("/" + a.path)}); }
    void end_scene() { s.call("FileLoader::removeHolderIfIsEqualHeap(JKRHeap*)", {heap}, m.load<u32>(m.symbol("SingletonHolder<FileLoader>::sInstance"))); }

    void check(const Archive& a, u32 archive) {
        need(archive, a.path + " wasn't mounted");
        const u32 out = s.room(8);
        u32 count = 0;
        for (const Item& item : a.items) {
            const u32 name = s.string("/" + item.path);
            const std::string full = a.path + "/" + item.path;
            const u32 at = s.call("JKRArchive::getResource(char const*)", {name}, archive);
            same(m, at, item, full);
            ++count;
            need(s.call("JKRArchive::getResSize(void const*) const", {at}, archive) == item.size, full + ": wrong size");
            const u32 whole = item.unpacked.empty() ? item.size : static_cast<u32>(item.unpacked.size());
            need(s.call("JKRMemArchive::getExpandedResSize(void const*) const", {at}, archive) == whole, full + ": wrong expanded size");
            if (item.id != 0xFFFF) need(s.call("JKRArchive::getResource(unsigned short)", {item.id}, archive) == at, full + ": wrong by ID");
            if (count > 3) continue;
            need(s.call("JKRMemArchive::removeResource(void*)", {at}, archive) & 0xFF, full + " can't be removed");
            need(s.call("JKRArchive::getResource(char const*)", {name}, archive) == at, full + " is gone after removeResource");
            const std::string base = item.path.substr(item.path.rfind('/') + 1);
            const u32 any = s.call("JKRArchive::getResource(unsigned long, char const*)", {0x3F3F3F3F, s.string(base)}, archive);
            need(any, full + " isn't found by its name alone");
            if (item.list || !item.parts.empty() || item.size > 8192) continue;
            const u8* const right = item.unpacked.empty() ? pack.data() + item.at : item.unpacked.data();
            const u32 copy = s.room(whole + 32);
            // All of it, then into a place that is too small. A sequence is asked for by its ID.
            for (const u32 room : {whole + 32, whole / 2}) {
                const u32 get = room < whole ? room : whole;
                memset(m.memory + copy, 0xEE, whole + 32);
                const u32 read = item.unpacked.empty() ? s.call("JKRArchive::readResource(void*, unsigned long, char const*)", {copy, room, name}, archive)
                                                       : s.call("JKRArchive::readResource(void*, unsigned long, unsigned short)", {copy, room, item.id}, archive);
                need(read == get && !memcmp(m.memory + copy, right, get) && m.memory[copy + get] == 0xEE, full + ": wrong copy");
            }
            if (!item.unpacked.empty()) {
                ++files_unpacked;
                const u8 before = m.memory[at];
                m.memory[at] = 'X';
                need(s.call("JKRArchive::readResource(void*, unsigned long, unsigned short)", {copy, whole, item.id}, archive) == 0, full + ": damage isn't noticed");
                m.memory[at] = before;
            }
        }
        need(s.call("JKRArchive::getResource(char const*)", {s.string("/there/is/no.such")}, archive) == 0, a.path + " has a file that isn't there");
        (void)out;
    }
};

// Null strings print nothing, as on the Wii, and the arguments after them stay where they are.
void test_text(Script& s) {
    const u32 out = s.room(256);
    const auto print = [&](const char* format, std::vector<u32> args) {
        std::vector<u32> all = {out, 256, s.string(format)};
        all.insert(all.end(), args.begin(), args.end());
        s.call("gxb_snprintf", all);
        return s.m.string(out);
    };
    const u32 half[2] = {0, 0x3FE00000};  // 0.5
    std::string is = print("%s%s%s", {0, s.string("/"), s.string("anim")});
    need(is == "/anim", "null text: " + is);
    is = print("%d%%%5.1f|%-3s|%*d|%lld|%s|%c%s", {7, half[0], half[1], 0, 4, 12, 5, 0, s.string("x"), 'y', 0});
    need(is == "7%  0.5|   |  12|5|x|y", "mixed text: " + is);
}

u32 test_all(Script& s) {
    test_text(s);
    // A body for each group of archives, so what it puts on the stack goes away with it.
    Game game(s);
    game.open_heap(8 * 1024 * 1024);
    const u32 empty = game.free_bytes();
    std::map<std::string, u32> numbers;
    for (const Archive& a : archives) numbers[a.path] = s.call("DVDConvertPathToEntrynum", {s.string("/" + a.path)});
    need(s.call("DVDConvertPathToEntrynum", {s.string("/no/such.arc")}) == ~0u, "a file that isn't there has a number");
    std::set<u32> different;
    for (const auto& [path, number] : numbers) different.insert(number);
    need(different.size() == numbers.size() && !different.count(~0u), "two files have the same number");
    for (size_t from = 0; from < archives.size(); from += 12) {
        const u32 body = s.m.function([&, from](Script& t) {
            Game g(t);
            g.heap = game.heap;
            const size_t to = std::min(from + 12, archives.size());
            for (size_t i = from; i < to; ++i) g.request(archives[i]);
            for (size_t i = from; i < to; ++i) g.check(archives[i], g.receive(archives[i]));
            for (size_t i = from; i < to; ++i) {
                std::string upper = "/" + archives[i].path;
                for (char& c : upper) c = static_cast<char>(toupper(c));
                need(t.call("DVDConvertPathToEntrynum", {t.string(upper)}) == numbers.at(archives[i].path), upper + " has another number");
            }
            g.end_scene();
            return 0;
        });
        s.call(body);
        need(game.free_bytes() == empty, text("%u bytes were left behind by the loads from %s", empty - game.free_bytes(), archives[from].path.c_str()));
    }
    // One that is needed at once doesn't wait for all that were asked for before it.
    const auto loads = [&] { return std::count_if(s.m.log.begin(), s.m.log.end(), [](const std::string& line) { return line.find("[load] ") != std::string::npos && line.find(" bytes in ") != std::string::npos; }); };
    if (archives.size() > 40) {
        const u32 body = s.m.function([&](Script& t) {
            Game g(t);
            g.heap = game.heap;
            const auto before = loads();
            for (size_t i = 0; i < 40; ++i) g.request(archives[i]);
            g.check(archives[39], g.receive(archives[39]));
            need(loads() - before <= 4, text("the file that was waited for came after %d others", static_cast<int>(loads() - before)));
            for (size_t i = 0; i < 40; ++i) need(g.receive(archives[i]), archives[i].path + " never came");
            need(loads() - before == 40, "a file was loaded twice or not at all");
            g.end_scene();
            return 0;
        });
        s.call(body);
        need(game.free_bytes() == empty, "something was left behind");
    }
    // Mounted by JKRArchive itself, and twice.
    const u32 path = s.string("/" + archives.back().path);
    const u32 first = s.call("JKRArchive::mount(char const*, JKRArchive::EMountMode, JKRHeap*, JKRArchive::EMountDirection)", {path, 3, game.heap, 1});
    const u32 second = s.call("JKRArchive::mount(char const*, JKRArchive::EMountMode, JKRHeap*, JKRArchive::EMountDirection)", {path, 1, game.heap, 1});
    need(first == second, "an archive was loaded twice");
    game.check(archives.back(), first);
    // Loose files, read as the Wii's library does it.
    const u32 info = s.room(0x60);
    for (const Item& item : loose) {
        need(s.call("DVDOpen", {s.string("/" + item.path), info}), item.path + " can't be opened");
        const u32 to = s.call("JKRHeap::alloc(unsigned long, int, JKRHeap*)", {(item.size + 63) & ~31u, 32, game.heap});
        need(to != 0, item.path + ": no room for it in the heap");
        const u32 length = (item.size + 31) & ~31u;
        need(s.call("DVDReadPrio", {info, to, length, 0, 2}) == length, item.path + ": wrong length");
        same(s.m, to, item, item.path);
        s.call("JKRHeap::free(void*, JKRHeap*)", {to, game.heap});
    }
    // The folders of /StageData, twice as at the start.
    for (int round = 0; round < 2 && !folders.empty(); ++round) {
        const u32 dir = s.room(16), entry = s.room(16);
        need(s.call("DVDOpenDir", {s.string("/StageData"), dir}), "no /StageData");
        std::vector<std::string> found;
        while (s.call("DVDReadDir", {dir, entry})) {
            need(s.m.load<u32>(entry + 4), "not a folder");
            found.push_back(s.m.string(s.m.load<u32>(entry + 8)));
        }
        need(found == folders, text("%zu folders in /StageData, not %zu", found.size(), folders.size()));
    }
    return 0;
}

u32 test_cancel(Script& s) {
    Game game(s);
    game.open_heap(8 * 1024 * 1024);
    const u32 empty = game.free_bytes();
    std::mt19937 dice(1);
    // Two more threads of the game that read all the time, one above the loader and one below the main thread.
    static bool stop;
    static u32 reads, cancelled, ended;
    stop = false;
    
    const auto reader = [&](int seed) {
        return s.m.function([seed](Script& t) {
            std::mt19937 dice(seed);
            const u32 info = t.room(0x60), to = (t.room(8192 + 32) + 31) & ~31u;
            while (!stop) {
                const Archive& a = archives[dice() % archives.size()];
                t.m.memory[to] = '/';
                memcpy(t.m.memory + to + 1, a.path.c_str(), a.path.size() + 1);
                need(t.call("DVDOpen", {to, info}), a.path + " can't be opened");
                const u32 length = std::min((a.size + 31) & ~31u, 4096u);
                const u32 got = t.call("DVDReadPrio", {info, to, length, 0, static_cast<u32>(dice() % 4)});
                need(got == length || got == ~0u - 2, "a strange answer from DVDReadPrio");
                if (got == length) need(memcmp(t.m.memory + to, pack.data() + a.at, std::min(length, a.size)) == 0, a.path + ": wrong bytes");
                got == length ? ++reads : ++cancelled;
                t.call("OSSleepTicks", {60750 * u32(dice() % 20), 0});
            }
            ++ended;
            return 0;
        });
    };
    std::vector<u32> threads;
    for (u32 priority : {2u, 15u}) {  // those of the sound and draw sync threads, which have a stack and don't run yet
        const u32 thread = s.room(0x320);
        memset(s.m.memory + thread, 0, 0x320);
        need(s.call("OSCreateThread", {thread, reader(static_cast<int>(priority)), 0, 0, 0x8000, priority, 0}), "no thread");
        s.call("OSResumeThread", {thread});
        threads.push_back(thread);
    }
    u32 given_up = 0, before = 0;
    const auto count = [&] {
        u32 n = 0;
        for (const std::string& line : s.m.log) n += line.find(": given up") != std::string::npos;
        return n;
    };
    for (int round = 0; round < 60; ++round) {
        const u32 body = s.m.function([&, round](Script& t) {
            Game g(t);
            g.heap = game.heap;
            std::vector<const Archive*> asked;
            const u32 first = dice() % archives.size(), n = 1 + dice() % 25;
            for (u32 i = 0; i < n; ++i) {
                asked.push_back(&archives[(first + i) % archives.size()]);
                g.request(*asked.back());
            }
            t.call("OSSleepTicks", {60750 * u32(dice() % 60), 0});
            // An async read into memory of our own, cancelled at some point.
            const u32 info = t.room(0x60), to = (t.room(4096 + 32) + 31) & ~31u;
            const Archive& a = archives[dice() % archives.size()];
            need(t.call("DVDOpen", {t.string("/" + a.path), info}), "open");
            t.call("DVDReadAsyncPrio", {info, to, std::min((a.size + 31) & ~31u, 2048u), 0, 0, 2});
            if (dice() % 2) t.call("OSSleepTicks", {60750 * u32(dice() % 30), 0});
            t.call("DVDCancel", {info});
            if (round % 3 == 0) {
                for (const Archive* one : asked) g.check(*one, g.receive(*one));
            }
            g.end_scene();
            t.call("FileLoader::clearRequestFileInfo(bool)", {1}, s.m.load<u32>(s.m.symbol("SingletonHolder<FileLoader>::sInstance")));
            return 0;
        });
        s.call(body);
        need(game.free_bytes() == empty, text("round %d left %u bytes behind", round, empty - game.free_bytes()));
        if (s.m.log.size() > 4000) before += count(), s.m.log.clear();
    }
    given_up = before + count();
    stop = true;
    while (ended < 2) s.call("OSSleepTicks", {60750, 0});
    need(given_up >= 10, text("only %u loads were given up in the middle", given_up));
    need(reads > 100, text("only %u reads beside them", reads));
    s.m.say(text("%u loads given up in the middle, %u reads beside them", given_up, reads));
    return 0;
}

u32 test_full(Script& s) {
    Game game(s);
    game.open_heap(24 * 1024);
    for (const Archive& a : archives) game.request(a);
    for (const Archive& a : archives) game.receive(a);
    return 0;
}

// The scene's heaps as the game has them, in the fields of HeapMemoryWatcher.
struct Scene {
    enum { kFiles = 0x10, kNapa = 0x14, kGddr = 0x18 };
    Script& s;
    Machine& m;
    u32 heaps, root;

    explicit Scene(Script& script) : s(script), m(script.m), heaps(m.load<u32>(m.symbol("SingletonHolder<HeapMemoryWatcher>::sInstance"))), root(m.load<u32>(heaps + 0x0C)) {}

    u32 heap(u32 which) { return m.load<u32>(heaps + which); }
    u32 room(u32 of) { return s.call("JKRSolidHeap::do_getFreeSize()", {}, of); }
    u32 root_room() { return s.call("JKRExpHeap::do_getTotalFreeSize()", {}, root); }
    void open(u32 which, u32 bytes) {
        const u32 made = s.call("JKRSolidHeap::create(unsigned long, JKRHeap*, bool)", {bytes, root, 0});
        need(made, "no heap");
        m.store<u32>(heaps + which, made);
    }
    void start(u32 gddr) {
        open(kNapa, 4096);
        open(kGddr, gddr);
    }
    void forget(u32 which) { s.call("FileLoader::removeHolderIfIsEqualHeap(JKRHeap*)", {heap(which)}, m.load<u32>(m.symbol("SingletonHolder<FileLoader>::sInstance"))); }
    void close(u32 which) {
        s.call("JKRSolidHeap::do_destroy()", {}, heap(which));
        m.store<u32>(heaps + which, 0);
    }
    // As GameSystemSceneController::destroyScene does it: the files stay when the same stage comes again.
    void end(bool same_stage) {
        forget(kNapa);
        if (!same_stage) forget(kFiles), close(kFiles);
        close(kNapa);
        close(kGddr);
    }
    void request(const Archive& a) { s.call("MR::mountAsyncArchive(char const*, JKRHeap*)", {s.string("/" + a.path), heap(kFiles)}); }  // what getAproposHeapForSceneArchive says
    u32 receive(const Archive& a) { return s.call("MR::receiveArchive(char const*)", {s.string("/" + a.path)}); }
    bool mounted(const Archive& a) { return s.call("MR::isMountedArchive(char const*)", {s.string("/" + a.path)}) & 0xFF; }
    void done() { s.call("FileLoader::clearRequestFileInfo(bool)", {1}, m.load<u32>(m.symbol("SingletonHolder<FileLoader>::sInstance"))); }
    u32 lies(u32 archive) { return s.call("JKRHeap::findFromRoot(void*)", {m.load<u32>(archive + 0x64)}); }
    // Every file as it should be, and the heap it says it is in is the one that it lies in.
    void lies_in(const Archive& a, u32 which) {
        const u32 archive = receive(a), out = s.room(8);
        Game(s).check(a, archive);
        s.call("MR::getMountedArchiveAndHeap(char const*, JKRArchive**, JKRHeap**)", {s.string("/" + a.path), out, out + 4});
        const u32 real = lies(archive);
        need(m.load<u32>(out) == archive && m.load<u32>(out + 4) == real && real == heap(which),
             a.path + text(" is in heap %08x and said to be in %08x; it should be %08x", real, m.load<u32>(out + 4), heap(which)));
    }
};

// The pictures of an archive in the pack that others may have too: their numbers and sizes.
std::map<u64, u32> pictures_in(const Archive& a) {
    std::map<u64, u32> ids;
    const u8* const p = pack.data() + a.at;
    const auto half = [&](u32 at) { return static_cast<u32>(p[at] | p[at + 1] << 8); };
    const auto word = [&](u32 at) { return half(at) | half(at + 2) << 16; };
    const u32 end = 32 + 12 * half(6) + 20 * (half(8) + half(10)) + word(12);
    for (u32 at = end + 16; end < a.size && at < a.size; at += 24) {
        const u64 id = word(at) | static_cast<u64>(word(at + 4)) << 32;
        if (id) ids[id] = word(at + 8);
    }
    return ids;
}

// How many bytes of an archive's pictures are in these too. With them loaded, it takes that much less than alone.
u32 shared_with(const Archive& a, const std::set<const Archive*>& others) {
    u32 bytes = 0;
    for (const auto& [id, size] : pictures_in(a)) {
        bytes += std::any_of(others.begin(), others.end(), [&, number = id](const Archive* one) { return pictures_in(*one).count(number) != 0; }) ? size : 0;
    }
    return bytes;
}

u32 test_rooms(Script& s) {
    const auto run = [&](std::function<void(Scene&)> what) {  // what it puts on the stack goes away with it
        const u32 body = s.m.function([&](Script& t) {
            Scene scene(t);
            const u32 before = scene.root_room();
            what(scene);
            scene.done();
            need(scene.root_room() == before, text("%d bytes were left behind", static_cast<int>(before - scene.root_room())));
            return 0;
        });
        s.call(body);
    };
    // What each takes alone, with what the game keeps beside it: next to others it may borrow their pictures.
    std::map<const Archive*, u32> takes;
    std::vector<const Archive*> by_size;
    for (const Archive& a : archives) {
        run([&](Scene& scene) {
            scene.open(Scene::kFiles, 6 * 1024 * 1024);
            scene.start(4096);
            const u32 before = scene.room(scene.heap(Scene::kFiles));
            scene.request(a);
            need(scene.receive(a), "it isn't there");
            takes[&a] = before - scene.room(scene.heap(Scene::kFiles)) + 256;  // more than any alignment
            by_size.push_back(&a);
            scene.end(false);
        });
    }
    std::sort(by_size.begin(), by_size.end(), [&](const Archive* a, const Archive* b) { return takes[a] > takes[b]; });
    // A large one, the next in size and a small one. None borrows from the others, so below each takes what it takes alone
    const auto first_of = [&](auto from, auto to, const std::set<const Archive*>& others) -> const Archive& {
        const auto at = std::find_if(from, to, [&](const Archive* a) { return !others.count(a) && !shared_with(*a, others); });
        need(at != to, "the made-up pack has no three archives without common pictures");
        return **at;
    };
    const Archive& one = *by_size[0];
    const Archive& two = first_of(by_size.begin(), by_size.end(), {&one});
    const Archive& small = first_of(by_size.rbegin(), by_size.rend(), {&one, &two});
    const u32 large = takes[&one];
    need(takes[&small] * 4 < takes[&two], "the made-up pack has no small archive");

    // It fits only the other heap. A small one that comes later still goes to the first.
    run([&](Scene& scene) {
        scene.open(Scene::kFiles, large / 2);
        scene.start(large + 1024);
        scene.request(one);
        scene.request(small);
        scene.lies_in(one, Scene::kGddr);
        scene.lies_in(small, Scene::kFiles);
        scene.end(false);
        need(!scene.mounted(one) && !scene.mounted(small), "an archive outlived its heap");
    });
    // It fits only the first one, and only without what is kept free there.
    run([&](Scene& scene) {
        scene.open(Scene::kFiles, large + 1024);
        scene.start(4096);
        scene.request(one);
        scene.lies_in(one, Scene::kFiles);
        scene.end(false);
    });
    // Less than a ninth would stay free in the first heap. It goes to the other while a ninth of that stays free, else to the first if 12 KB
    // for each file stay there, else to the other after all.
    run([&](Scene& scene) {
        need(large > 9 * 16 * 1024, "the made-up pack has no archive that is large enough for this");
        const struct { u32 files, gddr, which; } cases[] = {{16 * 1024, large, Scene::kGddr}, {16 * 1024, 1024, Scene::kFiles}, {8 * 1024, 1024, Scene::kGddr}};
        for (const auto& one_case : cases) {
            scene.open(Scene::kFiles, large + one_case.files);
            scene.start(large + one_case.gddr);
            scene.request(one);
            scene.lies_in(one, one_case.which);
            scene.end(false);
        }
    });
    // The 24 largest, one after another. A stage with room in the other heap is laid out as if there were only the ninth. In one without, files
    // that would have gone there come to the first, and 12 KB for each stay free.
    u32 sum = 0;
    const size_t many = std::min<size_t>(24, by_size.size());
    std::set<const Archive*> largest;
    for (size_t i = 0; i < many; ++i) sum += takes[by_size[i]] - shared_with(*by_size[i], largest), largest.insert(by_size[i]);
    for (const bool tight : {false, true}) {
        run([&](Scene& scene) {
            const u32 size = sum / 10 * 7, ninth = size / 9, unsure = 1024;  // the room for an archive isn't only its own
            scene.open(Scene::kFiles, size);
            scene.start(tight ? sum / 10 * 4 : 2 * sum);
            u32 first = 0, other = 0, more = 0, borrowers = 0;
            std::set<const Archive*> in_files, in_both;
            for (size_t i = 0; i < many; ++i) {
                const Archive& a = *by_size[i];
                const u32 before = scene.room(scene.heap(Scene::kFiles)), before_other = scene.room(scene.heap(Scene::kGddr));
                scene.request(a);
                const u32 archive = scene.receive(a);
                need(archive, "it isn't there");
                const u32 after = scene.room(scene.heap(Scene::kFiles)), after_other = scene.room(scene.heap(Scene::kGddr));
                const bool here = scene.lies(archive) == scene.heap(Scene::kFiles);
                scene.lies_in(a, here ? Scene::kFiles : Scene::kGddr);
                // What it takes with the others there: in the first heap it borrows only from that one, in the other from both
                const u32 needs = takes[&a] - shared_with(a, in_files), needs_other = takes[&a] - shared_with(a, in_both);
                const u32 took = before + before_other - after - after_other, should = here ? needs : needs_other;
                need(took <= should + unsure && should <= took + unsure, a.path + text(" took %u bytes, not %u", took, should));
                borrowers += should != takes[&a];
                in_both.insert(&a);
                if (here) in_files.insert(&a);
                ++(here ? first : other);
                if (here && after + unsure < ninth) {
                    ++more;
                    need(after + unsure >= first * 12 * 1024, text("%u bytes are left for %u files", after, first));
                }
                if (!here && !tight) need(before < needs + ninth + unsure, a.path + " should be in the first heap, which had room");
            }
            need(first && other && (more != 0) == tight, text("%u files in the first heap, %u of them by the 12 KB, %u in the other", first, more, other));
            printf("rooms: a stage %s: %u files in scene.files, %u of them in what is kept free otherwise, %u in scene.gddr; %u borrow pictures\n", tight ? "that is tight" : "with room", first, more, other, borrowers);
            scene.end(false);
        });
    }
    // Many are asked for at once, in any order. The other heap has room for the largest and hardly more, so it may not go to the ones before.
    {
        std::mt19937 order(3);
        std::vector<const Archive*> asked(by_size.begin(), by_size.begin() + static_cast<long>(many));
        u32 moved = 0;
        for (int round = 0; round < 12; ++round) {
            std::shuffle(asked.begin(), asked.end(), order);
            if (round < 2) std::iter_swap(std::find(asked.begin(), asked.end(), by_size[0]), asked.end() - 1);  // the largest is the last
            run([&](Scene& scene) {
                scene.open(Scene::kFiles, sum - large + large / 16);
                scene.start(large + large / 16);
                const size_t said = scene.m.log.size();
                for (const Archive* a : asked) scene.request(*a);
                for (const Archive* a : asked) Game(scene.s).check(*a, scene.receive(*a));
                for (size_t i = said; i < scene.m.log.size(); ++i) moved += scene.m.log[i].find(" makes room for ") != std::string::npos;
                scene.end(false);
            });
        }
        need(moved, "no archive ever made room for another: this shows nothing");
        printf("rooms: %zu archives fit in 12 orders; %u times one made room for those that waited\n", asked.size(), moved);
    }
    // Two wait, and there is room for one in each: a ninth of the first heap is kept free (scene_files.cpp). Then the same stage again, ten times over: what is in the first heap stays, the other comes
    // again, and nothing gets less.
    run([&](Scene& scene) {
        scene.open(Scene::kFiles, large + large / 8 + takes[&two] / 2);
        scene.start(large + 1024);
        scene.request(one);
        scene.request(two);
        scene.lies_in(one, Scene::kFiles);
        scene.lies_in(two, Scene::kGddr);
        const u32 left = scene.room(scene.heap(Scene::kFiles)), all = scene.root_room();
        for (int round = 0; round < 10; ++round) {
            scene.done();
            scene.end(true);
            need(scene.mounted(one) && !scene.mounted(two), "the wrong archive went with the scene");
            scene.start(large + 1024);
            scene.request(one);  // the game asks for all of them again
            scene.request(two);
            need(scene.receive(two), "it didn't come again");
            need(scene.room(scene.heap(Scene::kFiles)) == left && scene.root_room() == all, text("round %d left something behind", round));
        }
        scene.lies_in(one, Scene::kFiles);
        scene.lies_in(two, Scene::kGddr);
        scene.end(false);
        need(!scene.mounted(one) && !scene.mounted(two), "an archive outlived its heap");
    });
    // A file that is removed is forgotten in the list of requests too, or the end of loading waits for an entry that is gone. While it is
    // still on its way, and later. Removing it twice does nothing.
    run([&](Scene& scene) {
        scene.open(Scene::kFiles, 2 * large);
        scene.start(4096);
        const u32 name = scene.s.string("/" + small.path);
        for (int round = 0; round < 6; ++round) {
            scene.s.call("MR::loadAsyncToMainRAM(char const*, unsigned char*, JKRHeap*, JKRDvdRipper::EAllocDirection)", {name, 0, scene.heap(Scene::kFiles), 1});
            if (round & 1) need(scene.s.call("MR::receiveFile(char const*)", {name}), "it didn't come again");
            if (round & 2) scene.s.call("OSSleepTicks", {60750 * 2, 0});
            scene.s.call("MR::removeFileConsideringLanguage(char const*)", {name});
            need(!(scene.s.call("MR::isLoadedFile(char const*)", {name}) & 0xFF), "a removed file is still there");
            scene.s.call("MR::removeFileConsideringLanguage(char const*)", {name});
            if (round == 3) scene.done();
        }
        scene.done();
        scene.end(false);
    });
    // The scene ends while files are on their way that may go to either heap.
    std::mt19937 dice(7);
    for (int round = 0; round < 40; ++round) {
        run([&](Scene& scene) {
            const bool same = round % 2;
            scene.open(Scene::kFiles, large + large / 8 + takes[&two] / 2);
            scene.start(2 * large + 4096);
            scene.request(one);
            scene.request(two);
            scene.request(small);
            scene.s.call("OSSleepTicks", {60750 * u32(dice() % 40), 0});
            scene.end(same);
            if (!same) return;
            scene.start(2 * large + 4096);
            for (const Archive* a : {&one, &two, &small}) scene.request(*a);
            for (const Archive* a : {&one, &two, &small}) Game(scene.s).check(*a, scene.receive(*a));
            scene.end(false);
        });
    }
    return 0;
}

// Archives that share pictures (src/sdk/dvd/shared.h): two of the made-up pack, the smaller of which has nothing of its own but its list
// and files, because all its pictures are in the larger one too.
struct Shared {
    u32 id[2], size, address;
    bool borrowed;
};

std::vector<Shared> pictures_of(Machine& m, u32 list, u32 size) {
    std::vector<Shared> out;
    const u32 end = list + 32 + 12 * m.load<u16>(list + 6) + 20 * (m.load<u16>(list + 8) + m.load<u16>(list + 10)) + m.load<u32>(list + 12);
    if (end == list + size) return out;
    for (u32 i = 0; i < m.load<u32>(end); ++i) {
        const u32 row = end + 16 + 24 * i;
        out.push_back({{m.load<u32>(row), m.load<u32>(row + 4)}, m.load<u32>(row + 8), m.load<u32>(row + 12), m.load<u16>(row + 22) == 0xFFFF});
    }
    return out;
}

struct Pair {
    const Archive *lender = nullptr, *borrower = nullptr;
    u32 bytes = 0;  // that the borrower needn't have
};

// Two archives of which one has the other's pictures and is larger by more. rewritten: pictures that bend others, to which the console writes
Pair find_pair(bool rewritten = false) {
    Pair pair;
    const auto takes = [](const Archive& a) {
        u32 cpu_gpu[2];
        memcpy(cpu_gpu, pack.data() + a.at + 0x18, sizeof cpu_gpu);
        return a.size + cpu_gpu[0] + cpu_gpu[1];
    };
    std::vector<std::map<u64, u32>> all;
    for (const Archive& a : archives) all.push_back(pictures_in(a));
    for (size_t i = 0; i < all.size(); ++i) {
        for (size_t j = 0; j < all.size(); ++j) {
            u32 bytes = 0;
            for (const auto& [id, size] : all[j]) bytes += all[i].count(id) && id >> 63 == rewritten ? size : 0;
            if (i == j || bytes != shared_with(archives[j], {&archives[i]}) || bytes <= pair.bytes || takes(archives[i]) < takes(archives[j]) + 4096) continue;
            pair = {&archives[i], &archives[j], bytes};
        }
    }
    need(pair.bytes >= 8192, "the made-up pack has no two archives with equal pictures");
    return pair;
}

// How many of an archive's pictures lie in the other's memory. Every other one has to be its own.
u32 borrowed_from(Scene& scene, const Archive& a, const Archive* other) {
    const u32 list = scene.m.load<u32>(scene.receive(a) + 0x64);
    std::set<u32> there;
    if (other) {
        for (const Shared& one : pictures_of(scene.m, scene.m.load<u32>(scene.receive(*other) + 0x64), other->size)) there.insert(one.address);
    }
    u32 n = 0;
    for (const Shared& one : pictures_of(scene.m, list, a.size)) {
        need(one.borrowed == (there.count(one.address) != 0), a.path + ": a picture is borrowed and lies elsewhere");
        n += one.borrowed;
    }
    return n;
}

u32 test_pair(Script& s, const Pair& pair) {
    const Archive &big = *pair.lender, &small = *pair.borrower;
    const auto run = [&](std::function<void(Scene&)> what) {
        const u32 body = s.m.function([&](Script& t) {
            Scene scene(t);
            const u32 before = scene.root_room();
            what(scene);
            scene.done();
            need(scene.root_room() == before, text("%d bytes were left behind", static_cast<int>(before - scene.root_room())));
            need(!scene.m.load<u32>(scene.m.symbol("gxb::dvd::(anonymous namespace)::lists")), "a list of pictures outlived its heap");
            return 0;
        });
        s.call(body);
    };
    const auto room = [](Scene& scene, u32 which) { return scene.room(scene.heap(which)); };
    u32 alone = 0, both = 0, first = 0;
    run([&](Scene& scene) {  // each by itself
        scene.open(Scene::kFiles, 4 * 1024 * 1024);
        scene.start(4096);
        const u32 before = room(scene, Scene::kFiles);
        scene.request(small);
        need(!borrowed_from(scene, small, nullptr), "it borrows from nobody");
        alone = before - room(scene, Scene::kFiles);
        scene.end(false);
    });
    run([&](Scene& scene) {  // the second one takes less, by the pictures; both are right
        scene.open(Scene::kFiles, 4 * 1024 * 1024);
        scene.start(4096);
        const u32 before = room(scene, Scene::kFiles);
        scene.request(big);
        need(scene.receive(big), "it isn't there");
        first = before - room(scene, Scene::kFiles);
        scene.request(small);
        need(borrowed_from(scene, small, &big) > 0, "nothing was borrowed");
        both = before - room(scene, Scene::kFiles);
        const u32 want = first + alone - pair.bytes;
        need(both >= want && both < want + 256, text(  // more than any alignment
                 "%u bytes for both, %u and %u alone, %u shared", both, first, alone, pair.bytes));
        scene.lies_in(big, Scene::kFiles);
        scene.lies_in(small, Scene::kFiles);
        // The heap goes, and FileHolder frees the lender first
        scene.end(false);
    });
    run([&](Scene& scene) {  // there is room for the second one only because it borrows
        scene.open(Scene::kFiles, both + 1024);
        scene.start(512);
        scene.request(big);
        scene.request(small);
        scene.lies_in(big, Scene::kFiles);
        scene.lies_in(small, Scene::kFiles);
        scene.end(false);
    });
    run([&](Scene& scene) {  // the lender stays with the stage's files, the borrower goes with the scene and comes again
        scene.open(Scene::kFiles, first + 1024);
        scene.start(alone + 1024);
        scene.request(big);
        scene.lies_in(big, Scene::kFiles);
        for (int round = 0; round < 5; ++round) {
            scene.request(small);
            scene.lies_in(small, Scene::kGddr);
            need(borrowed_from(scene, small, &big) > 0, "nothing was borrowed from the heap that stays");
            scene.done();
            scene.end(true);
            need(scene.mounted(big) && !scene.mounted(small), "the wrong archive went with the scene");
            Game(scene.s).check(big, scene.receive(big));
            scene.start(alone + 1024);
        }
        scene.end(false);
    });
    run([&](Scene& scene) {  // the other way round: what lies in the heap that goes first lends nothing to the one that stays
        scene.open(Scene::kFiles, alone + 1024);
        scene.start(first + 1024);
        scene.request(big);
        scene.lies_in(big, Scene::kGddr);
        scene.request(small);
        scene.lies_in(small, Scene::kFiles);
        need(!borrowed_from(scene, small, nullptr), "it borrowed from a heap that goes first");
        scene.done();
        scene.end(true);
        Game(scene.s).check(small, scene.receive(small));
        scene.start(4096);
        scene.end(false);
    });
    // Given up at any moment, with one of the two there or both on their way. Then again, in the memory that was used before.
    std::mt19937 dice(11);
    for (int round = 0; round < 60; ++round) {
        run([&](Scene& scene) {
            scene.open(Scene::kFiles, both + 1024);
            scene.start(first + alone + 1024);
            scene.request(big);
            if (round % 3) need(scene.receive(big), "it isn't there");
            scene.request(small);
            scene.s.call("OSSleepTicks", {60750 * u32(dice() % 24), 0});
            const bool same = round % 2;
            scene.end(same);
            if (!same) return;
            scene.start(first + alone + 1024);
            for (const Archive* a : {&small, &big}) scene.request(*a);
            for (const Archive* a : {&small, &big}) Game(scene.s).check(*a, scene.receive(*a));
            scene.end(false);
        });
    }
    // Given up right after it has borrowed: nothing may be left of it, in the memory or in the lists
    const std::string name = "gxb::dvd::borrow(gxb::arc::Pictures*, JKRHeap const*, unsigned long&)";
    const u32 at = s.m.symbol(name);
    const u8 first_byte = s.m.memory[at];
    u32 given_up = 0;
    bool armed = false;
    s.m.replace(name, [&](Script& t) {
        const u8 trap = std::exchange(t.m.memory[at], first_byte);
        const u32 count = t.call(at, {t.arg(0), t.arg(1), t.arg(2)});
        if (armed && count) ++given_up, t.call("OSSleepTicks", {60750 * 30, 0});  // time for the scene to end
        t.m.memory[at] = trap;
        return count;
    });
    for (const bool stays : {true, false, true}) {
        run([&](Scene& scene) {
            scene.open(Scene::kFiles, stays ? first + 1024 : both + 2048);
            scene.start(alone + 1024);
            scene.request(big);
            scene.lies_in(big, Scene::kFiles);
            armed = true;
            const u32 want = given_up + 1;
            scene.request(small);
            while (given_up < want) scene.s.call("OSSleepTicks", {60750, 0});
            armed = false;
            scene.end(true);
            Game(scene.s).check(big, scene.receive(big));
            if (stays) {
                scene.start(alone + 1024);
                scene.request(small);
                scene.lies_in(small, Scene::kGddr);
                need(borrowed_from(scene, small, &big) > 0, "nothing was borrowed after a load that was given up");
            } else {
                scene.start(512);
            }
            scene.end(false);
        });
    }
    u32 logged = 0;
    for (const std::string& line : s.m.log) logged += line.find(small.path + ": given up") != std::string::npos;
    need(logged >= 3, text("only %u loads were given up after borrowing", logged));
    s.m.memory[at] = first_byte;
    s.m.say(text("%s has %u bytes of pictures that %s has too; %u loads given up", small.path.c_str(), pair.bytes, big.path.c_str(), given_up));
    return 0;
}

u32 test_shared(Script& s) {
    for (const bool rewritten : {false, true}) test_pair(s, find_pair(rewritten));
    return 0;
}

// The lender's memory goes, and the borrower stays: never done by the game, so it ends with a message.
u32 test_lender(Script& s) {
    const Pair pair = find_pair();
    Scene scene(s);
    scene.open(Scene::kFiles, 4 * 1024 * 1024);
    scene.start(4096);
    scene.request(*pair.lender);
    const u32 archive = scene.receive(*pair.lender);
    scene.request(*pair.borrower);
    scene.receive(*pair.borrower);
    const u32 list = scene.m.load<u32>(archive + 0x64);
    u32 end = list;
    for (const Shared& one : pictures_of(scene.m, list, pair.lender->size)) end = std::max(end, one.address + one.size);
    s.call("gxb::dvd::forget(void const*, unsigned long)", {list, end - list});
    return 0;
}

// Somebody writes to a borrowed picture. A developer build finds out when it goes. But one that bends others is rewritten when it is used.
u32 test_written(Script& s) {
    for (const bool rewritten : {true, false}) {
        const Pair pair = find_pair(rewritten);
        Scene scene(s);
        scene.open(Scene::kFiles, 4 * 1024 * 1024);
        scene.start(4096);
        scene.request(*pair.lender);
        scene.receive(*pair.lender);
        scene.request(*pair.borrower);
        u32 borrowed = 0;
        for (const Shared& one : pictures_of(scene.m, scene.m.load<u32>(scene.receive(*pair.borrower) + 0x64), pair.borrower->size)) {
            if (one.borrowed) scene.m.memory[one.address + one.size - 1] ^= 1, ++borrowed;
        }
        need(borrowed, "nothing was borrowed");
        scene.end(false);
        scene.done();
        if (rewritten) scene.m.say("a picture that bends others may be written to");
    }
    return 0;
}

u32 test_neither(Script& s) {
    Scene scene(s);
    scene.open(Scene::kFiles, 8 * 1024);
    scene.start(4 * 1024);
    const Archive& a = *std::max_element(archives.begin(), archives.end(), [](const Archive& x, const Archive& y) { return x.size < y.size; });
    scene.request(a);
    scene.receive(a);
    return 0;
}

// Far from the front of the pack: what comes right after the start's own files is already in the reader's buffer.
const Archive& last() {
    return *std::max_element(archives.begin(), archives.end(), [](const Archive& a, const Archive& b) { return a.at < b.at; });
}

u32 test_damage(Script& s) {
    Game game(s);
    game.open_heap(1024 * 1024);
    const Archive& a = last();
    std::vector<u8>& disk = s.m.files["GALAXY.GXP"];
    u32 entry = a.at + 32 + 12 * disk[a.at + 6];
    while (disk[entry + 19] & 2) entry += 20;  // folders
    disk[entry + 14] ^= 0x40;                  // where its first file is
    game.request(a);
    game.receive(a);
    return 0;
}

u32 test_unread(Script& s) {
    Game game(s);
    game.open_heap(1024 * 1024);
    s.m.disk_good = [](u32, u32) { return false; };
    game.request(last());
    game.receive(last());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 5) return 2;
    const std::string what = argv[4];
    int code = 1;
    Console console(argv[1]);
    std::ifstream file(argv[2], std::ios::binary);
    pack = {std::istreambuf_iterator<char>(file), {}};
    console.files["GALAXY.GXP"] = pack;
    read_expected(argv[3]);
    bool done = false;
    console.replace("GameSystemFontHolder::createFontFromEmbeddedData()", [&](Script& s) {
        const u32 result = what == "all" ? test_all(s) : what == "cancel" ? test_cancel(s) : what == "full" ? test_full(s) :
                           what == "rooms" ? test_rooms(s) : what == "neither" ? test_neither(s) : what == "shared" ? test_shared(s) :
                           what == "lender" ? test_lender(s) : what == "written" ? test_written(s) : what == "damage" ? test_damage(s) : test_unread(s);
        done = true;
        return result;
    });
    try {
        console.power_on();
        console.run([&] { return done; });
        printf("%s: %u files checked in %zu archives, %u unpacked, %u disk reads\n", what.c_str(), files_checked, archives.size(), files_unpacked, console.disk_reads);
        code = getenv("GXB_LOG") ? 4 : 0;
    } catch (const Stopped& e) {
        printf("stopped: %s\n", console.stopped.empty() ? e.what() : console.stopped.c_str());
        code = 3;
    } catch (const std::exception& e) {
        printf("wrong: %s\n", e.what());
    }
    for (size_t i = getenv("GXB_LOG") || console.log.size() < 5 ? 0 : console.log.size() - 5; code != 0 && i < console.log.size(); ++i) {
        printf("  %s\n", console.log[i].c_str());
    }
    fflush(stdout);
    _exit(code);  // threads of scripts may still wait
}

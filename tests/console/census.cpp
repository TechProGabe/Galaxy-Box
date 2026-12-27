// SPDX-License-Identifier: GPL-3.0-or-later
#include "census.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace {

// JKRHeap, JKRSolidHeap and JKRExpHeap, as src/port/layout_asserts.cpp and Petari's headers have them.
enum : u32 { kOwner = 0x20, kLocks = 0x24, kStart = 0x30, kEnd = 0x34, kSize = 0x38, kSolidFree = 0x6C, kSolidHead = 0x70, kSolidTail = 0x74, kFreeList = 0x78 };
enum : u32 { kBlockSize = 4, kBlockNext = 12, kBlockHead = 16 };
enum : u32 { kHeapHead = 0x80 };  // at least so much of a heap's block is the heap itself
enum : u32 { kReadTo = 8 };  // GxbPackRead::to

constexpr u32 kMB = 1u << 20, kAbove = 0x80000000u + 64 * kMB;
// What each heap gets on top of its line in the ledger, with `more`, and in which of the Wii's two regions it lies.
const struct More { const char* id; u32 region, bytes; } kMore[] = {
    {"stationed.napa", 0, 12 * kMB}, {"scene.napa", 0, 20 * kMB},
    {"stationed.gddr", 1, 24 * kMB}, {"scene.files", 1, 24 * kMB}, {"scene.gddr", 1, 16 * kMB},
};

}  // namespace

Census::Census(Console& console, bool more, const std::string& less) : k_(console), solid_(k_.symbol("vtable for JKRSolidHeap") + 8), exp_(k_.symbol("vtable for JKRExpHeap") + 8), current_(k_.symbol("gxb::os::(anonymous namespace)::current")) {
    more_room(more, less);
    for (const char* name : {"JKRExpHeap::create(unsigned long, JKRHeap*, bool)", "JKRSolidHeap::create(unsigned long, JKRHeap*, bool)"}) makers_.insert(k_.symbol(name));
    const char* const unit = "JKRUnitHeap::create(unsigned long, unsigned long, unsigned long, JKRHeap*, bool)";
    if (k_.has(unit)) units_.insert(k_.symbol(unit));
    k_.observe_too("gxb_mem_watch", [this, less](Thread& t) {
        const u32 at = Machine::arg(t, 1);
        // The scene's two heaps get what is left of their regions, so nobody asks for their size: here all but so much is in use from the start
        const std::string id = k_.string(Machine::arg(t, 0));
        if (k_.load<u32>(at) == solid_ && less.compare(0, id.size() + 1, id + ":") == 0) {
            const u32 left = static_cast<u32>(atoi(less.c_str() + id.size() + 1)) & ~15u, free = k_.load<u32>(at + kSolidFree);
            if (left < free) k_.store<u32>(at + kSolidHead, k_.load<u32>(at + kSolidHead) + free - left), k_.store<u32>(at + kSolidFree, left);
        }
        Heap& heap = heaps_[at] = Heap();
        heap.id = k_.string(Machine::arg(t, 0));
        heap.has = on_console(heap, room(at).size);
        heap.first_size = k_.load<u32>(at + kSize);
        look();
    });
    k_.observe_too("gxb_mem_unwatch", [this](Thread& t) { heaps_.erase(Machine::arg(t, 0)); });
    k_.observe_too("gxb_mem_scene_end", [this](Thread& t) { print(Machine::arg(t, 0) ? k_.string(Machine::arg(t, 0)) : ""); });
    for (const char* name : {"JKRExpHeap::do_alloc(unsigned long, int)", "JKRSolidHeap::do_alloc(unsigned long, int)"}) {
        k_.observe_too(name, [this](Thread& t) {
            finished(t.cpu.r[ECX]);
            asked_[&t].push_back({t.cpu.r[ECX], Machine::arg(t, 0), chain(t), runs(t, makers_)});
            const u32 back = k_.load<u32>(t.cpu.r[ESP]);
            if (!returns_.insert(back).second) return;
            k_.observe_at_too(back, [this](Thread& s) {
                std::vector<Asked>& asked = asked_[&s];
                if (asked.empty()) return;
                const Asked done = asked.back();
                asked.pop_back();
                if (s.cpu.r[EAX]) took(done, s.cpu.r[EAX]);
            });
        });
    }
    // A heap in a block of another often gets all that is left, for a while. What is free inside of it isn't used.
    k_.observe_too("JKRHeap::JKRHeap(void*, unsigned long, JKRHeap*, bool)", [this](Thread& t) {
        const u32 at = t.cpu.r[ECX], bytes = Machine::arg(t, 1);
        if (!around(at)) return;
        if (!blocks_.count(at) || inner_.count(at)) return void(inner_[at] = bytes);
        // Two kinds stay as full as they are now: equal pieces, all set aside, and the one of src/sdk/particle/pool.cpp, which only fills a place
        if (bytes && !runs(t, units_)) throw std::runtime_error("a heap in a block that counts as full, because none of the functions known to make one asked for it");
    });
    k_.observe_too("JKRExpHeap::do_free(void*)", [this](Thread& t) {
        const u32 at = Machine::arg(t, 0);
        const auto block = blocks_.find(at);
        if (block != blocks_.end()) gave(at, at + block->second.bytes);
    });
    k_.observe_too("JKRExpHeap::do_resize(void*, unsigned long)", [this](Thread& t) {
        finished(Machine::arg(t, 0));  // JKRExpHeap::adjustSize() and JKRSolidHeap's
        const auto block = blocks_.find(Machine::arg(t, 0));
        if (block == blocks_.end()) return;
        const u32 bytes = Machine::arg(t, 1);
        Heap* heap = block->second.file ? around(block->first) : nullptr;
        if (heap) heap->files += bytes - block->second.bytes;
        block->second.bytes = bytes;
    });
    for (const char* name : {"JKRExpHeap::do_freeAll()", "JKRSolidHeap::do_freeAll()"}) {
        k_.observe_too(name, [this](Thread& t) { gave(k_.load<u32>(t.cpu.r[ECX] + kStart), k_.load<u32>(t.cpu.r[ECX] + kEnd)); });
    }
    k_.observe_too("JKRSolidHeap::do_freeTail()", [this](Thread& t) {
        gave(k_.load<u32>(t.cpu.r[ECX] + kSolidTail), k_.load<u32>(t.cpu.r[ECX] + kEnd));
    });
    const char* const parser = "ScenarioDataParser::ScenarioDataParser(char const*)";
    if (k_.has(parser)) k_.observe_too(parser, [this](Thread& t) { scenarios_ = t.cpu.r[ECX]; });
    for (const char* name : {"gxbLoadFile(char const*, unsigned char*, JKRHeap*, bool)", "gxbLoadArchive(long, JKRHeap*, bool)"}) {
        if (!k_.has(name)) continue;
        k_.observe_too(name, [this](Thread& t) {
            const u32 back = k_.load<u32>(t.cpu.r[ESP]);
            if (!returns_.insert(back).second) return;
            k_.observe_at_too(back, [this](Thread& s) {
                if (!s.cpu.r[EAX]) return;
                // "[load] PATH: 12 bytes in 1 files, ...", which is the last that it does
                for (size_t i = k_.log.size(); i-- > 0 && i + 8 > k_.log.size();) {
                    const std::string& line = k_.log[i];
                    const size_t end = line.find(": ");
                    if (line.compare(0, 7, "[load] ") || end == std::string::npos || line.find(" bytes in ", end) == std::string::npos) continue;
                    files_[s.cpu.r[EAX]] = line.substr(7, end - 7);
                    note_tables(s.cpu.r[EAX], line.substr(7, end - 7));
                    return;
                }
            });
        });
    }
    watch_pools();
    // Whole sectors go straight from the disk to where they stay; the ends of a file, and small ones, are copied there.
    k_.disk_gave = [this](u32 to, u32) { filled(to); };
    const char* const submit = "gxb::pack::Reader<gxb::pack::Os>::submit(GxbPackRead&)";
    if (k_.has(submit)) {
        // There is only one reader. With a profile the linker leaves `this` out, and the read is in its register
        const u32 reader = k_.symbol("gxb::pack::reader");
        k_.observe_too(submit, [this, reader](Thread& t) {
            filled(k_.load<u32>((t.cpu.r[ECX] == reader ? Machine::arg(t, 0) : t.cpu.r[ECX]) + kReadTo));
        });
    }
}

Census::Room Census::room(u32 heap) const {
    // Another thread may be in the middle of changing the heap; without a running thread it may be anyone. Then as it was before
    const u32 owner = k_.load<u32>(heap + kOwner);
    const auto before = known_.find(heap);
    if (k_.load<u32>(heap + kLocks) && (!running_ || owner != k_.load<u32>(current_)) && before != known_.end()) return before->second;
    return known_[heap] = read(heap);
}

Census::Room Census::read(u32 heap) const {
    Room room = {k_.load<u32>(heap + kSize), 0, 0};
    const u32 kind = k_.load<u32>(heap);
    const auto inner = inner_.find(heap);
    if (inner != inner_.end() && inner->second) {
        room.size = inner->second;
        room.free = room.piece = room.size - (kind == exp_ ? kBlockHead : 0);
        return room;
    }
    if (kind == solid_) room.free = room.piece = k_.load<u32>(heap + kSolidFree);
    if (kind != exp_) return room;
    const u32 start = k_.load<u32>(heap + kStart), end = k_.load<u32>(heap + kEnd);
    u32 most = room.size / kBlockHead;  // a list that leads back into itself has no end
    for (u32 block = k_.load<u32>(heap + kFreeList); block; block = k_.load<u32>(block + kBlockNext)) {
        if (block < start || block >= end || !most--) {
            if (broken_.insert(heap).second) printf("log [census] the heap at %08x is broken: its list of free blocks leads to %08x\n", heap, block);
            break;
        }
        room.free += k_.load<u32>(block + kBlockSize);
        room.piece = std::max(room.piece, k_.load<u32>(block + kBlockSize));
    }
    return room;
}

// Right after a block was taken. Later would be another thread's turn, and what it finds would depend on when that comes.
void Census::look() {
    for (auto& [at, heap] : heaps_) {
        const u32 used = in_use(at);
        if (used > heap.peak) heap.peak = used, heap.peak_files = heap.files, heap.peak_number = number_;
    }
}

u32 Census::in_use(u32 heap) const {
    const Room all = room(heap);
    u32 used = all.size - all.free;
    for (auto one = inner_.lower_bound(k_.load<u32>(heap + kStart)); one != inner_.end() && one->first < k_.load<u32>(heap + kEnd); ++one) used -= room(one->first).free;
    return used;
}

bool Census::runs(const Thread& t, const std::set<u32>& functions) const {
    return std::any_of(t.cpu.frames.begin(), t.cpu.frames.end(), [&](const auto& frame) { return frame.place >= t.cpu.r[ESP] && functions.count(frame.function); });
}

// Somebody uses this heap now, so what is in its memory is right.
void Census::finished(u32 heap) {
    const auto inner = inner_.find(heap);
    if (inner != inner_.end()) inner->second = 0;
}

void Census::took(const Asked& asked, u32 at) {
    // What was there before is gone, however it went.
    gave(at, at + std::max(asked.bytes, 1u));
    blocks_[at] = {asked.bytes, ++number_, false, asked.chain};
    if (asked.for_heap && around(at)) inner_[at] = asked.bytes - kHeapHead;
    const auto found = heaps_.find(asked.heap);
    if (found != heaps_.end()) ++found->second.allocations;
    look();
    for (auto one = heaps_.begin(); !shrunk_ && one != heaps_.end(); ++one) {
        const u32 size = k_.load<u32>(one->first + kSize);
        shrunk_ = one->second.id == "stationed.gddr" && size && size < one->second.first_size;
    }
    const Heap* const of = shrunk_ ? around(at) : nullptr;
    if (!of || !of->id.compare(0, 6, "scene.")) return;
    // A heap within it has its memory already, and gives back what it lends
    const bool direct = heaps_.count(asked.heap);
    Late& late = late_[{direct ? of->id : of->id + "/inner", asked.chain}];
    late.bytes += asked.bytes, ++late.blocks;
}

std::vector<std::string> Census::names_of(const std::vector<u32>& functions) const {
    static const char* const kHeaps[] = {"JKR", "gxbSceneAlloc(", "(anonymous namespace)::alloc_in(", "operator new", "MR::allocFrom"};
    std::vector<std::string> names;
    for (const u32 function : functions) {
        std::string name = k_.name_of(function);
        name = name.substr(0, name.rfind('+'));
        if (!names.empty() || std::none_of(std::begin(kHeaps), std::end(kHeaps), [&](const char* one) { return !name.compare(0, strlen(one), one); })) names.push_back(name);
    }
    return names;
}

void Census::print_late() const {
    std::map<u32, const std::vector<u32>*> chains;
    for (const auto& [functions, number] : chains_) chains[number] = &functions;
    std::map<std::string, Late> sums;
    for (const auto& [who, late] : late_) {
        const std::vector<std::string> names = names_of(*chains.at(who.second));
        std::string line = who.first + " ";
        for (size_t i = 0; i < names.size() && i < 7; ++i) line += (i ? " < " : "") + names[i];
        sums[line].bytes += late.bytes, sums[line].blocks += late.blocks;
    }
    for (const auto& [line, sum] : sums) printf("late %llu %u %s\n", static_cast<unsigned long long>(sum.bytes), sum.blocks, line.c_str());
}

u32 Census::chain(const Thread& t) {
    std::vector<u32> functions;
    for (auto frame = t.cpu.frames.rbegin(); frame != t.cpu.frames.rend() && functions.size() < 80; ++frame) {
        if (frame->place >= t.cpu.r[ESP]) functions.push_back(frame->function);
    }
    return chains_.emplace(std::move(functions), static_cast<u32>(chains_.size())).first->second;
}

// Three sums of what is in a heap now, files left out: by the function that asked for it, by every function that was running then, and by
// what the scene was making: the outermost function below those that make all of a scene's things.
void Census::print_callers(const std::string& scene, u32 at, const Heap& heap) const {
    struct Sum { u64 bytes = 0; u32 blocks = 0; };
    std::map<u32, Sum> chains;
    const u32 end = k_.load<u32>(at + kEnd);
    for (auto block = blocks_.lower_bound(k_.load<u32>(at + kStart)); block != blocks_.end() && block->first < end; ++block) {
        const auto inner = inner_.lower_bound(block->first);
        if (block->second.file || (inner != inner_.end() && inner->first - block->first < block->second.bytes)) continue;  // of a heap in it, its blocks count
        Sum& sum = chains[block->second.chain];
        sum.bytes += block->second.bytes, ++sum.blocks;
    }
    static const char* const kBelow[] = {"JKR", "gxbSceneAlloc(", "(anonymous namespace)::alloc_in(", "operator new", "MR::allocFrom"};
    static const char* const kMakers[] = {"PlacementInfoOrdered::", "StageDataHolder::", "SceneObjHolder::", "MR::createSceneObj", "GameScene::", "Scene::",
                                          "SceneFunction::", "GameSystemSceneController::", "GameSystem::", "SceneNameObjListExecutor::",
                                          "MR::initLiveActorSystemInfo", "NameObj::initWithoutIter"};
    const auto starts = [](const std::string& name, const auto& all) {
        return std::any_of(std::begin(all), std::end(all), [&](const char* one) { return !name.compare(0, strlen(one), one); });
    };
    const auto name_of = [this](u32 function) {
        const std::string name = k_.name_of(function);
        return name.substr(0, name.rfind('+'));
    };
    std::map<std::string, Sum> sums[3];
    for (const auto& [functions, number] : chains_) {
        const auto found = chains.find(number);
        if (found == chains.end()) continue;
        std::vector<std::string> names;
        for (const u32 function : functions) names.push_back(name_of(function));
        size_t first = 0;
        while (first + 1 < names.size() && starts(names[first], kBelow)) ++first;
        size_t made = first;
        while (made + 1 < names.size() && !starts(names[made + 1], kMakers)) ++made;
        std::set<std::string> running(names.begin() + static_cast<std::ptrdiff_t>(std::min(first, names.size())), names.end());
        const auto add = [&, sum = found->second](int kind, const std::string& name) {
            sums[kind][name].bytes += sum.bytes, sums[kind][name].blocks += sum.blocks;
        };
        add(0, names.empty() ? "nobody" : names[first]);
        for (const std::string& name : running) add(1, name);
        add(2, names.empty() ? "nobody" : names[made]);
    }
    for (int kind = 0; kind < 3; ++kind) {
        std::vector<std::pair<std::string, Sum>> all(sums[kind].begin(), sums[kind].end());
        std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.second.bytes > b.second.bytes; });
        if (all.size() > 150) all.resize(150);
        for (const auto& [name, sum] : all) {
            printf("by %s %s %s %llu %u %s\n", scene.empty() ? "-" : scene.c_str(), heap.id.c_str(), kind == 0 ? "asked" : kind == 1 ? "running" : "made",
                   static_cast<unsigned long long>(sum.bytes), sum.blocks, name.c_str());
        }
    }
}

// The files that prep/core/src/conv/bcsv.rs makes, by their names in an archive.
void Census::note_tables(u32 list, const std::string& path, int depth) {
    if (depth > 4 || memcmp(k_.memory + list, "GXAR", 4)) return;
    const u32 entries = list + 32 + k_.load<u16>(list + 6) * 12u, count = k_.load<u16>(list + 8), names = entries + (count + k_.load<u16>(list + 10)) * 20u;
    for (u32 entry = entries; entry < entries + count * 20; entry += 20) {
        const u32 flags = k_.load<u8>(entry + 19), at = k_.load<u32>(entry + 12), size = k_.load<u32>(entry + 8);
        if (flags & 2) continue;  // a folder
        std::string name = k_.string(names + k_.load<u32>(entry + 4));
        if (flags & 4) {
            note_tables(at, path + "/" + name, depth + 1);
            continue;
        }
        for (char& c : name) c = static_cast<char>(tolower(c));
        const size_t dot = name.rfind('.');
        const std::string end = dot == std::string::npos ? "" : name.substr(dot);
        if (!end.empty() && end != ".bcsv" && end != ".banmt" && end != ".tbl" && end != ".pa" && end != ".bcam" && name.compare(0, 20, "commonpathpointinfo.")) continue;
        tables_[at] = {path + "/" + name, std::string(reinterpret_cast<const char*>(k_.memory + at), size)};
    }
}

void Census::look_at_tables(u32 from, u32 to) {
    for (auto one = tables_.lower_bound(from); one != tables_.end() && one->first < to; ++one) {
        auto& [path, was] = one->second;
        for (u32 i = 0; i < was.size(); ++i) {
            if (k_.load<u8>(one->first + i) == static_cast<u8>(was[i])) continue;
            printf("wrote %s, byte %u\n", path.c_str(), i);
            was.assign(reinterpret_cast<const char*>(k_.memory + one->first), was.size());
            break;
        }
    }
}

void Census::forget_tables(u32 from, u32 to) {
    look_at_tables(from, to);
    tables_.erase(tables_.lower_bound(from), tables_.lower_bound(to));
}

void Census::gave(u32 from, u32 to) {
    forget_tables(from, to);
    known_.erase(known_.lower_bound(from), known_.lower_bound(to));
    inner_.erase(inner_.lower_bound(from), inner_.lower_bound(to));
    for (auto block = blocks_.lower_bound(from); block != blocks_.end() && block->first < to; block = blocks_.erase(block)) {
        if (!block->second.file) continue;
        if (Heap* heap = around(block->first)) heap->files -= block->second.bytes;
    }
}

Census::Heap* Census::around(u32 at) {
    for (auto& [heap, about] : heaps_) {
        if (at >= k_.load<u32>(heap + kStart) && at < k_.load<u32>(heap + kEnd)) return &about;
    }
    return nullptr;
}

// The innermost block: a heap can lie inside a block of another.
void Census::filled(u32 at) {
    auto block = blocks_.upper_bound(at);
    while (block != blocks_.begin()) {
        --block;
        if (at - block->first >= block->second.bytes) continue;  // it begins before `at`, but ends before it too
        if (block->second.file) return;
        block->second.file = true;
        if (Heap* heap = around(block->first)) {
            heap->files += block->second.bytes;
            if (block->second.number <= heap->peak_number) heap->peak_files += block->second.bytes;
        }
        return;
    }
}

void Census::print(const std::string& scene, bool running) {
    running_ = running;
    look();
    look_at_tables(0, ~0u);
    printf("tables %zu\n", tables_.size());
    for (auto& [at, heap] : heaps_) {
        const Room now = room(at);
        const u32 used = in_use(at);
        u32 piece = now.piece;  // or in a heap inside of it: the sound system puts all that is left of audio.heap into one of its own
        for (auto one = inner_.lower_bound(k_.load<u32>(at + kStart)); one != inner_.end() && one->first < k_.load<u32>(at + kEnd); ++one) {
            piece = std::max(piece, room(one->first).piece);
        }
        printf("heap %s %s has=%lld size=%u peak=%u peak_files=%u used=%u files=%u free=%u piece=%u blocks=%u\n", scene.empty() ? "-" : scene.c_str(),
               heap.id.c_str(), static_cast<long long>(heap.has), now.size, heap.peak, heap.peak_files, used, heap.files, now.free, piece, heap.allocations);
        print_callers(scene, at, heap);
        heap.peak = used, heap.peak_files = heap.files, heap.peak_number = number_, heap.allocations = 0;
    }
    for (const auto& [name, all] : pools_) {
        u64 size = 0, peak = 0;
        Pool fullest = {1, 0};
        for (const auto& [at, pool] : all) {
            size += pool.size, peak += pool.peak;
            if (u64{pool.peak} * fullest.size >= u64{fullest.peak} * pool.size) fullest = pool;
        }
        printf("pool %s size=%llu peak=%llu count=%zu full_size=%u full_peak=%u name=%s\n", scene.empty() ? "-" : scene.c_str(),
               static_cast<unsigned long long>(size), static_cast<unsigned long long>(peak), all.size(), fullest.size, fullest.peak, name.c_str());
    }
    pools_.clear();
    running_ = true;
}

// An archive in memory is its list, as src/sdk/dvd/archive.h has it, and then its files.
std::string Census::file_at(u32 at) const {
    auto file = files_.upper_bound(at);
    if (file == files_.begin()) return "";
    --file;
    const auto block = blocks_.find(file->first);
    if (block == blocks_.end() || at - file->first >= block->second.bytes) return "";
    std::string path = file->second;
    u32 list = file->first;
    for (int depth = 0; depth < 4; ++depth) {
        if (memcmp(k_.memory + list, "GXAR", 4)) break;
        const u32 entries = list + 32 + k_.load<u16>(list + 6) * 12u, count = k_.load<u16>(list + 8), names = entries + (count + k_.load<u16>(list + 10)) * 20u;
        u32 inside = 0, best = 0;
        std::string name;
        for (u32 entry = entries; entry < names; entry += 20) {
            const u32 to = k_.load<u32>(entry + 12);
            if (k_.load<u8>(entry + 19) & 2 || at < to || at - to >= std::max(k_.load<u32>(entry + 8), 1u) || to < best) continue;  // 2: a folder
            // A part for the GPU belongs to the entry with its number
            const u32 owner = entry < entries + count * 20 ? entry : entries + k_.load<u16>(entry + 16) * 20u;
            best = to, name = k_.string(names + k_.load<u32>(owner + 4)), inside = k_.load<u8>(entry + 19) & 4 ? to : 0;
        }
        if (!best) return path + ", its list";
        path += "/" + name;
        list = best;
        if (!inside) break;
    }
    return path + ", byte " + std::to_string(at - list);
}

void Census::print_near() const {
    const Thread* t = k_.current;
    if (!t) return;
    std::vector<u32> words(t->cpu.r, t->cpu.r + 8);
    const auto& frames = t->cpu.frames;
    const u32 end = frames.size() > 8 ? frames[frames.size() - 8].place : t->stack_high;
    for (u32 at = t->cpu.r[ESP] & ~3u; at < end && at < t->stack_high && words.size() < 1024; at += 4) words.push_back(k_.load<u32>(at));
    std::set<std::string> told;
    for (const u32 word : words) {
        const std::string file = file_at(word);
        const std::string path = file.substr(0, file.rfind(", "));
        if (file.empty() || told.size() == 3 || !told.insert(path).second) continue;
        printf("near %s\n", file.c_str());
    }
}

// The stages that the disc's tables have, with the number of their stars: what a `stage` line of a script may ask for. Known from the logo on.
void Census::print_stages() const {
    if (!scenarios_) return;
    constexpr u32 kMost = 64;
    const u32 list = scenarios_ + 0x0C, count = std::min(k_.load<u32>(list + kMost * 4), kMost);  // ScenarioDataParser::mScenarioData
    u32 wanted = 0;
    for (const char c : std::string("PowerStarId")) wanted = wanted * 31 + static_cast<u32>(c);
    for (u32 i = 0; i < count; ++i) {
        const u32 galaxy = k_.load<u32>(list + i * 4), info = k_.load<u32>(galaxy), table = info ? k_.load<u32>(info) : 0;
        if (!table) continue;
        // JMapData: rows, fields, where the rows begin, bytes of one; then a hash, a mask, a place, a shift and a type for each field
        const u32 rows = k_.load<u32>(table), fields = k_.load<u32>(table + 4), first = table + k_.load<u32>(table + 8), bytes = k_.load<u32>(table + 12);
        u32 stars = 0;
        for (u32 field = table + 16; field < table + 16 + fields * 12; field += 12) {
            if (k_.load<u32>(field) != wanted) continue;
            for (u32 row = 0; row < rows; ++row) stars += (k_.load<u32>(first + row * bytes + k_.load<u16>(field + 8)) & k_.load<u32>(field + 4)) != 0;
        }
        printf("stage %u %s\n", stars, k_.string(k_.load<u32>(galaxy + 4)).c_str());
    }
}

// Places for a fixed number of things, by the function that takes one, or for particles the one that moves them. What the linker put into
// its callers isn't watched, and then there is no line for it.
void Census::watch_pools() {
    const auto watch = [this](const char* name, const char* function, std::function<void(u32 self, const char* name)> f) {
        if (k_.has(function)) k_.observe_too(function, [name, f](Thread& t) { f(t.cpu.r[ECX], name); });
    };
    const auto fill = [this](const char* name, u32 at, u32 size, u32 used) {
        Pool& pool = pools_[name][at];
        pool.size = size, pool.peak = std::max(pool.peak, used);
    };
    // JPAEmitterManager: two lists of what is free, then how many there are
    watch("particles", "JPAEmitterManager::calc(unsigned char)", [this, fill](u32 self, const char* name) {
        const u32 emitters = k_.load<u32>(self + 0x24), particles = k_.load<u32>(self + 0x28);
        fill(name, self, particles, particles - k_.load<u32>(self + 0x18));
        fill("emitters", self, emitters, emitters - k_.load<u32>(self + 0x0C));
    });
    // GxbEffects: the bytes of its pool, and the most that effects with emitters had. The others in it are only kept for the next time
    const char* const step = "gxb_effects_step(GxbEffects*)";
    if (k_.has(step)) {
        k_.observe_too(step, [this, fill](Thread& t) {
            const u32 pool = Machine::arg(t, 0);
            fill("effect bytes", pool, k_.load<u32>(pool), k_.load<u32>(pool + 4));
        });
    }
    // NameObjHolder: the array, its size, how many
    watch("objects", "NameObjHolder::add(NameObj*)", [this, fill](u32 self, const char* name) {
        fill(name, self, k_.load<u32>(self + 4), k_.load<u32>(self + 8) + 1);
    });
    if (k_.has("vtable for AllLiveActorGroup")) {
        const u32 actors = k_.symbol("vtable for AllLiveActorGroup") + 8;
        watch("actors", "NameObjGroup::registerObj(NameObj*)", [this, fill, actors](u32 self, const char* name) {
            fill(k_.load<u32>(self) == actors ? name : "groups", self, k_.load<u32>(self + 0x0C), k_.load<u32>(self + 0x10) + 1);
        });
    }
    watch("hit sensors", "SensorGroup::add(HitSensor*)", [this, fill](u32 self, const char* name) {
        fill(name, self, k_.load<u32>(self), k_.load<u32>(self + 4) + 1);
    });
    // DrawBufferExecuter: one for each model, with a list of the actors that show it
    watch("draw buffers", "DrawBufferExecuter::add(LiveActor*)", [this, fill](u32 self, const char* name) {
        fill(name, self, k_.load<u32>(self + 4), k_.load<u32>(self + 8) + 1);
    });
}

// The game asks for its two regions and for the size of each heap; the last one in a region gets what is left. With `more` both answers
// change here, and nothing else: the regions lie above the 64 MB of a console, and those that the program took for itself stay empty.
void Census::more_room(bool more, const std::string& less) {
    if (more) {
        k_.observe("gxb_mem_arena", [this](Thread&) {
            const u32 low = k_.symbol("(anonymous namespace)::arena_low"), high = k_.symbol("(anonymous namespace)::arena_high");
            if (!k_.load<u32>(low) || k_.load<u32>(low) >= kAbove) return;  // not open yet, or done
            for (u32 region = 0; region < 2; ++region) {
                u32 bytes = k_.load<u32>(high + region * 4) - k_.load<u32>(low + region * 4);
                for (const More& one : kMore) bytes += one.region == region ? one.bytes : 0;
                const u32 at = k_.take_contiguous(bytes, 64 * kMB, Machine::ram - 1, 0);
                if (!at) throw Stopped("not even the bigger console has room for a region of " + std::to_string(bytes) + " bytes");
                k_.store<u32>(low + region * 4, at), k_.store<u32>(high + region * 4, at + bytes);
            }
        });
    }
    k_.observe("gxb_mem_budget", [this, more, less](Thread& t) {
        // The name is on the stack or in a register: the linker knows every caller, so it may choose.
        for (const u32 name : {Machine::arg(t, 0), t.cpu.r[ECX]}) {
            if (name < 0x10000 || name >= 0x10000 + k_.load<u32>(0x1010C)) continue;
            const std::string id = k_.string(name);
            if (id.find('.') == std::string::npos) continue;
            const u32 back = k_.load<u32>(t.cpu.r[ESP]);
            asked_budget_[back] = id;
            k_.observe_at(back, [this, more, less, back](Thread& s) {
                const std::string asked = std::exchange(asked_budget_[back], "");
                if (asked.empty()) return;
                if (less.compare(0, asked.size() + 1, asked + ":") == 0) s.cpu.r[EAX] = static_cast<u32>(atoi(less.c_str() + asked.size() + 1));
                budgets_[asked] = s.cpu.r[EAX];
                for (const More& one : kMore) {
                    if (more && asked == one.id) s.cpu.r[EAX] += one.bytes;
                }
            });
            return;
        }
    });
    more_ = more;
}

// What a new heap has on a console. One that gets the rest of its region has less than nothing when the others took too much.
s64 Census::on_console(const Heap& heap, u32 size) const {
    const auto budget = budgets_.find(heap.id);
    if (budget != budgets_.end()) return budget->second;
    s64 has = size;
    for (const More& own : kMore) {
        if (heap.id != own.id || !more_) continue;
        has -= own.bytes;
        // The stationed heaps are cut to what is in them once everything is there. From then on their part of the bigger room is here too
        for (const More& other : kMore) {
            if (other.region != own.region || std::string(other.id).compare(0, 10, "stationed.") != 0) continue;
            for (const auto& [at, one] : heaps_) {
                if (one.id == other.id && room(at).size + 4096 < one.has + other.bytes) has -= other.bytes;
            }
        }
    }
    return has;
}

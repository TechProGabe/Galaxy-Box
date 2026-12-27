// SPDX-License-Identifier: GPL-3.0-only
//
// The file list that the prep tool writes instead of a RARC (docs/prep-tool.md, "Archives"), and what has to be done to an
// archive on its way into memory (card S06). No console, no game and no memory of its own in here, so tests/dvd checks it on
// any computer with every kind of damage.
//
// Petari's JKRArchive.hpp has the same structs under the game's names; load.cpp fails to compile if they differ.
#pragma once

#include <stdint.h>

#include "gxb/mesh.h"
#include "gxb/texture.h"

namespace gxb::arc {

constexpr uint32_t kSector = 2048, kAlignCpu = 32, kAlignGpu = 128;
constexpr int kDepth = 7;  // archives in archives; the prep tool's MAX_DEPTH is 6

struct List {
    uint8_t magic[4];  // GXAR
    uint16_t version, folder_count, entry_count, part_count;
    uint32_t names_size, sectors, root_name, cpu_size, gpu_size;
};
struct Folder {
    uint32_t tag;
    uint16_t first_entry, entry_count, wii_count, reserved;
};
struct Entry {
    uint32_t name_hash, name, size;
    uint32_t data;  // first sector after the list. Once loaded, the address
    uint16_t id;
    uint8_t attr, flags;
};
static_assert(sizeof(List) == 32 && sizeof(Folder) == 12 && sizeof(Entry) == 20);

// After the names of a list whose pictures other archives may have too (card M11): the pictures of its "pixels" parts, one after another as
// they lie there, so that nothing between them is left out. shared.h says what is done with them.
struct Pictures {
    uint32_t count, rt_next, rt_heap, rt_life;  // the last three are 0 on the disk
};
struct Picture {
    uint32_t id[2];     // equal in all pictures that are equal, with size and format. 0: this one is never shared. kRewritten: see there
    uint32_t size;
    uint32_t rt_at;     // 0 on the disk. Once loaded, the address
    uint32_t rt_next;   // 0 on the disk
    uint16_t part;      // the number of its part in the list
    uint16_t same;      // an earlier row of this list has the same picture: its number + 1. It counts once in gpu_size
};
constexpr uint32_t kRewritten = 0x80000000;  // in id[1]: offsets that bend another picture (GXB_TEX_ONE_WAY). The console writes to them once
constexpr uint16_t kBorrowed = 0xFFFF;  // `same` once loaded: the picture is another archive's
static_assert(sizeof(Pictures) == 16 && sizeof(Picture) == 24);
constexpr uint16_t kListVersion = 2;
enum { kGpu = 1, kFolder = 2, kArchive = 4 };

// Addresses are 32 bits wide in the list. Everywhere but in a test on a 64-bit computer that is a pointer.
#ifndef GXB_ARC_ADDRESS
inline uint32_t address_of(const void* p) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)); }
inline uint8_t* at_address(uint32_t a) { return reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(a)); }
#else
uint32_t address_of(const void* p);
uint8_t* at_address(uint32_t a);
#endif

constexpr uint32_t name_hash(const char* name) {
    uint32_t hash = 0x811c9dc5u;
    for (; *name; ++name) {
        uint8_t c = static_cast<uint8_t>(*name);
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        hash = (hash ^ c) * 0x01000193u;
    }
    return hash;
}

inline uint32_t round_up(uint32_t n, uint32_t to) { return (n + to - 1) & ~(to - 1); }
inline uint32_t sectors_of(uint32_t bytes) { return bytes / kSector + (bytes % kSector != 0); }
// What a file takes in memory. An empty one gets an address of its own, because the game looks files up by address.
inline uint32_t room_for(uint32_t bytes, uint32_t align) { return round_up(bytes ? bytes : 1, align); }

inline Folder* folders(List* list) { return reinterpret_cast<Folder*>(list + 1); }
inline Entry* entries(List* list) { return reinterpret_cast<Entry*>(folders(list) + list->folder_count); }
inline Entry* parts(List* list) { return entries(list) + list->entry_count; }

// How much of the list's `size` the pictures take, and where they begin. 0: it has none. After check_head().
inline uint32_t names_end(const List& list) {
    return sizeof(List) + list.folder_count * sizeof(Folder) + (uint32_t{list.entry_count} + list.part_count) * sizeof(Entry) + list.names_size;
}
inline Pictures* pictures(List* list, uint32_t size) {
    return size > names_end(*list) ? reinterpret_cast<Pictures*>(reinterpret_cast<uint8_t*>(list) + names_end(*list)) : nullptr;
}
inline Picture* rows(Pictures* p) { return reinterpret_cast<Picture*>(p + 1); }

// The first 32 bytes, which say how much memory the rest needs. `size`: of the list, from the table of contents or the outer
// list. Null, or what is wrong.
inline const char* check_head(const List& list, uint32_t size) {
    if (size < sizeof(List) || list.magic[0] != 'G' || list.magic[1] != 'X' || list.magic[2] != 'A' || list.magic[3] != 'R')
        return "it isn't a file list";
    if (list.version != kListVersion) return "its list has another version";
    const uint64_t rows = uint64_t{list.folder_count} * sizeof(Folder) + (uint64_t{list.entry_count} + list.part_count) * sizeof(Entry);
    const uint64_t end = sizeof(List) + rows + list.names_size;
    if (!list.folder_count || end > size) return "its list has the wrong size";
    if (end < size && (end % 4 || size - end <= sizeof(Pictures) || (size - end - sizeof(Pictures)) % sizeof(Picture)))
        return "its list has the wrong size";
    if (list.root_name >= list.names_size) return "a name is outside its list";
    if ((list.cpu_size | list.gpu_size) >> 28 || list.sectors >> 20) return "its sizes make no sense";
    if (list.cpu_size % kAlignCpu || list.gpu_size % kAlignGpu) return "its sizes make no sense";
    return nullptr;
}

// The pictures fill the parts that they are in. `size`: of all that is said about them. `twice`: the bytes that need no room.
inline const char* check_pictures(List* list, const Pictures& p, uint32_t size, uint64_t& twice) {
    if (p.count != (size - sizeof(Pictures)) / sizeof(Picture) || p.rt_next || p.rt_heap || p.rt_life) return "its pictures are miscounted";
    const Picture* row = reinterpret_cast<const Picture*>(&p + 1);
    uint32_t left = 0;
    for (uint32_t i = 0; i < p.count; ++i) {
        const Picture& one = row[i];
        if (!left) {
            if (one.part >= list->part_count || (i && one.part <= row[i - 1].part)) return "a picture belongs to nothing";
            const Entry& part = parts(list)[one.part];
            if (part.flags != kGpu || part.name_hash != name_hash("pixels")) return "a picture belongs to nothing";
            left = part.size;
        } else if (one.part != row[i - 1].part) {
            return "a part has more than its pictures";
        }
        if (!one.size || one.size % kAlignGpu || one.size > left) return "a picture is outside its part";
        if (one.rt_at || one.rt_next) return "a picture has an address on the disk";
        if (one.same) {
            if (one.same > i) return "a picture is the same as none";
            const Picture& first = row[one.same - 1];
            if (first.same || first.size != one.size || first.id[0] != one.id[0] || first.id[1] != one.id[1] || !(one.id[0] | one.id[1]))
                return "a picture is the same as none";
            twice += one.size;
        }
        left -= one.size;
    }
    return left ? "a part has more than its pictures" : nullptr;
}

// Everything else, once the whole list is there. After this no number in it can lead anywhere outside.
inline const char* check(List* list, uint32_t size) {
    if (const char* wrong = check_head(*list, size)) return wrong;
    if (!list->names_size || reinterpret_cast<const char*>(list)[names_end(*list) - 1]) return "its last name has no end";
    for (uint32_t i = 0; i < list->folder_count; ++i) {
        const Folder& f = folders(list)[i];
        if (f.first_entry + f.entry_count > list->entry_count) return "a folder reaches past its list";
    }
    // Entries and parts each lie in the order of the pack. load.cpp reads both lists side by side, so together too.
    const Entry* row = entries(list);
    uint32_t last = 0;
    uint64_t cpu = 0, gpu = 0;
    for (uint32_t i = 0; i < uint32_t{list->entry_count} + list->part_count; ++i) {
        const Entry& e = row[i];
        const bool part = i >= list->entry_count;
        if (e.name >= list->names_size) return "a name is outside its list";
        if (i == list->entry_count) last = 0;
        if (e.flags & kFolder) {
            if (part || e.flags != kFolder || e.size >= list->folder_count) return "a folder isn't there";
            continue;
        }
        if (e.flags & ~(kGpu | kArchive) || e.flags == (kGpu | kArchive)) return "an entry has unknown flags";
        if (part && (e.id >= list->entry_count || row[e.id].flags & (kFolder | kArchive) || e.flags & kArchive))
            return "a part belongs to nothing";
        if (part && i > list->entry_count && e.id < row[i - 1].id) return "its parts are out of order";
        if (e.data < last || e.data > list->sectors || sectors_of(e.size) > list->sectors - e.data) return "a file is outside it";
        last = e.data + sectors_of(e.size);
        (e.flags & kGpu ? gpu : cpu) += room_for(e.size, e.flags & kGpu ? kAlignGpu : kAlignCpu);
    }
    // Archives inside need more, which their own lists say.
    uint64_t twice = 0;
    if (const Pictures* p = pictures(list, size)) {
        if (const char* wrong = check_pictures(list, *p, size - names_end(*list), twice)) return wrong;
    }
    return cpu > list->cpu_size || gpu - twice > list->gpu_size ? "it is bigger than its list says" : nullptr;
}

// --- walking through the files in the order of the pack -------------------------------------------------------------------

// Two free runs of memory that an archive's files go into, one after another.
struct Room {
    uint8_t *cpu, *cpu_end, *gpu, *gpu_end;

    uint8_t* take(uint32_t bytes, bool for_gpu) {
        uint8_t*& at = for_gpu ? gpu : cpu;
        const uint32_t room = room_for(bytes, for_gpu ? kAlignGpu : kAlignCpu);
        if (static_cast<uint64_t>((for_gpu ? gpu_end : cpu_end) - at) < room) return nullptr;
        uint8_t* taken = at;
        at += room;
        return taken;
    }
};

// Usage: enter() a list that is in memory; then next() until it says kEnd, reading each file it names. After a file with
// `list` set, enter() that before going on. Of a part whose pictures the list names, those that have an address already, and
// those that are the same as an earlier one, aren't read and get no room.
class Walk {
  public:
    enum Step { kRead, kEnd, kBad };
    struct File {
        uint32_t sector, size;
        uint8_t* to;
        bool list;
        uint32_t offset;  // from the sector on
    };

    const char* wrong = nullptr;

    // `base`: the sector after the list's last one.
    bool enter(List* list, uint32_t size, uint32_t base) {
        wrong = depth_ == kDepth ? "too many archives inside each other" : check(list, size);
        if (!wrong && depth_ && list->sectors > levels_[depth_ - 1].end - base) wrong = "an archive inside is bigger than all of it";
        if (wrong) return false;
        levels_[depth_++] = {list, base, base + list->sectors, 0, 0, pictures(list, size), 0};
        return true;
    }

    // Finds the next file, gives it a place and writes that into its entry.
    Step next(Room& room, File& file) {
        while (depth_) {
            Level& level = levels_[depth_ - 1];
            if (part_) {
                Picture* const all = rows(level.pictures);
                Picture* row = all + level.picture;
                const auto more = [&] { return row != all + level.pictures->count && parts(level.list) + row->part == part_; };
                for (; more() && (row->rt_at || row->same); ++row) {
                    if (!row->rt_at) row->rt_at = all[row->same - 1].rt_at;
                    offset_ += row->size;
                }
                // Those that lie together in one read
                uint32_t bytes = 0;
                for (; more() && !row->rt_at && !row->same; ++row) {
                    row->rt_at = address_of(room.gpu) + bytes;  // take() below says whether there is room at all
                    bytes += row->size;
                }
                level.picture = static_cast<uint32_t>(row - all);
                if (!bytes) {
                    part_ = nullptr;
                    continue;
                }
                file = {level.base + part_->data, bytes, room.take(bytes, true), false, offset_};
                if (!file.to) {
                    wrong = "it is bigger than its list says";
                    return kBad;
                }
                offset_ += bytes;
                return kRead;
            }
            Entry* entry = nullptr;
            while (level.entry < level.list->entry_count && entries(level.list)[level.entry].flags & kFolder) ++level.entry;
            if (level.entry < level.list->entry_count) entry = entries(level.list) + level.entry;
            Entry* part = level.part < level.list->part_count ? parts(level.list) + level.part : nullptr;
            if (!entry && !part) {
                --depth_;
                continue;
            }
            if (!entry || (part && part->data < entry->data)) {
                entry = part;
                ++level.part;
                if (level.pictures && level.picture < level.pictures->count && parts(level.list) + rows(level.pictures)[level.picture].part == part) {
                    part_ = part, offset_ = 0;
                    continue;
                }
            } else {
                ++level.entry;
            }
            file.to = room.take(entry->size, entry->flags & kGpu);
            if (!file.to) {
                wrong = "it is bigger than its list says";
                return kBad;
            }
            file.sector = level.base + entry->data;
            file.size = entry->size;
            file.list = entry->flags & kArchive;
            file.offset = 0;
            entry->data = address_of(file.to);
            return kRead;
        }
        return kEnd;
    }

  private:
    struct Level {
        List* list;
        uint32_t base, end, entry, part;
        Pictures* pictures;
        uint32_t picture;  // the next one
    };
    Level levels_[kDepth];
    int depth_ = 0;
    Entry* part_ = nullptr;  // the one that is being read picture by picture
    uint32_t offset_ = 0;    // how far
};

// --- files that stay packed -----------------------------------------------------------------------------------------------

enum { kAttrPacked = 0x84 };  // JKRArchive's FILE_FLAG_COMPRESSED and FILE_FLAG_IS_YAZ0

// Unpacks Yaz0, at most `room` bytes of it, as the game does. The bytes written, or 0 if the data is damaged; what is in `to` counts for
// nothing then. The game's own unpacker (JKRDecomp) reads numbers the Wii's way round, believes every one, and has a thread for it.
inline uint32_t unpack(const uint8_t* from, uint32_t size, uint8_t* to, uint32_t room) {
    if (size < 16 || from[0] != 'Y' || from[1] != 'a' || from[2] != 'z' || from[3] != '0') return 0;
    const uint32_t whole = static_cast<uint32_t>(from[4]) << 24 | from[5] << 16 | from[6] << 8 | from[7];
    const uint32_t want = whole < room ? whole : room;
    uint32_t in = 16, out = 0, flags = 0;
    for (uint32_t step = 0; out < want; ++step, flags <<= 1) {
        if (step % 8 == 0) {
            if (in == size) return 0;
            flags = from[in++];
        }
        if (flags & 0x80) {
            if (in == size) return 0;
            to[out++] = from[in++];
            continue;
        }
        if (size - in < 2) return 0;
        const uint32_t back = ((from[in] & 15u) << 8 | from[in + 1]) + 1;
        uint32_t count = from[in] >> 4;
        in += 2;
        if (count) {
            count += 2;
        } else {
            if (in == size) return 0;
            count = from[in++] + 0x12u;
        }
        if (back > out) return 0;
        if (count > want - out) count = want - out;
        for (; count; --count, ++out) to[out] = to[out - back];  // may overlap: that is how it repeats
    }
    return out;
}

// --- what the GPU needs to know ---------------------------------------------------------------------------------------------

enum { kPixels, kVertices, kCommands, kPartKinds };
constexpr const char* kPartNames[kPartKinds] = {"pixels", "vertices", "commands"};

// A file's parts for the GPU: physical addresses and sizes. Size 0: it has none.
struct GpuParts {
    uint32_t at[kPartKinds], size[kPartKinds];
    // Of the pixels, if they lie apart: from this row on they are the part's
    const Picture* row;
    uint32_t (*physical)(const void*);

    // The caller has checked that they are inside the part. False: they are in more than one picture
    bool pixels(uint32_t offset, uint32_t bytes, uint32_t& address) const {
        if (!row) return address = at[0] + offset, true;
        const Picture* one = row;
        for (; offset >= one->size; ++one) offset -= one->size;
        if (bytes > one->size - offset) return false;
        return address = physical(at_address(one->rt_at)) + offset, true;
    }

    bool set(uint32_t hash, uint32_t physical, uint32_t bytes) {
        for (int i = 0; i < kPartKinds; ++i) {
            if (hash != name_hash(kPartNames[i])) continue;
            at[i] = physical;
            size[i] = bytes;
            return true;
        }
        return false;
    }
};

// Gives every texture record in a file its address. The records are found by their magic number: they lie on 4 bytes in every
// kind of file, and only files that have pixels are searched.
inline const char* fill_textures(uint8_t* file, uint32_t size, const GpuParts& gpu) {
    const uint32_t pixels_size = gpu.size[kPixels];
    uint32_t found = 0;
    for (uint32_t at = 0; size >= sizeof(GxbTexture) && at <= size - sizeof(GxbTexture); at += 4) {
        GxbTexture* t = reinterpret_cast<GxbTexture*>(file + at);
        if (t->magic != GXB_TEX_MAGIC) continue;
        if (t->version != GXB_TEX_VERSION || !t->levels || t->levels > 11 || t->pixel_offset % 128 || t->pixel_size % 128 || !t->pixel_size ||
            t->palette > GXB_TEX_PALETTE_I4_HIGH || (t->palette != 0) != ((t->nv_format >> 8 & 0xFF) == GXB_TEX_P8) || t->pixel_offset > pixels_size || t->pixel_size > pixels_size - t->pixel_offset)
            return "a texture has no pixels";
        if (!gpu.pixels(t->pixel_offset, t->pixel_size, t->rt_gpu_address)) return "a texture lies in two pictures";
        ++found;
        at += sizeof(GxbTexture) - 4;
    }
    return found ? nullptr : "it has pixels and no texture";
}

// The same for a model's mesh, which has a block of its own (docs/mesh-format.md).
inline const char* fill_mesh(uint8_t* file, uint32_t size, const GpuParts& gpu) {
    const uint32_t* head = reinterpret_cast<const uint32_t*>(file);
    if (size < 32 || head[0] != 0x4A334432) return "it has vertices and no model";  // 'J3D2'
    for (uint32_t at = 32; at <= size - 8;) {
        const uint32_t* block = reinterpret_cast<const uint32_t*>(file + at);
        if (block[1] < 32 || block[1] % 4 || block[1] > size - at) return "a model's blocks don't fit";
        if (block[0] == 0x4D534831) {  // 'MSH1'
            GxbMesh* mesh = reinterpret_cast<GxbMesh*>(file + at + 32);
            // A block's size is rounded up, the mesh says its own.
            const uint32_t room = block[1] - 32, bytes = room >= sizeof(GxbMesh) && mesh->cpu_size <= room ? mesh->cpu_size : room;
            if (gxb_mesh_validate(mesh, bytes, gpu.size[kVertices], gpu.size[kCommands]) != GXB_MESH_OK) return "a model's mesh is damaged";
            mesh->rt_gpu_base = gpu.at[kVertices];
            mesh->rt_cmd_base = gpu.at[kCommands];
            return nullptr;
        }
        at += block[1];
    }
    return "it has vertices and no mesh";
}

inline const char* fill_file(uint8_t* file, uint32_t size, const GpuParts& gpu) {
    const char* wrong = gpu.size[kPixels] ? fill_textures(file, size, gpu) : nullptr;
    if (!wrong && (gpu.size[kVertices] || gpu.size[kCommands])) wrong = fill_mesh(file, size, gpu);
    return wrong;
}

// For a whole archive after its last read, archives inside included. `physical` turns an address into the GPU's.
// `size`: the list's.
inline const char* fill_archive(List* list, uint32_t size, uint32_t (*physical)(const void*), int depth = 0) {
    for (uint32_t i = 0; i < list->entry_count; ++i) {
        const Entry& e = entries(list)[i];
        if (!(e.flags & kArchive)) continue;
        if (depth == kDepth) return "too many archives inside each other";
        if (const char* wrong = fill_archive(reinterpret_cast<List*>(at_address(e.data)), e.size, physical, depth + 1)) return wrong;
    }
    Pictures* const apart = pictures(list, size);
    uint32_t picture = 0;
    for (uint32_t i = 0; i < list->part_count;) {
        const uint32_t id = parts(list)[i].id;
        const Entry& main = entries(list)[id];
        GpuParts gpu = {};
        for (; i < list->part_count && parts(list)[i].id == id; ++i) {
            const Entry& p = parts(list)[i];
            if (apart && picture < apart->count && rows(apart)[picture].part == i) {
                gpu.row = rows(apart) + picture, gpu.physical = physical;
                gpu.size[kPixels] = p.size;
                while (picture < apart->count && rows(apart)[picture].part == i) ++picture;
                continue;
            }
            if (!(p.flags & kGpu) || !gpu.set(p.name_hash, physical(at_address(p.data)), p.size)) return "a file has a part of an unknown kind";
        }
        if (const char* wrong = fill_file(at_address(main.data), main.size, gpu)) return wrong;
    }
    return nullptr;
}

}  // namespace gxb::arc

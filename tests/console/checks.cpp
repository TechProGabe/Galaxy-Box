// SPDX-License-Identifier: GPL-3.0-or-later
//
// The program's own checks of files, one file after another, on the made-up console: tools/owner/check_pack.py is the front of it. The game
// isn't started. Each check is the console's own code, called as the game calls it. When one refuses a file, its message is kept and the
// next file comes.
//
//   checks <folder with default.xbe and default.map>
//
// Standard input: files, each five numbers of 32 bits (which check, the bytes of the file, of its pixels, vertices and commands), then
// those bytes. Standard output: a line for each, "ok" or what is wrong with it.
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "xbox/machine.h"

namespace {

// In the order of CHECKS in check_pack.py
enum Check : u32 { kList, kParts, kModel, kAnimation, kLayout, kMoves, kFont, kParticles, kPalette, kSound, kPacked, kCollision, kTables };

constexpr u32 kFile = 32 << 20, kUnpacked = 16 << 20;
constexpr const char* kPartNames[] = {"pixels", "vertices", "commands"};

u32 round_up(u32 n, u32 to) { return (n + to - 1) & ~(to - 1); }

u32 name_hash(const char* name) {  // src/sdk/dvd/archive.h
    u32 hash = 0x811c9dc5u;
    for (; *name; ++name) hash = (hash ^ static_cast<u8>(*name)) * 0x01000193u;
    return hash;
}

class Checks {
  public:
    explicit Checks(const std::string& build) : m_(build) {
        m_.replace_simple("gxb_log", [this](Thread& t) { return keep(t), 0; });
        m_.replace_end("gxb_fatal", [this](Thread& t) { keep(t); });
        physical_ = m_.function([](Script& s) { return s.arg(0) & 0x7FFFFFFF; });
        file_ = m_.take_contiguous(kFile, 0, ~0u, 4096);
        unpacked_ = m_.take_contiguous(kUnpacked, 0, ~0u, 4096);
        if (!file_ || !unpacked_) throw std::runtime_error("no memory for the files");
    }

    // False: the input is over.
    bool next() {
        u32 head[5];
        const size_t got = fread(head, 1, sizeof head, stdin);
        if (!got) return false;
        std::vector<u32> at;
        u32 end = file_;
        for (int i = 1; i < 5; ++i) at.push_back(end), end = round_up(end + head[i], 128);
        if (got != sizeof head || end - file_ > kFile) throw std::runtime_error("a file is too big for this program");
        memset(m_.memory + file_, 0, end - file_);
        for (int i = 0; i < 4; ++i) {
            if (fread(m_.memory + at[i], 1, head[i + 1], stdin) != head[i + 1]) throw std::runtime_error("the input ends in the middle of a file");
        }
        said_.clear();
        bool done = false;
        m_.start("checks", [&](Script& s) {
            check(s, static_cast<Check>(head[0]), at, head + 1);
            done = true;
            return 0;
        });
        m_.run([&] { return done; });
        printf("%s\n", said_.empty() ? "ok" : said_.c_str());
        fflush(stdout);
        return true;
    }

  private:
    void keep(Thread& t) { keep(m_.format(Machine::arg(t, 0), t.cpu.r[ESP] + 8)); }
    void keep(const std::string& words) { said_ += (said_.empty() ? "" : " | ") + words; }
    void text(u32 at) {
        if (at) keep(m_.string(at));
    }

    // As at the end of a load: every texture and mesh gets the address of its part. Through a list with this one file.
    void parts(Script& s, const std::vector<u32>& at, const u32* bytes) {
        u32 n = 0;
        const u32 list = s.room(32 + 4 * 20), rows = list + 32;
        memset(m_.memory + list, 0, 32 + 4 * 20);
        const auto row = [&](u32 i, u32 hash, u32 size, u32 data, u8 flags) {
            m_.store<u32>(rows + i * 20, hash), m_.store<u32>(rows + i * 20 + 8, size), m_.store<u32>(rows + i * 20 + 12, data);
            m_.store<u8>(rows + i * 20 + 19, flags);
        };
        row(0, 0, bytes[0], at[0], 0);
        for (u32 i = 0; i < 3; ++i) {
            if (bytes[i + 1]) row(++n, name_hash(kPartNames[i]), bytes[i + 1], at[i + 1], 1);
        }
        m_.store<u16>(list + 8, 1), m_.store<u16>(list + 10, static_cast<u16>(n));
        if (n) text(s.call("gxb::arc::fill_archive(", {list, 32 + 20 * (n + 1), physical_, 0}));
    }

    void check(Script& s, Check which, const std::vector<u32>& at, const u32* bytes) {
        const u32 file = at[0], size = bytes[0];
        if (which == kList) return text(s.call("gxb::arc::check(", {file, size}));
        parts(s, at, bytes);
        if (!said_.empty()) return;
        if (which >= kTables) return void(s.call("gxbTableGood(GxbTable, void const*, long)", {which - kTables, file, size}));
        switch (which) {
        case kModel: s.call("gxb::model::check_model(", {file}); break;
        case kAnimation: s.call("gxb::model::check_animation(", {file}); break;
        case kLayout: s.call("gxb_check_layout", {file}); break;
        case kMoves: s.call("gxb_check_animation", {file}); break;
        case kFont: s.call("gxb_check_font", {file}); break;
        case kPalette: s.call("TPLBind", {file}); break;
        case kParticles: {
            const u32 where = s.room(4);
            const u32 fault = s.call("gxb_particles_fault(", {file, size, where});
            if (fault) keep(m_.string(fault) + ", byte " + std::to_string(m_.load<u32>(where)));
            break;
        }
        case kPacked: unpack(s, file, size); break;
        case kSound: sound(s, file, size); break;
        case kCollision: collision(s, file); break;
        default: break;
        }
    }

    u32 unpack(Script& s, u32 file, u32 size) {
        const u32 whole = size < 8 ? 0 : __builtin_bswap32(m_.load<u32>(file + 4));
        const u32 got = memcmp(m_.memory + file, "Yaz0", 4) || whole > kUnpacked ? 0 : s.call("gxb::arc::unpack(", {file, size, unpacked_, kUnpacked});
        if (!got || got != whole) keep("it can't be unpacked");
        return got;
    }

    // The game has no check for these; a bad one ends this program. So: lines through all of it, as the game looks for the ground.
    void collision(Script& s, u32 file) {
        const u32 server = s.room(16), line = s.room(24), found = s.room(16), distances = s.room(64 * 4), flags = s.room(64), prisms = s.room(64 * 4);
        memset(m_.memory + server, 0, 16);
        s.call("KCollisionServer::init(", {file, 0}, server);
        float low[3], size[3];
        for (u32 i = 0; i < 3; ++i) {
            low[i] = m_.load<float>(file + 0x14 + i * 4), size[i] = static_cast<float>(u64{~m_.load<u32>(file + 0x20 + i * 4)} + 1);
        }
        const auto shoot = [&](const float from[3], const float to[3]) {
            for (u32 i = 0; i < 3; ++i) m_.store<float>(line + i * 4, low[i] + from[i] * size[i]), m_.store<float>(line + 12 + i * 4, (to[i] - from[i]) * size[i]);
            s.call("KCollisionServer::checkArrow(", {line, line + 12, distances, flags, found, prisms, 64}, server);
        };
        constexpr int kLines = 12;
        for (u32 axis = 0; axis < 3; ++axis) {
            for (int i = 0; i < kLines * kLines; ++i) {
                float a[3], b[3];
                a[axis] = -0.1f, b[axis] = 1.1f;
                a[(axis + 1) % 3] = b[(axis + 1) % 3] = (static_cast<float>(i % kLines) + 0.5f) / kLines;
                a[(axis + 2) % 3] = b[(axis + 2) % 3] = (static_cast<float>(i / kLines) + 0.5f) / kLines;
                shoot(a, b), shoot(b, a);
                b[(axis + 1) % 3] = 1 - b[(axis + 1) % 3], b[(axis + 2) % 3] = 1 - b[(axis + 2) % 3];
                shoot(a, b);
            }
        }
    }

    // The sound archive: its banks and wave tables, wherever they are in it.
    void sound(Script& s, u32 file, u32 size) {
        if (!memcmp(m_.memory + file, "Yaz0", 4)) size = unpack(s, file, size), file = unpacked_;
        u32 banks = 0, tables = 0;
        for (u32 at = 0; at + 32 <= size; at += 4) {
            const u32 kind = m_.load<u32>(file + at);
            if (kind == 0x49424E4B) ++banks, s.call("gxbBankGood(", {file + at});   // a number that was turned: KNBI in the file
            if (kind == 0x53595357) ++tables, s.call("gxbWavesGood(", {file + at});  // one that wasn't: WSYS
        }
        if (!banks || !tables) keep("there are no banks or no wave tables in it");
    }

    Machine m_;
    std::string said_;
    u32 physical_ = 0, file_ = 0, unpacked_ = 0;
};

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        // A thread for each file, and a console has addresses for some 2,700 (Machine::new_thread).
        for (bool more = true; more;) {
            Checks checks(argv[1]);
            for (int i = 0; i < 2000 && more; ++i) more = checks.next();
        }
    } catch (const std::exception& e) {  // the console is lost with it; the front starts a new one behind this file
        std::string words = e.what();
        for (char& c : words) c = c == '\n' ? '|' : c;
        printf("crash: %.1500s\n", words.c_str());
        return 1;
    }
    return 0;
}

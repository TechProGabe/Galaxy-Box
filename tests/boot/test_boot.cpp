// SPDX-License-Identifier: GPL-3.0-or-later
//
// A whole default.xbe on the made-up console, from its entry point to its first pictures (S10). Nothing of ours is replaced: not the log,
// the crash guard or the loading screen. tests/console starts the game a shorter way, and so passed with a program that never came to main.
//   test_boot <folder with default.xbe> <how many pictures> <words that end up in the log> [or these ...]
#include <fstream>
#include <iterator>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include "../console/xbox/gpu.h"
#include "../console/xbox/machine.h"

int main(int count, char** words) {
    if (count < 4) return 2;
    std::string problem;
    try {
        Machine m(words[1]);
        Gpu gpu(m);
        // What the kernel and XAPI do with hardware that isn't here: the drives, the ports of the controllers, the light at the front
        for (const char* name : {"XapiVerifyMediaInDrive", "XapiValidateDiskPartitionEx", "XapiSetupPerTitleDriveLetters"}) m.replace_simple(name, [](Thread&) { return 0; });
        m.replace_simple("XMountUtilityDrive@4", [](Thread&) { return 1; }, 1);
        m.replace_simple("XInitDevices@8", [](Thread&) { return 0; }, 2);
        m.replace_simple("XGetDevices@4", [](Thread&) { return 0; }, 1);
        m.import(50, 4, [](Thread&) { return 0; });

        // The made-up CPU has no rdmsr, which tells how fast the CPU is: xor eax, eax
        for (u32 at = m.symbol("gxb_clock_start"), end = at + 0x1000; at < end; ++at)
            if (m.load<u16>(at) == 0x320F) m.store<u16>(at, 0xC031);

        // It compares itself with its file, which has what was replaced above, or that would be undone. Sections that aren't in memory stay
        // as they are in the file: reading those crashed a console once, and here they differ
        std::vector<u8>& own = m.files["default.xbe"];
        {
            std::ifstream in(std::string(words[1]) + "/default.xbe", std::ios::binary);
            own.assign(std::istreambuf_iterator<char>(in), {});
        }
        for (u32 i = 0, table = m.load<u32>(0x10120); i < m.load<u32>(0x1011C); ++i, table += 0x38)
            if (m.load<u32>(table) & 2) memcpy(own.data() + m.load<u32>(table + 12), m.memory + m.load<u32>(table + 4), m.load<u32>(table + 16));

        u32 pictures = 0;
        gpu.flipped = [&](u32) { ++pictures; };
        const u32 header = 0x10000;
        u32 entry = m.load<u32>(header + 0x128) ^ 0xA8FC57AB;   // the two keys that programs are made with
        if (entry - header > m.load<u32>(header + 0x10C)) entry = m.load<u32>(header + 0x128) ^ 0x94859D4B;
        m.start("start", [entry](Script& s) { return s.call(entry); });

        const auto log = [&]() -> std::string {
            for (const auto& [path, bytes] : m.files)
                if (path.size() > 9 && !path.compare(path.size() - 9, 9, "\\boot.log")) return {bytes.begin(), bytes.end()};
            return "";
        };
        std::string end;
        u64 look = 0;
        const auto done = [&] {
            if (pictures < static_cast<u32>(atoi(words[2])) || m.now < look) return false;
            look = m.now + 10'000'000;
            const std::string text = log();
            for (int i = 3; i < count && end.empty(); ++i)
                if (text.find(words[i]) != text.npos) end = words[i];
            return !end.empty();
        };
        try {
            m.run(done, 10'000'000'000);
        } catch (const std::exception& error) {
            problem = std::string(error.what()) + "\n" + std::to_string(pictures) + " pictures. boot.log:\n" + log();
        }
        if (problem.empty() && log().find("KB with the file: no changes") == std::string::npos) problem = "the check of the code:\n" + log();
        if (problem.empty()) printf("%u pictures in %.2f s, then \"%s\"\n", pictures, static_cast<double>(m.now) / 1e9, end.c_str());
    } catch (const std::exception& error) {
        problem = error.what();
    }
    if (!problem.empty()) printf("FAILED: %s\n", problem.c_str());
    fflush(stdout);
    _exit(!problem.empty());                                    // scripts may still wait
}

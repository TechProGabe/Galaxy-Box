#include <stdio.h>
#include <unistd.h>
#include <fstream>
#include "console.h"
int main(int argc, char** argv) {
    Console c(argv[1]);
    c.print = true;
    std::ifstream f(std::string(argv[2]) + "/GALAXY.GXP", std::ios::binary);
    c.files["GALAXY.GXP"] = {std::istreambuf_iterator<char>(f), {}};
    if (const char* w = getenv("WATCH")) for (char* p = strdup(w); (p = strtok(p, ",")); p = nullptr) {
        std::string n = p;
        u32 at = n[0] == '0' ? strtoul(p, 0, 16) : c.symbol(n);
        c.observe_at(at, [&c, n](Thread& t) { auto& r = t.cpu.r; c.say(text("@%s eax %x ecx %x edx %x args %x %x %x %x %x", n.c_str(), r[0], r[1], r[2], c.arg(t,0), c.arg(t,1), c.arg(t,2), c.arg(t,3), c.arg(t,4))); });
    }
    if (const char* w = getenv("ONCE")) for (char* p = strdup(w); (p = strtok(p, ",")); p = nullptr) {
        for (const std::string& n : c.names_with(p)) c.observe(n, [&c, n, seen = std::make_shared<bool>(false)](Thread& t) { if (!*seen) c.say("* " + n + "   [" + t.name.substr(0, 4) + text(" %x]", t.object)); *seen = true; });
    }
    u64 seconds = argc > 3 ? strtoull(argv[3], 0, 10) : 20;
    try {
        c.power_on();
        c.run([&] { return c.now > seconds * 1000000000ull; });
        printf("%s", c.all_threads().c_str());
    } catch (const std::exception& e) {
        printf("STOPPED at %.3f: %s\n", c.now / 1e9, e.what());
    }
    fflush(stdout);
    _exit(0);
}

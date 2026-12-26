/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * main(). run.py builds and runs this. */
#include "scene.h"

#include <algorithm>

int main(int argc, char** argv) {
    std::vector<FxTest> all;
    for (const FxTest* list : {kPostTests, kShadowTests}) for (; list->name; list++) all.push_back(*list);
    std::vector<std::string> only;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--pictures" && i + 1 < argc) fx::pictures = argv[++i];
        else if (a == "--list") {
            for (const FxTest& t : all) printf("%s\n", t.name);
            return 0;
        } else {
            only.push_back(a);
        }
    }
    for (const std::string& o : only)
        if (std::none_of(all.begin(), all.end(), [&](const FxTest& t) { return o == t.name; })) return printf("no test %s\n", o.c_str()), 1;
    for (const FxTest& t : all) {
        if (!only.empty() && std::find(only.begin(), only.end(), t.name) == only.end()) continue;
        printf("%s\n", t.name);
        fflush(stdout);
        t.f();
    }
    return 0;
}

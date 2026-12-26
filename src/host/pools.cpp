// Memory: about 6 KB of tables. The blocks themselves come from Linux, so AddressSanitizer sees reads past their end.
#include "host/host.h"

#include <stdlib.h>
#include <string.h>

namespace gxb::host {
namespace {

constexpr uint32_t kPage = 4096;

struct Line {
    const char* id;
    const char* kind;
    uint32_t budget;
    int parent;
};

const Line kLines[] = {
#define GXB_HOST_BUDGET(id, kind, bytes, parent) {id, kind, bytes, parent},
#include "gxb_host_budgets.inc"
#undef GXB_HOST_BUDGET
};
constexpr int kLineCount = sizeof kLines / sizeof kLines[0];

struct Block {
    void* at;
    uint32_t bytes;  // whole pages
    int line;
};

uint32_t used[kLineCount];
Block blocks[256];

int find(const char* id) {
    for (int i = 0; i < kLineCount; ++i) {
        if (strcmp(kLines[i].id, id) == 0) return i;
    }
    log_line("pool %s is not in port/ledger.toml", id);
    quit(kFailed);
}

}  // namespace

void* pool_take(const char* id, uint32_t bytes) {
    int line = find(id);
    if (strcmp(kLines[line].kind, "pool") != 0) {
        log_line("pool %s: its kind in port/ledger.toml is %s, so nothing can be taken from it", id, kLines[line].kind);
        quit(kFailed);
    }
    uint32_t whole = (bytes + kPage - 1) / kPage * kPage;
    for (int i = line; i >= 0; i = kLines[i].parent) {
        uint32_t left = kLines[i].budget - used[i];
        if (bytes > left || whole > left) {  // both: rounding a huge size up gives 0
            log_line("out of memory: pool %s, asked %u bytes, %u of %u free", kLines[i].id, bytes, left, kLines[i].budget);
            quit(kOutOfMemory);
        }
    }
    for (Block& block : blocks) {
        if (block.at) continue;
        // The size asked for, not the whole pages, so AddressSanitizer catches the first byte too many.
        void* at = nullptr;
        if (posix_memalign(&at, kPage, bytes ? bytes : 1) != 0) {
            log_line("pool %s: Linux has no %u bytes left", id, bytes);
            quit(kFailed);
        }
        memset(at, 0xCD, bytes);
        block = {at, whole, line};
        for (int i = line; i >= 0; i = kLines[i].parent) used[i] += whole;
        return at;
    }
    log_line("pool %s: more than %u blocks in use", id, static_cast<unsigned>(sizeof blocks / sizeof blocks[0]));
    quit(kFailed);
}

void pool_give(void* at) {
    if (!at) return;
    for (Block& block : blocks) {
        if (block.at != at) continue;
        for (int i = block.line; i >= 0; i = kLines[i].parent) used[i] -= block.bytes;
        block.at = nullptr;
        free(at);
        return;
    }
    log_line("pool_give: %p is not a block in use", at);
    quit(kFailed);
}

uint32_t pool_used(const char* id) { return used[find(id)]; }
uint32_t pool_budget(const char* id) { return kLines[find(id)].budget; }

}  // namespace gxb::host

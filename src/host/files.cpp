#include "host/host.h"

#include <stdio.h>
#include <string.h>

#include "host/linux.h"

namespace gxb::host {
namespace {

char root[512] = ".";

}  // namespace

void files_open(const char* folder) { snprintf(root, sizeof root, "%s", folder); }

bool file_path(const char* xbox_path, char* out, uint32_t out_size) {
    int length = snprintf(out, out_size, "%s", root);
    if (length < 0 || static_cast<uint32_t>(length) >= out_size) return false;
    uint32_t used = static_cast<uint32_t>(length);
    const char* at = xbox_path;
    while (*at) {
        uint32_t size = static_cast<uint32_t>(strcspn(at, "\\/:"));
        char name[256];
        if (size >= sizeof name) return false;
        memcpy(name, at, size);
        name[size] = '\0';
        at += size;
        at += *at ? 1 : 0;
        if (size == 0 || strcmp(name, ".") == 0) continue;
        if (strcmp(name, "..") == 0) return false;
        // The exact name first, then any capitals. A name that doesn't exist stays as asked, for a file about to be made.
        char tried[sizeof root + 1024];
        if (snprintf(tried, sizeof tried, "%s/%s", out, name) >= static_cast<int>(sizeof tried)) return false;
        if (!linux_exists(tried)) {
            char real[256];
            if (linux_find(out, name, real, sizeof real) == 0) strcpy(name, real);
        }
        length = snprintf(out + used, out_size - used, "/%s", name);
        if (length < 0 || static_cast<uint32_t>(length) >= out_size - used) return false;
        used += static_cast<uint32_t>(length);
    }
    return true;
}

int file_open(const char* xbox_path) {
    char path[1024];
    if (!file_path(xbox_path, path, sizeof path)) return -1;
    int file = linux_open(path, 0);
    if (file < 0) return -1;
    int64_t size = linux_size(file);
    if (size < 0 || size > 0xFFFFFFFF) {  // a folder, or bigger than an Xbox drive can hold
        linux_close(file);
        return -1;
    }
    return file;
}

uint32_t file_size(int file) { return static_cast<uint32_t>(linux_size(file)); }
int32_t file_read(int file, void* to, uint32_t at, uint32_t bytes) { return linux_read(file, to, at, bytes); }
void file_close(int file) { linux_close(file); }

}  // namespace gxb::host

// C library functions that Metrowerks' version and RXDK's understand differently. The game gets the ones here instead of
// RXDK's through -D flags in tools/parse_petari.py; everything else comes straight from RXDK.
#include <cstdarg>
#include <cstddef>
#include <stdint.h>

#undef snprintf
#undef sprintf
#undef vsnprintf
extern "C" int vsnprintf(char*, size_t, const char*, va_list);
extern "C" int vsprintf(char*, const char*, va_list);

namespace {

// Metrowerks prints nothing for %s with a null pointer. RXDK prints "(null)", and then a file isn't found: LayoutHolder and ResourceHolder
// make their paths this way. So before RXDK sees the arguments, null strings become empty ones, where they are: a function's
// arguments are its own memory on x86, one after another, each a multiple of 4 bytes.
template <typename Char>
void fill_nulls(const Char* format, va_list args) {
    static const uint32_t nothing = 0;  // an empty string, narrow or wide
    uint32_t* arg = reinterpret_cast<uint32_t*>(args);
    for (; *format; ++format) {
        if (*format != '%') continue;
        ++format;
        for (; (*format >= '0' && *format <= '9') || *format == '-' || *format == '+' || *format == ' ' || *format == '#' ||
               *format == '.' || *format == '*'; ++format) {
            if (*format == '*') ++arg;
        }
        int longs = 0;
        for (; *format == 'l' || *format == 'h' || *format == 'z'; ++format) longs += *format == 'l';
        switch (*format) {
            case 0: return;
            case '%': break;
            case 's':
                if (!*arg) *arg = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&nothing));
                ++arg;
                break;
            case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': case 'a': case 'A': arg += 2; break;
            default: arg += longs > 1 ? 2 : 1;
        }
    }
}

}  // namespace

extern "C" {

int gxb_vsnprintf(char* out, size_t size, const char* format, va_list args) {
    fill_nulls(format, args);
    return vsnprintf(out, size, format, args);
}

int gxb_snprintf(char* out, size_t size, const char* format, ...) {
    va_list args;
    va_start(args, format);
    int length = gxb_vsnprintf(out, size, format, args);
    va_end(args);
    return length;
}

int gxb_sprintf(char* out, const char* format, ...) {
    va_list args;
    va_start(args, format);
    fill_nulls(format, args);
    int length = vsprintf(out, format, args);
    va_end(args);
    return length;
}

// RXDK's swprintf follows Microsoft: %s is a wide string. In the game, as in standard C, it is a narrow one
// (PowerStarList.cpp). RXDK's vswprintf is the standard one.
int gxb_swprintf(wchar_t* out, size_t size, const wchar_t* format, ...) {
    va_list args;
    va_start(args, format);
    fill_nulls(format, args);
    int length = vswprintf(out, size, format, args);
    va_end(args);
    return length;
}

}  // extern "C"

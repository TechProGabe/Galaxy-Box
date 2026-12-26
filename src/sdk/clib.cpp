// C library functions that Metrowerks' version and RXDK's understand differently. The game gets the ones here instead of
// RXDK's through -D flags in tools/parse_petari.py; everything else comes straight from RXDK.
#include <cstdarg>
#include <cstddef>

// RXDK's swprintf follows Microsoft: %s is a wide string. In the game, as in standard C, it is a narrow one
// (PowerStarList.cpp). RXDK's vswprintf is the standard one.
extern "C" int gxb_swprintf(wchar_t* out, size_t size, const wchar_t* format, ...) {
    va_list args;
    va_start(args, format);
    int length = vswprintf(out, size, format, args);
    va_end(args);
    return length;
}

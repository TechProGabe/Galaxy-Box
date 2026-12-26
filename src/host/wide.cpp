// Wide-character functions for 16-bit wchar_t, which the game's message text uses. The ones in Linux's library read 32-bit
// characters. Only what the game calls is here; tools/build_host.py stops when the program would use any other from Linux.
// Built with -fno-builtin (cmake/host.cmake), or clang may turn a loop in here into a call to the same function.
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static_assert(sizeof(wchar_t) == 2, "needs -fshort-wchar");

namespace {

// Writes at most size - 1 characters and always ends the text.
struct Out {
    wchar_t* text;
    size_t size;
    size_t used;

    void put(wchar_t c) {
        if (used + 1 < size) text[used] = c;
        ++used;
    }
    void fill(int count) {
        for (; count > 0; --count) put(L' ');
    }
};

template <typename Char>
void put_text(Out& out, const Char* text, int width, int precision, bool left) {
    static const Char kNull[] = {'(', 'n', 'u', 'l', 'l', ')', 0};
    if (!text) text = kNull;
    int length = 0;
    while ((precision < 0 || length < precision) && text[length]) ++length;
    if (!left) out.fill(width - length);
    for (int i = 0; i < length; ++i) out.put(static_cast<wchar_t>(static_cast<uint16_t>(text[i]) & (sizeof(Char) == 1 ? 0xFF : 0xFFFF)));
    if (left) out.fill(width - length);
}

}  // namespace

extern "C" {

size_t wcslen(const wchar_t* text) {
    size_t length = 0;
    while (text[length]) ++length;
    return length;
}

wchar_t* wcsncpy(wchar_t* to, const wchar_t* from, size_t count) {
    size_t i = 0;
    for (; i < count && from[i]; ++i) to[i] = from[i];
    for (; i < count; ++i) to[i] = 0;
    return to;
}

// Numbers are formatted by snprintf. %s is char text and %ls is wide text, as in Metrowerks' library.
// Text that doesn't fit is cut off and gives -1.
int vswprintf(wchar_t* to, size_t size, const wchar_t* format, va_list args) {
    Out out = {to, size, 0};
    for (const wchar_t* at = format; *at;) {
        if (*at != L'%') {
            out.put(*at++);
            continue;
        }
        ++at;
        char flags[8];
        size_t flag_count = 0;
        bool left = false;
        for (; *at && *at < 128 && strchr("-+ #0", *at); ++at) {
            left |= *at == L'-';
            if (flag_count + 1 < sizeof flags) flags[flag_count++] = static_cast<char>(*at);
        }
        flags[flag_count] = '\0';
        int width = 0, precision = -1;
        if (*at == L'*') {
            width = va_arg(args, int);
            if (width < 0) {
                left = true;
                width = -width;
            }
            ++at;
        } else {
            for (; *at >= L'0' && *at <= L'9'; ++at) width = width * 10 + (*at - L'0');
        }
        if (*at == L'.') {
            ++at;
            precision = 0;
            if (*at == L'*') {
                precision = va_arg(args, int);
                ++at;
            } else {
                for (; *at >= L'0' && *at <= L'9'; ++at) precision = precision * 10 + (*at - L'0');
            }
        }
        int longs = 0, shorts = 0;
        for (; *at == L'l' || *at == L'h' || *at == L'z' || *at == L't' || *at == L'L'; ++at) {
            longs += *at == L'l';
            shorts += *at == L'h';
        }
        wchar_t kind = *at;
        if (!kind) break;
        ++at;
        char number[512];
        char spec[24];
        switch (kind) {
        case L'%':
            out.put(L'%');
            break;
        case L's':
        case L'S':
            if (longs || kind == L'S') {
                put_text(out, va_arg(args, const wchar_t*), width, precision, left);
            } else {
                put_text(out, va_arg(args, const char*), width, precision, left);
            }
            break;
        case L'c':
        case L'C': {
            wchar_t c = static_cast<wchar_t>(va_arg(args, int));
            if (!left) out.fill(width - 1);
            out.put(longs || kind == L'C' ? c : static_cast<wchar_t>(c & 0xFF));
            if (left) out.fill(width - 1);
            break;
        }
        case L'd':
        case L'i':
        case L'u':
        case L'x':
        case L'X':
        case L'o': {
            bool is_signed = kind == L'd' || kind == L'i';
            long long value;
            if (longs >= 2) {
                value = va_arg(args, long long);
            } else if (is_signed) {
                value = va_arg(args, int);
                if (shorts) value = shorts > 1 ? static_cast<signed char>(value) : static_cast<short>(value);
            } else {
                value = va_arg(args, unsigned);
                if (shorts) value &= shorts > 1 ? 0xFF : 0xFFFF;
            }
            snprintf(spec, sizeof spec, "%%%s%s*.*ll%c", flags, left ? "-" : "", static_cast<char>(kind));
            snprintf(number, sizeof number, spec, width, precision, value);
            put_text(out, number, 0, -1, false);
            break;
        }
        case L'f':
        case L'F':
        case L'e':
        case L'E':
        case L'g':
        case L'G':
            snprintf(spec, sizeof spec, "%%%s%s*.*%c", flags, left ? "-" : "", static_cast<char>(kind));
            snprintf(number, sizeof number, spec, width, precision, va_arg(args, double));
            put_text(out, number, 0, -1, false);
            break;
        case L'p':
            snprintf(number, sizeof number, "%p", va_arg(args, void*));
            put_text(out, number, width, -1, left);
            break;
        default:
            __builtin_trap();  // %n, or a letter nobody has needed yet
        }
    }
    if (size) to[out.used < size ? out.used : size - 1] = 0;
    return out.used < size ? static_cast<int>(out.used) : -1;
}

int swprintf(wchar_t* to, size_t size, const wchar_t* format, ...) {
    va_list args;
    va_start(args, format);
    int length = vswprintf(to, size, format, args);
    va_end(args);
    return length;
}

}

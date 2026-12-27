// The parts of the log that need no console: text formatting, the line buffer, where a byte lands in the file, and the black
// box's sector. Shared by src/hw/log.cpp, src/hw/watchdog.cpp, src/host/log.cpp and tests/crash/. The formatting is
// used by src/sdk/os/report.cpp too, so no C library header here: the game has none. Everyone else uses gxb/log.h.
#pragma once

#include <stdarg.h>
#include <stdint.h>

// Lines may be logged from an interrupt, where the FPU and SSE registers still belong to the thread that was interrupted.
#if defined(__i386__)
#pragma clang attribute push(__attribute__((target("general-regs-only"))), apply_to = function)
#endif

namespace gxb::core {

// --- text ---------------------------------------------------------------------------------------------------------------
// Our own, because the C library's may use the heap, thread-local storage and the FPU, and none of the three can be trusted
// after a crash.

struct Text {
    char* out;
    uint32_t size, used;  // `used` may pass `size`: that's how a cut is noticed
    void put(char c) {
        if (used < size) out[used] = c;
        ++used;
    }
};

struct Spec {
    bool left, zero, plus, space, alternate;
    int width, precision;  // precision -1: not given
};

inline void put_padded(Text& text, const Spec& spec, const char* sign, const char* body, int length, bool number) {
    int signs = static_cast<int>(__builtin_strlen(sign));
    int zeros = number && spec.precision > length ? spec.precision - length : 0;
    int pad = spec.width - signs - zeros - length;
    if (number && spec.zero && !spec.left && spec.precision < 0 && pad > 0) {
        zeros = pad;
        pad = 0;
    }
    for (int i = 0; !spec.left && i < pad; ++i) text.put(' ');
    for (int i = 0; i < signs; ++i) text.put(sign[i]);
    for (int i = 0; i < zeros; ++i) text.put('0');
    for (int i = 0; i < length; ++i) text.put(body[i]);
    for (int i = 0; spec.left && i < pad; ++i) text.put(' ');
}

// Digits of `value`, ending just before `end`. Returns where they start.
inline char* digits(uint64_t value, uint32_t base, bool upper, char* end) {
    const char* set = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    for (; value > 0xFFFFFFFFu; value /= base) *--end = set[value % base];
    uint32_t low = static_cast<uint32_t>(value);  // the usual case, without 64-bit division
    do {
        *--end = set[low % base];
        low /= base;
    } while (low);
    return end;
}

// %f from the bits of the double, up to 9 places.
inline void put_double(Text& text, Spec spec, uint64_t bits) {
    const char* sign = bits >> 63 ? "-" : spec.plus ? "+" : spec.space ? " " : "";
    int exponent = static_cast<int>(bits >> 52 & 0x7FF) - 1075;
    uint64_t mantissa = bits & 0xFFFFFFFFFFFFFull;
    if (exponent == 972 || exponent > 10) {  // not finite, or 2^63 and more
        spec.zero = false;
        const char* word = exponent != 972 ? "big" : mantissa ? "nan" : "inf";
        return put_padded(text, spec, sign, word, 3, false);
    }
    if (exponent != -1075) mantissa |= 1ull << 52;
    int places = spec.precision < 0 ? 6 : spec.precision > 9 ? 9 : spec.precision;
    uint64_t whole, part;  // part: the fraction times 2^60
    if (exponent >= 0) {
        whole = mantissa << exponent;
        part = 0;
    } else {
        int down = -exponent;
        whole = down < 64 ? mantissa >> down : 0;
        uint64_t rest = down < 64 ? mantissa & ((1ull << down) - 1) : mantissa;
        part = down <= 60 ? rest << (60 - down) : down - 60 < 64 ? rest >> (down - 60) : 0;
    }
    uint64_t half = 1ull << 59;
    for (int i = 0; i < places; ++i) half /= 10;
    part += half;
    if (part >> 60) {
        ++whole;
        part &= (1ull << 60) - 1;
    }
    char buffer[32];
    char* end = buffer + 21;
    char* start = digits(whole, 10, false, end);
    if (places || spec.alternate) *end++ = '.';
    for (int i = 0; i < places; ++i) {
        part *= 10;
        *end++ = static_cast<char>('0' + (part >> 60));
        part &= (1ull << 60) - 1;
    }
    spec.precision = -1;
    put_padded(text, spec, sign, start, static_cast<int>(end - start), true);
}

// Like vsnprintf, but the result is how many characters are in `out`, never more than size - 1, and `cut` says if some
// didn't fit. An unknown format is copied as it stands and ends the formatting, since its argument can't be skipped.
inline uint32_t format_text(char* out, uint32_t size, bool* cut, const char* format, va_list args) {
    Text text = {out, size - 1, 0};
    for (; *format; ++format) {
        if (*format != '%') {
            text.put(*format);
            continue;
        }
        const char* start = format++;
        Spec spec = {false, false, false, false, false, 0, -1};
        for (;; ++format) {
            if (*format == '-') spec.left = true;
            else if (*format == '0') spec.zero = true;
            else if (*format == '+') spec.plus = true;
            else if (*format == ' ') spec.space = true;
            else if (*format == '#') spec.alternate = true;
            else break;
        }
        if (*format == '*') {
            spec.width = va_arg(args, int);
            if (spec.width < 0) spec.left = true, spec.width = -spec.width;
            ++format;
        }
        for (; *format >= '0' && *format <= '9'; ++format) spec.width = spec.width * 10 + *format - '0';
        if (*format == '.') {
            spec.precision = 0;
            if (*++format == '*') spec.precision = va_arg(args, int), ++format;
            for (; *format >= '0' && *format <= '9'; ++format) spec.precision = spec.precision * 10 + *format - '0';
        }
        int longs = 0, shorts = 0;
        for (;; ++format) {
            if (*format == 'l') ++longs;
            else if (*format == 'h') ++shorts;
            else if (*format == 'z') longs = sizeof(__SIZE_TYPE__) == 8 ? 2 : 0;
            else break;
        }
        if (longs == 1 && sizeof(long) == 8) longs = 2;
        char buffer[24];
        char* end = buffer + sizeof buffer;
        char kind = *format;
        if (kind == 'd' || kind == 'i') {
            int64_t value = longs > 1 ? va_arg(args, long long) : va_arg(args, int);
            if (shorts == 1) value = static_cast<int16_t>(value);
            if (shorts > 1) value = static_cast<int8_t>(value);
            uint64_t size_of = value < 0 ? 0 - static_cast<uint64_t>(value) : static_cast<uint64_t>(value);
            char* at = digits(size_of, 10, false, end);
            put_padded(text, spec, value < 0 ? "-" : spec.plus ? "+" : spec.space ? " " : "", at, static_cast<int>(end - at), true);
        } else if (kind == 'u' || kind == 'x' || kind == 'X') {
            uint64_t value = longs > 1 ? va_arg(args, unsigned long long) : va_arg(args, unsigned);
            if (shorts == 1) value = static_cast<uint16_t>(value);
            if (shorts > 1) value = static_cast<uint8_t>(value);
            char* at = digits(value, kind == 'u' ? 10 : 16, kind == 'X', end);
            put_padded(text, spec, spec.alternate && value && kind != 'u' ? (kind == 'x' ? "0x" : "0X") : "", at,
                       static_cast<int>(end - at), true);
        } else if (kind == 'p') {
            char* at = digits(reinterpret_cast<uintptr_t>(va_arg(args, void*)), 16, false, end);
            spec.precision = 8;
            put_padded(text, spec, "", at, static_cast<int>(end - at), true);
        } else if (kind == 'c') {
            char c = static_cast<char>(va_arg(args, int));
            put_padded(text, spec, "", &c, 1, false);
        } else if (kind == 's') {
            const char* body = va_arg(args, const char*);
            if (!body) body = "(null)";
            int length = 0;
            while ((spec.precision < 0 || length < spec.precision) && body[length]) ++length;
            put_padded(text, spec, "", body, length, false);
        } else if (kind == 'f' || kind == 'F') {
#if defined(__i386__)
            uint64_t bits = va_arg(args, unsigned long long);  // same bytes on the stack, and no FPU register touched
#else
            double value = va_arg(args, double);
            uint64_t bits;
            __builtin_memcpy(&bits, &value, sizeof bits);
#endif
            put_double(text, spec, bits);
        } else if (kind == '%') {
            text.put('%');
        } else {
            while (*start) text.put(*start++);
            break;
        }
    }
    uint32_t used = text.used < text.size ? text.used : text.size;
    out[used] = '\0';
    if (cut) *cut = text.used > text.size;
    return used;
}

constexpr uint32_t kLine = 256;

// One log line in the format boot.log has had since F02: seconds, text, CR LF. No line break inside the text survives, so
// one call is one line. Returns its length.
inline uint32_t make_line(char (&line)[kLine], uint32_t ms, const char* format, va_list args) {
    char* end = line + 12;
    char* at = end;
    *--at = ' ';
    for (int i = 0; i < 3; ++i, ms /= 10) *--at = static_cast<char>('0' + ms % 10);
    *--at = '.';
    at = digits(ms, 10, false, at);
    while (at > line + 1) *--at = ' ';  // "%6u.%03u ", and never wider: 32-bit milliseconds have 7 digits of seconds
    if (at > line) __builtin_memmove(line, at, static_cast<__SIZE_TYPE__>(end - at)), end -= at - line;
    uint32_t used = static_cast<uint32_t>(end - line);
    bool cut;
    uint32_t text = format_text(line + used, kLine - used - 2, &cut, format, args);
    for (uint32_t i = 0; i < text; ++i) {
        if (static_cast<unsigned char>(line[used + i]) < ' ') line[used + i] = ' ';
    }
    used += text;
    if (cut) __builtin_memcpy(line + used - 3, "...", 3);
    line[used++] = '\r';
    line[used++] = '\n';
    return used;
}

// --- lock ---------------------------------------------------------------------------------------------------------------
// Held for a copy of at most 256 bytes. The Xbox has one CPU, so interrupts off is a lock that works everywhere, also for
// an interrupt that comes while a thread holds it, and that a crash can't leave locked.
struct Lock {
#if defined(_XBOX)
    uint32_t flags;
    Lock() { __asm__ volatile("pushfl\n\tpopl %0\n\tcli" : "=r"(flags) : : "memory"); }
    ~Lock() { __asm__ volatile("pushl %0\n\tpopfl" : : "r"(flags) : "memory", "cc"); }
#else
    static inline char taken = 0;
    Lock() { while (__atomic_test_and_set(&taken, __ATOMIC_ACQUIRE)) {} }
    ~Lock() { __atomic_clear(&taken, __ATOMIC_RELEASE); }
#endif
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

// --- buffer -------------------------------------------------------------------------------------------------------------
// Positions count every byte ever logged. A line that doesn't fit because the disk is behind is dropped and counted: the
// game never waits, and lines not written yet are never overwritten. Written ones stay readable until overwritten.
template <uint32_t Size>
struct Ring {
    static_assert((Size & (Size - 1)) == 0);
    char data[Size];
    uint32_t head, written, lost;

    bool push(const char* line, uint32_t length) {
        Lock lock;
        char note[40] = "       (";  // where a line has its time
        uint32_t extra = 0;
        if (lost) {
            char* end = note + 18;
            char* at = digits(lost, 10, false, end);
            __builtin_memmove(note + 8, at, static_cast<__SIZE_TYPE__>(end - at));
            extra = 8 + static_cast<uint32_t>(end - at);
            __builtin_memcpy(note + extra, " lines lost)\r\n", 14);
            extra += 14;
        }
        if (length + extra > Size - (head - written)) {
            ++lost;
            return false;
        }
        copy_in(note, extra);
        copy_in(line, length);
        lost = 0;
        return true;
    }
    void copy_in(const char* from, uint32_t length) {
        for (uint32_t i = 0; i < length; ++i) data[(head + i) & (Size - 1)] = from[i];
        head += length;
    }
    // The end of the log, from the start of a line. Returns the length.
    uint32_t tail(char* out, uint32_t room) {
        Lock lock;
        uint32_t have = head < Size ? head : Size;
        uint32_t from = head - (have < room ? have : room);
        if (from != 0) {
            while (from != head && data[(from - 1) & (Size - 1)] != '\n') ++from;
        }
        for (uint32_t i = 0; i < head - from; ++i) out[i] = data[(from + i) & (Size - 1)];
        return head - from;
    }
};

// --- file ---------------------------------------------------------------------------------------------------------------
// boot.log never grows past 512 KB. The first 256 KB, with the boot, stay; after that the second 256 KB are written over
// and over, with a marker after the newest line.
constexpr uint32_t kKept = 256 * 1024, kTurning = 256 * 1024;
constexpr uint32_t kFileLimit = kKept + kTurning;
constexpr char kMarker[] = "\r\n=== newest line above, oldest below ===\r\n";

constexpr uint32_t file_at(uint32_t position) {
    return position < kKept ? position : kKept + (position - kKept) % kTurning;
}

// When the log's thread writes. Each time costs the disk two or three moves of its head, to the file, its folder and back to what it was
// reading, which is 30 to 60 ms on a disk as old as the console. A stage's start has 20 lines a second. So they are collected: for two
// seconds, or until half of the buffer is full. What a freeze takes with it is in the black box, and a crash writes all of it.
class Batch {
  public:
    static constexpr uint32_t kMostMs = 2000, kStarvedMs = 4000;
    bool due(uint32_t behind, uint32_t half, uint32_t now_ms) {
        if (!behind) {
            waits_ = false;
            return false;
        }
        if (!waits_) waits_ = true, since_ = now_ms;
        if (behind < half && now_ms - since_ < kMostMs) return false;
        waits_ = false;
        return true;
    }

  private:
    bool waits_;
    uint32_t since_;
};

// Writes what isn't in the file yet, in pieces that are in one row both in memory and in the file.
// `write(data, length, at)` returns false on an error; the piece is then given up, or the buffer would stay full.
// Two of these at once do no harm: a position always has the same bytes and the same place. Except for the marker, which is
// why callers other than the crash report take turns.
template <uint32_t Size, typename Write>
bool drain(Ring<Size>& ring, Write write) {
    bool good = true, any = false;
    for (;;) {
        uint32_t from, to;
        {
            Lock lock;
            from = ring.written;
            to = ring.head;
        }
        if (from == to) break;
        uint32_t length = to - from, row = Size - (from & (Size - 1)), left = file_at(from) < kKept ? kKept : kFileLimit;
        left -= file_at(from);
        if (length > row) length = row;
        if (length > left) length = left;
        good &= write(ring.data + (from & (Size - 1)), length, file_at(from));
        any = true;
        Lock lock;
        if (static_cast<int32_t>(from + length - ring.written) > 0) ring.written = from + length;
    }
    uint32_t end = ring.written;
    if (any && end > kKept) {
        uint32_t at = file_at(end), length = sizeof kMarker - 1;
        if (at == kKept) at = kFileLimit;  // the end of the file is marker enough
        if (length > kFileLimit - at) length = kFileLimit - at;
        if (length) good &= write(kMarker, length, at);
    }
    return good;
}

// The logs of earlier starts: boot.log is this one's, boot_prev.log the last one's, boot_2.log to boot_8.log are older and older.
constexpr uint32_t kOldLogs = 8;
inline void log_name(uint32_t age, char (&out)[16]) {
    const char* const name = age == 0 ? "boot.log" : age == 1 ? "boot_prev.log" : "boot_0.log";
    uint32_t i = 0;
    for (; name[i]; ++i) out[i] = name[i];
    out[i] = 0;
    if (age > 1) out[5] = static_cast<char>('0' + age);
}

enum class Moved { kYes, kNothingThere, kInTheWay };

// At a start, before boot.log is made: each log gets one older, the oldest goes if there is no hole before it.
//   Moved move(uint32_t age)    gives the log the name of the next older one, if that is free
//   void remove(uint32_t age)
// Always the oldest first, so after a power cut between any two steps every log is there once and in order. That leaves a hole, which the
// next start fills instead of removing one.
template <typename Folder>
void shift_logs(const Folder& folder) {
    uint32_t age = 0;
    while (age < kOldLogs && folder.move(age) == Moved::kInTheWay) ++age;
    if (age == kOldLogs) folder.remove(age);
    while (age) {
        if (folder.move(--age) == Moved::kInTheWay) return;  // the disk doesn't want to
    }
}

// --- black box ----------------------------------------------------------------------------------------------------------
// One disk sector of text: "GXBBOX1 <checksum>\n", what the caller says, then the end of the log.
constexpr uint32_t kSector = 512, kBoxText = 17;

inline uint32_t checksum(const char* data, uint32_t length) {  // CRC-32
    uint32_t value = ~0u;
    for (uint32_t i = 0; i < length; ++i) {
        value ^= static_cast<unsigned char>(data[i]);
        for (int bit = 0; bit < 8; ++bit) value = value >> 1 ^ (value & 1 ? 0xEDB88320u : 0);
    }
    return ~value;
}

// `used` bytes of text are already in place from kBoxText on.
inline void box_seal(char (&sector)[kSector], uint32_t used) {
    if (used > kSector - kBoxText - 1) used = kSector - kBoxText - 1;
    for (uint32_t i = kBoxText + used; i < kSector - 1; ++i) sector[i] = ' ';
    sector[kSector - 1] = '\n';
    uint32_t sum = checksum(sector + kBoxText, kSector - kBoxText);
    __builtin_memcpy(sector, "GXBBOX1 00000000\n", kBoxText);
    for (int i = 15; i > 7; --i, sum >>= 4) sector[i] = "0123456789abcdef"[sum & 15];
}

inline bool box_good(const char (&sector)[kSector]) {
    uint32_t sum = 0;
    for (int i = 8; i < 16; ++i) {
        char c = sector[i];
        sum = sum << 4 | static_cast<uint32_t>(c >= 'a' ? c - 'a' + 10 : c - '0');
    }
    return !__builtin_memcmp(sector, "GXBBOX1 ", 8) && sum == checksum(sector + kBoxText, kSector - kBoxText);
}

// The box starts with what the program was doing. With this, both triggers of a pad were down (gxb_watchdog_triggers()).
constexpr char kBoxTriggers[] = "running, L + R held,";
inline bool box_before_reset(const char (&sector)[kSector]) {
    return !__builtin_memcmp(sector + kBoxText, kBoxTriggers, sizeof kBoxTriggers - 1);
}

inline uint32_t first_line(const char* text, uint32_t length) {
    uint32_t end = 0;
    while (end < length && text[end] != '\r' && text[end] != '\n') ++end;
    return end;
}

}  // namespace gxb::core

#if defined(__i386__)
#pragma clang attribute pop
#endif

// Compiled for both targets by test_layout.py, never run. Each constant must have the same value in both, and the one
// written there. It covers what i686 Windows and i686 Linux do differently by themselves, and what the game relies on.
#include <stddef.h>
#include <stdint.h>

#define SIZE(name, type) extern "C" const unsigned size_##name = sizeof(type); extern "C" const unsigned align_##name = alignof(type)
#define OFFSET(name, type, member) extern "C" const unsigned offset_##name = offsetof(type, member)

struct LongLong { char a; long long b; };
struct Double { char a; double b; char c; };
struct LongDouble { char a; long double b; };
struct Wide { char a; wchar_t b; char c; };
struct Nested { char a; LongLong b[2]; char c; };
struct Array { int a; double b[3]; int c; };
union Either { char a[9]; long long b; };
enum Kind { KIND_A };
struct Enum { char a; Kind b; char c; };
struct Bits { unsigned char a : 3; unsigned int b : 5; unsigned char c : 2; };
struct BitsMixed { unsigned short a : 12; unsigned char b : 6; unsigned int c : 20; char d; };
struct BitsLong { int a : 4; long long b : 40; int c : 4; };
struct BitsZero { char a : 2; int : 0; char b : 2; };
struct Base { long long a; char b; };
struct Derived : Base { char c; };            // may start inside Base's padding
struct Virtual { virtual ~Virtual(); double a; char b; };
struct VirtualChild : Virtual { char c; long long d; };
struct Two : LongLong, Virtual { char e; };
struct Diamond : virtual Base { char f; };
struct __attribute__((packed)) Packed { char a; double b; long long c; };
struct __attribute__((aligned(32))) Aligned { char a; };
struct Pointers { char a; int Base::*b; void (Virtual::*c)(); char d; };
struct Vector { char a; float b[4] __attribute__((aligned(16))); char c; };

SIZE(pointer, void*); SIZE(long, long); SIZE(wchar, wchar_t); SIZE(long_double, long double); SIZE(size_t, size_t);
SIZE(LongLong, LongLong); SIZE(Double, Double); SIZE(LongDouble, LongDouble); SIZE(Wide, Wide); SIZE(Nested, Nested);
SIZE(Array, Array); SIZE(Either, Either); SIZE(Enum, Enum); SIZE(Bits, Bits); SIZE(BitsMixed, BitsMixed);
SIZE(BitsLong, BitsLong); SIZE(BitsZero, BitsZero); SIZE(Derived, Derived); SIZE(Virtual, Virtual);
SIZE(VirtualChild, VirtualChild); SIZE(Two, Two); SIZE(Diamond, Diamond); SIZE(Packed, Packed); SIZE(Aligned, Aligned);
SIZE(Pointers, Pointers); SIZE(Vector, Vector);

OFFSET(LongLong_b, LongLong, b); OFFSET(Double_c, Double, c); OFFSET(LongDouble_b, LongDouble, b); OFFSET(Wide_c, Wide, c);
OFFSET(Nested_c, Nested, c); OFFSET(Array_c, Array, c); OFFSET(Enum_c, Enum, c); OFFSET(BitsMixed_d, BitsMixed, d);
OFFSET(Packed_c, Packed, c); OFFSET(Pointers_d, Pointers, d); OFFSET(Vector_c, Vector, c);
extern "C" const unsigned offset_Derived_c = __builtin_offsetof(Derived, c);
extern "C" const unsigned offset_VirtualChild_c = __builtin_offsetof(VirtualChild, c);
extern "C" const unsigned offset_VirtualChild_d = __builtin_offsetof(VirtualChild, d);
extern "C" const unsigned offset_Two_e = __builtin_offsetof(Two, e);

extern "C" const unsigned signed_char = (char)-1 < 0;
extern "C" const unsigned signed_wchar = (wchar_t)-1 < 0;
// Stored as unsigned, but C++ turns it into an int in comparisons and arithmetic, because every value fits.
extern "C" const unsigned enum_is_unsigned = __is_same(__underlying_type(Kind), unsigned);
extern "C" const unsigned enum_compares_as_int = (Kind)-1 < 0;

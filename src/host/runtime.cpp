// The few symbols that a C++ program on Linux takes from its compiler's start files, which we don't link.
extern "C" {

void* __dso_handle = nullptr;

[[noreturn]] void __cxa_pure_virtual() { __builtin_trap(); }

}

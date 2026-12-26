// The few C++ runtime symbols our link needs. They normally come from RXDK's libcpp.lib, which we don't link: it
// brings about 200 KB of exception tables (docs/lessons-from-rxdk-ports.md). libcppnothrow.lib has only new and delete.
// Built without LTO, because libraries refer to these.

// Two classes in libxapi's USB code were built with RTTI, so their type data points at these tables. Only dynamic_cast,
// typeid and exceptions ever read them, and we use none of those.
extern "C" {
extern const void* const gxb_class_type_info[8] __asm__("__ZTVN10__cxxabiv117__class_type_infoE");
extern const void* const gxb_si_class_type_info[8] __asm__("__ZTVN10__cxxabiv120__si_class_type_infoE");
const void* const gxb_class_type_info[8] = {};
const void* const gxb_si_class_type_info[8] = {};

[[noreturn]] void __cxa_pure_virtual() { __builtin_trap(); }
}

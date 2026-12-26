// SPDX-License-Identifier: GPL-3.0-only
//
// Enough of an Xbox to run our own default.xbe (card S06): its CPU, its kernel's threads, waits, memory and files, a slow disk, and a
// clock that only moves when something happens, so every run is the same.
//
// A test puts functions of its own in place of the program's, by the names in default.map, and can call the program's from a
// Script, which looks like ordinary code and runs as a thread of the console.
//
// No sound, no pads, and the GPU only with gpu.h. The kernel is only what our program calls; anything else stops with its number.
#pragma once

#include <array>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "cpu.h"

// gxb_fatal was called, or the program did something it can't.
struct Stopped : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Machine;
class Script;

struct Thread {
    Cpu cpu;
    u32 object = 0, stack_low = 0, stack_high = 0;
    int base = 8, priority = 8, irql = 0, suspended = 0;
    bool interrupted = false;  // it was in the middle of its work when it lost the CPU, not in a call that waits
    enum { kReady, kWaiting, kDone } state = kReady;
    u32 waits_for = 0;
    u64 wait_number = 0, turn = 0;
    bool handle_wait = false;
    std::string name;
    std::vector<Script*> scripts;
    struct Raised {
        std::string what;
        u32 handler_at, record, context;  // the entry of the list at fs:[0] whose handler runs, and what it was given
    };
    std::vector<Raised> raised;  // exceptions that are being handled
};

// Test code as a thread of the console. Only inside of its own function.
class Script {
  public:
    Script(Machine& machine, Thread& thread, std::function<u32(Script&)> body);
    ~Script();

    Machine& m;
    Thread& t;

    u32 arg(int i) const;                                           // of the function that this stands for
    u32 call(u32 function, std::vector<u32> args = {}, u32 self = 0);  // self: `this`
    u32 call(const std::string& name, std::vector<u32> args = {}, u32 self = 0);
    u32 call_back(u32 function, std::vector<u32> args);             // as the kernel does: the function has to take its arguments off the stack
    u32 string(const std::string& s);                               // on the thread's stack, until the script ends
    u32 room(u32 bytes);
    void sleep_ms(u32 ms);                                          // without the game's scheduler knowing

  private:
    friend class Machine;
    bool resume();  // runs until the next call or the end; true: there is a call to make
    void yield();

    std::function<u32(Script&)> body_;
    std::thread worker_;
    std::mutex lock_;
    std::condition_variable turn_;
    bool mine_ = false, ended_ = false, quit_ = false;
    std::exception_ptr error_;
    u32 entry_sp_, sp_, target_ = 0, self_ = 0, result_ = 0, args_at_ = 0;
    bool takes_ = false;
    std::vector<u32> args_;
};

struct File {
    std::string path;
    std::vector<u8> bytes;
};

class Machine {
  public:
    static inline u32 interrupted_stack = 0;  // every 64 instructions, the 2 KB under the stack get this word, unless it's 0
    static inline u32 instruction_ns = 2;  // a guess: there are no caches here
    static inline int dirt = 0xCD;  // fills memory at the start. A program that goes another way with another number reads what it never wrote

    // Bytes. With more than 64 MB the program still sees 64, and gets the rest only for what doesn't fit there. No console is like that:
    // it is for measuring how much something would need (census.h). Set it before a Machine is made; at most 208 MB:
    // above, the chips are in the second view.
    static inline u32 ram = 64u << 20;

    explicit Machine(const std::string& build);  // the folder with default.xbe and default.map
    ~Machine();

    u8* memory;
    u64 now = 0;  // ns
    std::vector<std::string> log;
    bool print = false;

    // For the profiler (src/hw/prof.cpp), which looks at other threads: the kernel's clock ticks every millisecond, a wait ends with a tick, and a
    // thread without the CPU looks as the kernel leaves it: its state and priority, the ticks that hit it, and on its stack the interrupt's
    // frame. Off, a wait ends when its time is over, and nobody writes any of this. Set it before the program starts.
    bool ticks = false;
    static constexpr u64 kTick = 1'000'000;

    // What the dashboard has set, by its number in the kernel: the region NTSC, no video flags (0x10000: 16:9).
    std::map<u32, u32> settings = {{0x103, 0x100}, {8, 0}};

    // The disk: D:\ is a table of files. Each read costs a seek, unless it goes on where the last one ended, and its bytes.
    std::map<std::string, std::vector<u8>> files;  // "GALAXY.GXP"
    bool map_file(const std::string& path, const std::string& name);  // one that is only read, and may be bigger than this computer's memory
    u64 seek_ns = 12'000'000, bytes_per_second = 12'000'000;
    std::function<bool(u32 offset, u32 bytes)> disk_good;
    std::function<void(u32 to, u32 bytes)> disk_gave;
    Cache cache{ram};
    u32 disk_reads = 0;
    u64 disk_bytes = 0;

    // The program's names.
    u32 symbol(const std::string& name) const;  // the whole name or, if only one fits, its start; C names without the first _
    bool has(const std::string& name) const;
    std::string name_of(u32 address) const;
    std::vector<std::string> names_with(const std::string& part) const;

    using Native = std::function<void(Thread&)>;
    void replace(const std::string& name, std::function<u32(Script&)> body);  // a cdecl function
    void replace_simple(const std::string& name, std::function<u32(Thread&)> f, int stdcall = 0);  // can't call or wait. stdcall: how many arguments it takes away
    void replace_end(const std::string& name, Native f);  // one that never returns: the innermost Script's call ends instead, with 0
    void observe(const std::string& name, Native f);  // instead of whoever did before
    void observe_at(u32 address, Native f);
    void observe_too(const std::string& name, Native f);  // after whoever did before
    void observe_at_too(u32 address, Native f);
    u32 function(std::function<u32(Script&)> body);                       // a function pointer for the program

    Thread& start(const std::string& name, std::function<u32(Script&)> body, int priority = 8);
    // Until `done` says so, looking after every change of threads. Throws Stopped, or Fault when all threads wait for each other.
    void run(const std::function<bool()>& done, u64 limit_ns = 600'000'000'000ull);
    void after(u64 ns, std::function<void()> f);

    template <class T> T load(u32 at) const {
        T v;
        memcpy(&v, memory + at, sizeof v);
        return v;
    }
    template <class T> void store(u32 at, T v) { memcpy(memory + at, &v, sizeof v); }
    std::string string(u32 at) const { return at ? reinterpret_cast<const char*>(memory + at) : "(null)"; }
    std::string format(u32 format, u32 args) const;
    static u32 arg(const Thread& t, int i) {
        u32 v;
        memcpy(&v, t.cpu.memory + t.cpu.r[ESP] + 4 + 4 * i, 4);
        return v;
    }
    static constexpr int kWhole = 60;
    std::string where(const Thread& t, int deep = 14) const;  // names, the innermost first, by the CPU's own list of calls (Cpu::Frame)
    u32 stack_used(const Thread& t) const;                   // the most it ever was. An array that nobody wrote to, at the deepest place, doesn't show
    std::string registers(const Cpu& cpu) const;
    std::string all_threads() const;                         // the running one first, with all of its stack and its registers
    void say(const std::string& line);

    // A division that the CPU refuses. As the kernel does, the handlers in the list at fs:[0] are asked, then this one if there is any.
    // Nobody who goes on: a Fault.
    u32 last_handler = 0;
    u32 divide_code = 0xC0000094;  // the kernel's, for both kinds
    std::function<void(u32 at)> divided;  // told when somebody has gone on, with the place of the division
    [[noreturn]] void give_up(Thread& t);  // the Fault, with the thread as it was

    u32 free_pages = ram / 4096;
    u32 take_contiguous(u32 bytes, u32 low, u32 high, u32 align);
    u32 take_virtual(u32 bytes);
    void commit(u32 at, u32 bytes);
    Thread* current = nullptr;
    std::vector<std::unique_ptr<Thread>> threads;

    // For parts of the console that are files of their own (gpu.h).
    void set_io(Io* io);
    void import(int ordinal, int args, std::function<u32(Thread&)> f, bool fast = false);  // a function of the kernel, also in place of an older one
    u32 exported(int ordinal) const { return exports_.at(ordinal); }
    void signal_event(u32 object) { signal(object); }

  private:
    friend class Script;
    struct Trap {
        std::function<bool(Thread&)> f;  // true: go on with `original`, false: it changed the thread itself
        u8 original;
    };
    struct Event {
        u64 at, number;
        std::function<void()> f;
        bool operator<(const Event& other) const { return at != other.at ? at < other.at : number < other.number; }
    };
    struct Handle {
        enum { kFile, kThread, kOther } kind;
        u32 object;
        std::string path;
        bool writes;
        u32 place = 0;  // of the next read or write without one
    };
    struct View {
        const u8* data;
        u32 size;
    };
    View view(const std::string& name) const;
    std::map<std::string, View> mapped_;
    std::set<std::string> folders_;
    void show_threads();

    void load_program(const std::string& build);
    void load_map(const std::string& path);
    void kernel();
    void data(int ordinal, u32 bytes, std::function<void(u32)> fill);
    void trap(u32 at, std::function<bool(Thread&)> f);
    void resume_script(Thread& t);
    void begin_script(Thread& t, std::function<u32(Script&)> body);
    Thread& new_thread(u32 stack_bytes, u32 tls_bytes);
    void ready(Thread& t);
    u32 wait(Thread& t, u32 object, s64 timeout, bool timed, bool by_handle = false);
    void signal(u32 object);
    bool take_signal(u32 object);
    void reschedule() { switch_ = true; }
    void set_priority(Thread& t, int priority);
    u32 read_file(Thread& t);
    void finish(Thread& t);
    void raise(Thread& t, const std::string& what);
    void ask_handler(Thread& t);
    void resume(Thread& t);

    std::map<std::string, std::vector<u32>> names_;
    std::map<u32, std::string> addresses_;
    std::map<u32, Trap> traps_;
    std::map<int, u32> exports_;
    std::set<Event> events_;
    std::map<u32, Handle> handles_;
    std::map<u32, u32> blocks_;  // contiguous
    std::vector<bool> pages_;
    std::string disk_file_;
    u64 disk_next_ = 0, disk_free_ = 0;
    u64 number_ = 0;
    u32 next_handle_ = 0x100, next_trap_ = 0xFE000000, next_virtual_ = 0x01000000, next_system_ = 0xD0000000, return_trap_ = 0, handled_trap_ = 0;
    std::vector<std::pair<u32, u32>> code_;
    bool is_code(u32 at) const {
        for (const auto& [low, high] : code_) {
            if (at >= low && at < high) return true;
        }
        return false;
    }
    bool switch_ = false;
    Io* io_ = nullptr;
};

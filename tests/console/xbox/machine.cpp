// SPDX-License-Identifier: GPL-3.0-only
#include "machine.h"

#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <sstream>
#include <utility>

namespace {

constexpr u32 kRam = 64 * 1024 * 1024, kPage = 4096;
constexpr u64 kQuantum = 20'000'000;
constexpr u32 kCachedView = 0x80000000, kCombinedView = 0xF0000000;

u8* the_memory;
u32 bad_address;
sigjmp_buf bad_access;
volatile sig_atomic_t running;

void on_signal(int number, siginfo_t* info, void*) {
    const uintptr_t at = reinterpret_cast<uintptr_t>(info->si_addr) - reinterpret_cast<uintptr_t>(the_memory);
    if (!running || at >> 32) {
        signal(number, SIG_DFL);
        return;
    }
    bad_address = static_cast<u32>(at);
    siglongjmp(bad_access, 1);
}

std::vector<u8> read_all(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("no file " + path);
    return {std::istreambuf_iterator<char>(file), {}};
}

}  // namespace

// --- scripts ----------------------------------------------------------------------------------------------------------------

Script::Script(Machine& machine, Thread& thread, std::function<u32(Script&)> body)
    : m(machine), t(thread), body_(std::move(body)), entry_sp_(thread.cpu.r[ESP]), sp_(thread.cpu.r[ESP] - 64) {
    worker_ = std::thread([this] {
        {
            std::unique_lock hold(lock_);
            turn_.wait(hold, [this] { return mine_; });
        }
        if (!quit_) {
            try {
                result_ = body_(*this);
            } catch (...) {
                error_ = std::current_exception();
            }
        }
        std::lock_guard hold(lock_);
        ended_ = true;
        mine_ = false;
        turn_.notify_all();
    });
}

Script::~Script() {
    {
        std::lock_guard hold(lock_);
        quit_ = true;
        mine_ = true;
        turn_.notify_all();
    }
    worker_.join();
}

struct ScriptQuit {};

bool Script::resume() {
    std::unique_lock hold(lock_);
    mine_ = true;
    turn_.notify_all();
    turn_.wait(hold, [this] { return !mine_; });
    if (error_) std::rethrow_exception(error_);
    return !ended_;
}

void Script::yield() {
    std::unique_lock hold(lock_);
    mine_ = false;
    turn_.notify_all();
    turn_.wait(hold, [this] { return mine_; });
    if (quit_) throw ScriptQuit();
}

u32 Script::arg(int i) const { return m.load<u32>(entry_sp_ + 4 + 4 * i); }
u32 Script::call(const std::string& name, std::vector<u32> args, u32 self) { return call(m.symbol(name), std::move(args), self); }
u32 Script::call(u32 function, std::vector<u32> args, u32 self) {
    target_ = function;
    args_ = std::move(args);
    self_ = self;
    yield();
    takes_ = false;
    return result_;
}
u32 Script::call_back(u32 function, std::vector<u32> args) {
    takes_ = true;
    return call(function, std::move(args));
}
u32 Script::room(u32 bytes) {
    sp_ = (sp_ - bytes) & ~15u;
    return sp_;
}
u32 Script::string(const std::string& s) {
    const u32 at = room(static_cast<u32>(s.size()) + 1);
    memcpy(m.memory + at, s.c_str(), s.size() + 1);
    return at;
}
void Script::sleep_ms(u32 ms) {
    const u32 time = room(8);
    m.store<s64>(time, -static_cast<s64>(ms) * 10000);
    call(m.exports_.at(99), {0, 0, time});
}

void Machine::begin_script(Thread& t, std::function<u32(Script&)> body) {
    t.scripts.push_back(new Script(*this, t, std::move(body)));
    resume_script(t);
}

void Machine::resume_script(Thread& t) {
    Script& s = *t.scripts.back();
    if (s.resume()) {
        u32 sp = s.sp_ - 4 * static_cast<u32>(s.args_.size());
        sp = ((sp + 0) & ~15u);
        for (size_t i = 0; i < s.args_.size(); ++i) store<u32>(sp + 4 * static_cast<u32>(i), s.args_[i]);
        t.cpu.r[ESP] = sp;
        if (s.self_) t.cpu.r[ECX] = s.self_;
        t.cpu.push(return_trap_);
        t.cpu.ip = s.target_;
        t.cpu.called(s.target_);
        s.args_at_ = sp;
        return;
    }
    t.cpu.r[EAX] = s.result_;
    t.cpu.r[ESP] = s.entry_sp_;
    t.scripts.pop_back();
    delete &s;
    t.cpu.ip = t.cpu.pop();
    t.cpu.returned();
}

// --- exceptions -------------------------------------------------------------------------------------------------------------

// What the kernel keeps on the thread's own stack: its frame, a CONTEXT (without the x87 and SSE registers: a handler that needs them
// to come back has to do that itself) and an EXCEPTION_RECORD. winnt.h's offsets.
void Machine::raise(Thread& t, const std::string& what) {
    constexpr u32 kContext = 568, kRecord = 80;
    const Cpu& cpu = t.cpu;
    const u32 context = (cpu.r[ESP] - 256 - kContext) & ~3u, record = context - kRecord;
    if (record < t.stack_low + 256) throw Fault(what + ", and there is no stack left for its handler");
    memset(memory + record, 0xCD, kContext + kRecord);
    const auto put = [&](u32 offset, u32 v) { store<u32>(context + offset, v); };
    put(0, 0x10007);
    put(520, cpu.r[EDI]), put(524, cpu.r[ESI]), put(528, cpu.r[EBX]), put(532, cpu.r[EDX]), put(536, cpu.r[ECX]), put(540, cpu.r[EAX]);
    put(544, cpu.r[EBP]), put(548, cpu.ip), put(552, 8), put(556, cpu.flags()), put(560, cpu.r[ESP]), put(564, 16);
    store<u32>(record, divide_code), store<u32>(record + 4, 0), store<u32>(record + 8, 0), store<u32>(record + 12, cpu.ip), store<u32>(record + 16, 0);
    t.raised.push_back({what, load<u32>(cpu.fs), record, context});
    ask_handler(t);
}

void Machine::resume(Thread& t) {
    const u32 context = t.raised.back().context;
    const auto was = [&](u32 offset) { return load<u32>(context + offset); };
    t.cpu.r[EDI] = was(520), t.cpu.r[ESI] = was(524), t.cpu.r[EBX] = was(528), t.cpu.r[EDX] = was(532), t.cpu.r[ECX] = was(536), t.cpu.r[EAX] = was(540);
    t.cpu.r[EBP] = was(544), t.cpu.ip = was(548), t.cpu.r[ESP] = was(560);
    t.cpu.set_flags(was(556));
}

void Machine::give_up(Thread& t) {
    resume(t);
    throw Fault(t.raised.back().what);
}

void Machine::ask_handler(Thread& t) {
    const Thread::Raised& now = t.raised.back();
    u32 handler = last_handler;
    if (now.handler_at != 0xFFFFFFFF) {
        if (!now.handler_at) handler = 0;  // the last one has been asked
        else if (now.handler_at % 4 || now.handler_at < t.stack_low || now.handler_at >= t.stack_high) throw Fault(now.what + ", and the list of handlers is broken");
        else handler = load<u32>(now.handler_at + 4);
    }
    if (!handler) give_up(t);
    t.cpu.r[ESP] = (now.record - 64) & ~15u;
    for (const u32 v : {0u, now.context, now.handler_at, now.record}) t.cpu.push(v);
    t.cpu.push(handled_trap_);
    t.cpu.ip = handler;
    t.cpu.df = false;
    t.cpu.called(handler);
}

// --- program ----------------------------------------------------------------------------------------------------------------

Machine::Machine(const std::string& build) : pages_(ram / kPage) {
    memory = static_cast<u8*>(mmap(nullptr, (1ull << 32) + (1 << 16), PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0));
    if (memory == MAP_FAILED) throw std::runtime_error("no 4 GB of addresses");
    the_memory = memory;
    // The console's memory twice, as there: cached and write-combined.
    char name[] = "/tmp/gxb-ram-XXXXXX";
    const int file = mkstemp(name);
    unlink(name);
    if (file < 0 || ftruncate(file, ram) != 0) throw std::runtime_error("no file for memory");
    for (u32 view : {kCachedView, kCombinedView}) {
        if (mmap(memory + view, ram, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, file, 0) == MAP_FAILED) {
            throw std::runtime_error("no memory");
        }
    }
    close(file);
    memset(memory + kCachedView, dirt, ram);

    struct sigaction action = {};
    action.sa_sigaction = on_signal;
    action.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigaction(SIGSEGV, &action, nullptr);
    sigaction(SIGBUS, &action, nullptr);

    commit(0xFE000000, 0x100000);
    return_trap_ = next_trap_++;
    trap(return_trap_, [this](Thread& t) {
        Script& s = *t.scripts.back();
        s.result_ = t.cpu.r[EAX];
        const u32 taken = (t.cpu.r[ESP] - s.args_at_) / 4;
        if (s.takes_ && taken != s.args_.size()) {
            throw Fault(text("the kernel called %s with %zu arguments, and it took %u of them off the stack", name_of(s.target_).c_str(), s.args_.size(), taken));
        }
        resume_script(t);
        return false;
    });
    handled_trap_ = next_trap_++;
    trap(handled_trap_, [this](Thread& t) {
        Thread::Raised& now = t.raised.back();
        if (t.cpu.r[EAX] == 1) {  // not this one
            now.handler_at = now.handler_at == 0xFFFFFFFF ? 0 : load<u32>(now.handler_at);
            ask_handler(t);
            return false;
        }
        if (t.cpu.r[EAX] != 0) throw Fault(now.what + text(", and its handler answers %08x", t.cpu.r[EAX]));
        resume(t);
        const u32 at = load<u32>(now.record + 12);
        t.raised.pop_back();
        if (divided) divided(at);
        return false;
    });
    load_map(build + "/default.map");
    Cpu::name = [this](u32 at) { return name_of(at); };
    kernel();
    load_program(build);
}

Machine::~Machine() {
    for (auto& t : threads) {
        for (Script* s : t->scripts) delete s;
    }
    munmap(memory, (1ull << 32) + (1 << 16));
}

void Machine::commit(u32 at, u32 bytes) {
    const uintptr_t page = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
    const uintptr_t low = reinterpret_cast<uintptr_t>(memory + at) & ~(page - 1);
    const uintptr_t high = (reinterpret_cast<uintptr_t>(memory + at) + bytes + page - 1) & ~(page - 1);
    if (mprotect(reinterpret_cast<void*>(low), high - low, PROT_READ | PROT_WRITE) != 0) throw std::runtime_error("mprotect");
}

void Machine::load_program(const std::string& build) {
    const std::vector<u8> xbe = read_all(build + "/default.xbe");
    const auto at = [&](size_t offset) {
        u32 v;
        memcpy(&v, xbe.data() + offset, 4);
        return v;
    };
    if (memcmp(xbe.data(), "XBEH", 4) != 0) throw std::runtime_error("default.xbe isn't one");
    const u32 base = at(0x104), headers = at(0x108), size = at(0x10C);
    commit(base, size);
    free_pages -= (size + kPage - 1) / kPage;
    memcpy(memory + base, xbe.data(), headers);
    const u32 sections = at(0x11C), table = at(0x120) - base;
    for (u32 i = 0; i < sections; ++i) {
        const size_t s = table + 0x38 * i;
        const u32 to = at(s + 4), from = at(s + 12), bytes = at(s + 16);
        if (!(at(s) & 2)) {  // not in memory while the program runs: the picture for the dashboard. A console stops who reads it
            memset(memory + to, 0xCC, at(s + 8));
            continue;
        }
        memcpy(memory + to, xbe.data() + from, bytes);
        if (at(s) & 4) code_.push_back({to, to + at(s + 8)});  // executable: ours and one for each library
    }
    u32 thunks = at(0x158) ^ 0x5B6D40B6;
    if (thunks < base || thunks >= base + size) thunks = at(0x158) ^ 0xEFB1F152;
    for (; const u32 v = load<u32>(thunks); thunks += 4) {
        const int ordinal = static_cast<int>(v & 0x7FFFFFFF);
        if (!exports_.count(ordinal)) {
            const u32 stub = next_trap_++;
            exports_[ordinal] = stub;
            trap(stub, [ordinal](Thread& t) -> bool {
                throw Fault(text("the test has no kernel function %d, called from %08x", ordinal, t.cpu.load<u32>(t.cpu.r[ESP])));
            });
        }
        store<u32>(thunks, exports_[ordinal]);
    }
}

void Machine::load_map(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("no file " + path);
    std::string line;
    while (std::getline(file, line)) {
        unsigned at, size, align;
        int end = 0;
        if (sscanf(line.c_str(), "%x %x %u %n", &at, &size, &align, &end) != 3 || size || !end) continue;
        std::string name = line.substr(static_cast<size_t>(end));
        if (name.empty() || name.find(".obj:(") != std::string::npos || name.find(".o:(") != std::string::npos) continue;
        std::vector<u32>& all = names_[name];
        const u32 address = at + 0x10000;
        if (std::find(all.begin(), all.end(), address) == all.end()) all.push_back(address);
        if (name[0] != '.' || !addresses_.count(address)) addresses_[address] = name;
    }
}

bool Machine::has(const std::string& name) const {
    try {
        return symbol(name) != 0;
    } catch (const std::runtime_error&) {
        return false;
    }
}

u32 Machine::symbol(const std::string& name) const {
    for (const std::string& n : {"_" + name, name}) {
        const auto found = names_.find(n);
        if (found != names_.end()) {
            if (found->second.size() > 1) throw std::runtime_error("the program has more than one " + name);
            return found->second[0];
        }
    }
    std::set<u32> fits;
    for (auto i = names_.lower_bound(name); i != names_.end() && i->first.compare(0, name.size(), name) == 0; ++i) {
        fits.insert(i->second.begin(), i->second.end());
    }
    if (fits.size() != 1) throw std::runtime_error(text("the program has %zu functions named %s", fits.size(), name.c_str()));
    return *fits.begin();
}

std::vector<std::string> Machine::names_with(const std::string& part) const {
    std::vector<std::string> out;
    for (const auto& [name, all] : names_) {
        if (name.find(part) != std::string::npos && all.size() == 1 && is_code(all[0])) out.push_back(name);
    }
    return out;
}

std::string Machine::name_of(u32 address) const {
    auto i = addresses_.upper_bound(address);
    if (i == addresses_.begin()) return text("%08x", address);
    --i;
    if (address - i->first > 0x100000) return text("%08x, which is no code", address);  // far from everything in the map
    return text("%s+%x", i->second.c_str(), address - i->first);
}

std::string Machine::where(const Thread& t, int deep) const {
    std::string out = text("%08x %s", t.cpu.ip, name_of(t.cpu.ip).c_str());
    int found = 0;
    for (auto frame = t.cpu.frames.rbegin(); frame != t.cpu.frames.rend() && found < deep; ++frame) {
        if (frame->place < t.cpu.r[ESP] || !is_code(frame->back)) continue;  // returned from, or called by the machine
        out += "\n    " + name_of(frame->back);
        ++found;
    }
    return out;
}

// What the registers were, and the 16 numbers at each that is an address.
std::string Machine::registers(const Cpu& cpu) const {
    static constexpr const char* kNames[] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
    std::string out;
    for (int i = 0; i < 8; ++i) {
        std::string there;
        if (cpu.r[i] < 0xFD000000) {  // above are the chips
            u32 words[16];
            if (!sigsetjmp(bad_access, 0)) {
                running = 1;
                memcpy(words, memory + cpu.r[i], sizeof words);
                running = 0;
                for (const u32 word : words) there += text(" %08x", word);
            }
            running = 0;
        }
        out += text("    %s %08x", kNames[i], cpu.r[i]) + (there.empty() ? "" : ":" + there) + "\n";
    }
    return out;
}

std::string Machine::all_threads() const {
    std::string first, rest;
    for (const auto& t : threads) {
        if (t->state == Thread::kDone) continue;
        const bool running = t.get() == current;
        (running ? first : rest) += text("  thread %08x %s, priority %d, %s\n    ", t->object, t->name.c_str(), t->priority,
                                         running ? "running" : t->state == Thread::kReady ? "ready" : text("waits for %08x", t->waits_for).c_str()) +
                                    where(*t, running ? kWhole : 14) + "\n" + (running ? registers(t->cpu) : "");
    }
    return first + rest;
}

void Machine::say(const std::string& line) {
    log.push_back(line);
    if (print) printf("%10.3f %s\n", static_cast<double>(now) / 1e9, line.c_str());
}

// --- functions --------------------------------------------------------------------------------------------------------------

void Machine::trap(u32 at, std::function<bool(Thread&)> f) {
    const auto old = traps_.find(at);
    traps_[at] = {std::move(f), old != traps_.end() ? old->second.original : memory[at]};
    memory[at] = 0xF1;
}
void Machine::replace(const std::string& name, std::function<u32(Script&)> body) {
    trap(symbol(name), [this, body](Thread& t) {
        begin_script(t, body);
        return false;
    });
}
void Machine::replace_simple(const std::string& name, std::function<u32(Thread&)> f, int stdcall) {
    trap(symbol(name), [f, stdcall](Thread& t) {
        t.cpu.r[EAX] = f(t);
        t.cpu.ip = t.cpu.pop();
        t.cpu.r[ESP] += 4 * static_cast<u32>(stdcall);
        t.cpu.returned();
        return false;
    });
}
void Machine::replace_end(const std::string& name, Native f) {
    trap(symbol(name), [this, f](Thread& t) {
        f(t);
        t.cpu.r[ESP] = t.scripts.back()->args_at_;
        t.cpu.r[EAX] = 0;
        t.cpu.ip = return_trap_;
        return false;
    });
}
void Machine::observe(const std::string& name, Native f) { observe_at(symbol(name), std::move(f)); }
void Machine::observe_at(u32 address, Native f) {
    trap(address, [f](Thread& t) {
        f(t);
        return true;
    });
}
void Machine::observe_too(const std::string& name, Native f) { observe_at_too(symbol(name), std::move(f)); }
void Machine::observe_at_too(u32 at, Native f) {
    const auto old = traps_.find(at);
    trap(at, [f, before = old == traps_.end() ? nullptr : old->second.f](Thread& t) {
        const bool go_on = !before || before(t);
        if (go_on) f(t);
        return go_on;
    });
}
u32 Machine::function(std::function<u32(Script&)> body) {
    const u32 at = next_trap_++;
    trap(at, [this, body](Thread& t) {
        begin_script(t, body);
        return false;
    });
    return at;
}

std::string Machine::format(u32 at, u32 args) const {
    std::string out;
    const auto next = [&] {
        const u32 v = load<u32>(args);
        args += 4;
        return v;
    };
    for (; memory[at]; ++at) {
        if (memory[at] != '%') {
            out += static_cast<char>(memory[at]);
            continue;
        }
        std::string spec = "%";
        int longs = 0;
        for (++at; strchr("-+ #0123456789.*lhzI", memory[at]) && memory[at]; ++at) {
            if (memory[at] == 'l') ++longs;
            else if (memory[at] == '*') spec += text("%d", static_cast<int>(next()));
            else if (memory[at] != 'h' && memory[at] != 'z') spec += static_cast<char>(memory[at]);
        }
        const char kind = static_cast<char>(memory[at]);
        const auto add = [&](const char* length, auto v) {
            const std::string whole = spec + length + kind;
            char piece[1024];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat-nonliteral"
            snprintf(piece, sizeof piece, whole.c_str(), v);
#pragma clang diagnostic pop
            out += piece;
        };
        if (strchr("diuxXo", kind)) {
            if (longs >= 2) {
                const u64 low = next();
                add("ll", static_cast<unsigned long long>(low | u64{next()} << 32));
            } else {
                add("", next());
            }
        } else if (kind == 'c') {
            add("", static_cast<int>(next()));
        } else if (kind == 'p') {
            out += text("%08x", next());
        } else if (kind == 's') {
            const u32 s = next();
            add("", s ? reinterpret_cast<const char*>(memory + s) : "");
        } else if (strchr("fgeE", kind)) {
            const double v = load<double>(args);
            args += 8;
            add("", v);
        } else {
            out += kind;
        }
    }
    return out;
}

// --- threads ----------------------------------------------------------------------------------------------------------------

Thread& Machine::new_thread(u32 stack_bytes, u32 tls_bytes) {
    threads.push_back(std::make_unique<Thread>());
    Thread& t = *threads.back();
    t.cpu.memory = memory;
    t.cpu.io = io_;
    t.cpu.divide_error = [this, &t](const std::string& what) { raise(t, what); };
    stack_bytes = (stack_bytes + kPage - 1) & ~(kPage - 1);
    next_system_ += 0x10000;  // a hole below each stack, as big as the pages of the computer this runs on
    t.stack_low = next_system_;
    t.stack_high = t.stack_low + stack_bytes;
    t.object = (t.stack_high + 0xFFFF) & ~0xFFFFu;
    // Addresses aren't used again. Behind these lies the console's memory: a stack there would wipe whatever the program has in it.
    if (t.object + 0x2000 > kCombinedView) throw std::runtime_error("the made-up console has had too many threads");
    commit(t.stack_low, stack_bytes);
    memset(memory + t.stack_low, dirt, stack_bytes);
    commit(t.object, 0x2000);
    next_system_ = t.object + 0x10000;
    free_pages -= stack_bytes / kPage + 1;
    const u32 top = (t.stack_high - tls_bytes) & ~15u, pcr = t.object + 0x1000;
    store<u8>(t.object, 6);
    store<u32>(t.object + 0x1C, top);
    store<u32>(t.object + 0x20, t.stack_low);
    store<u32>(t.object + 0x28, top);  // TlsData
    store<u32>(t.object + 0x12C, static_cast<u32>(threads.size()));
    store<u32>(pcr, 0xFFFFFFFF);
    store<u32>(pcr + 4, top);
    store<u32>(pcr + 8, t.stack_low);
    store<u32>(pcr + 0x18, pcr);
    store<u32>(pcr + 0x1C, pcr);
    store<u32>(pcr + 0x20, pcr + 0x28);
    store<u32>(pcr + 0x28, t.object);
    t.cpu.fs = pcr;
    t.cpu.r[ESP] = top - 16;
    ready(t);
    return t;
}

Thread& Machine::start(const std::string& name, std::function<u32(Script&)> body, int priority) {
    Thread& t = new_thread(64 * 1024, 256);
    t.name = name;
    t.base = t.priority = priority;
    t.cpu.push(exports_.at(258));  // where it returns to
    t.cpu.ip = function(std::move(body));
    return t;
}

void Machine::ready(Thread& t) {
    t.state = Thread::kReady;
    t.interrupted = false;
    t.turn = ++number_;
    if (!current || t.priority > current->priority) reschedule();
}

void Machine::set_priority(Thread& t, int priority) {
    t.priority = priority;
    reschedule();
}

void Machine::after(u64 ns, std::function<void()> f) { events_.insert({now + ns, ++number_, std::move(f)}); }

bool Machine::take_signal(u32 object) {
    const u8 type = load<u8>(object) & 7;
    if (load<s32>(object + 4) <= 0) return false;
    if (type == 1) store<s32>(object + 4, 0);
    if (type == 5) store<s32>(object + 4, load<s32>(object + 4) - 1);
    return true;
}

u32 Machine::wait(Thread& t, u32 object, s64 timeout, bool timed, bool by_handle) {
    if (t.irql >= 2 || !t.cpu.interrupts) throw Fault("a wait with interrupts off");
    if (object && take_signal(object)) return 0;
    if (object && timed && !timeout) return 0x102;
    t.state = Thread::kWaiting;
    t.waits_for = object;
    t.handle_wait = by_handle;
    const u64 mine = t.wait_number = ++number_;
    if (timed) {
        u64 ns = timeout < 0 ? static_cast<u64>(-timeout) * 100 : 0;
        if (ticks) ns = (now / kTick * kTick + ns + kTick - 1) / kTick * kTick - now;  // counted from the last tick
        after(ns, [this, &t, mine] {
            if (t.state != Thread::kWaiting || t.wait_number != mine) return;
            t.cpu.r[EAX] = t.waits_for ? 0x102 : 0;
            ready(t);
        });
    }
    reschedule();
    return 0;
}

void Machine::signal(u32 object) {
    store<s32>(object + 4, 1);
    for (;;) {
        Thread* next = nullptr;
        for (auto& t : threads) {
            if (t->state == Thread::kWaiting && t->waits_for == object && (!next || t->wait_number < next->wait_number)) next = t.get();
        }
        if (!next || !take_signal(object)) return;
        next->cpu.r[EAX] = 0;
        ready(*next);
    }
}

void Machine::finish(Thread& t) {
    t.state = Thread::kDone;
    free_pages += (t.stack_high - t.stack_low) / kPage + 1;
    signal(t.object);
    reschedule();
}

u32 Machine::stack_used(const Thread& t) const {
    u32 at = t.stack_low + 64;  // include/gxb/crash.h: the program marks the lowest 64 bytes
    const u32 fill = load<u32>(at);  // ours, or what src/sdk/os/sched.cpp puts there
    while (at < t.stack_high && load<u32>(at) == fill) at += 4;
    return t.stack_high - at;
}

void Machine::show_threads() {
    for (auto& one : threads) {
        Thread& t = *one;
        if (t.state == Thread::kDone) continue;
        store<u8>(t.object + 0x2C, &t == current ? 2 : t.state == Thread::kReady ? 1 : 5);  // running, ready, waiting
        store<u8>(t.object + 0x32, static_cast<u8>(t.priority));
        if (&t == current) continue;
        u32 stack = t.cpu.r[ESP] - 12;
        if (t.interrupted) store<u32>(stack, t.cpu.ip), store<u32>(stack + 4, 8), store<u32>(stack + 8, t.cpu.interrupts ? 0x202 : 2);
        for (int i = 0; i < 12; ++i) store<u32>(stack -= 4, 0);  // the registers that the kernel puts there
        store<u32>(t.object + 0x24, stack);
    }
}

void Machine::run(const std::function<bool()>& done, u64 limit_ns) {
    const u64 limit = now + limit_ns;
    // Not in the loop, because of the jump out of the signal handler.
    static Thread* t;
    static u64 slice, next_tick;
    t = nullptr;
    try {
        for (;;) {
            if (done()) return;
            if (now > limit) throw Fault("it takes too long");
            while (!events_.empty() && events_.begin()->at <= now) {
                const auto f = events_.extract(events_.begin()).value().f;
                f();
            }
            // A thread that may not be interrupted keeps the CPU.
            if (!t || t->state != Thread::kReady || t->suspended || (t->irql < 2 && t->cpu.interrupts)) {
                t = nullptr;
                for (auto& one : threads) {
                    if (one->state != Thread::kReady || one->suspended) continue;
                    if (!t || one->priority > t->priority || (one->priority == t->priority && one->turn < t->turn)) t = one.get();
                }
            }
            if (ticks && current != t) current = t, show_threads();
            current = t;
            if (!t) {
                if (events_.empty()) throw Fault("every thread waits, and nothing will wake them");
                now = events_.begin()->at;
                continue;
            }
            switch_ = false;
            slice = now + kQuantum;
            next_tick = (now / kTick + 1) * kTick;
            if (sigsetjmp(bad_access, 0)) {
                running = 0;
                throw Fault(text("no memory at %08x, used from %s", bad_address, name_of(t->cpu.ip).c_str()));
            }
            running = 1;
            while (!switch_ && t->state == Thread::kReady) {
                u64 stop = std::min(slice, limit);
                if (!events_.empty()) stop = std::min(stop, events_.begin()->at);
                if (ticks) stop = std::min(stop, next_tick);
                if (now >= stop) break;
                if (memory[t->cpu.ip] == 0xF1) {
                    const auto found = traps_.find(t->cpu.ip);
                    if (found == traps_.end()) throw Fault("a stray trap");
                    running = 0;
                    const u32 ip = t->cpu.ip;
                    const u8 original = found->second.original;
                    const bool go_on = found->second.f(*t);
                    running = 1;
                    if (go_on) {
                        memory[ip] = original;
                        t->cpu.step();
                        memory[ip] = 0xF1;
                    }
                    now += instruction_ns;
                    continue;
                }
                if (interrupted_stack) {
                    const u32 top = t->cpu.r[ESP] & ~3u;
                    for (u32 at = std::max(t->stack_low + 0x100, top - 0x800); at < top; at += 4) store<u32>(at, interrupted_stack);
                }
                for (int i = 0; i < 64 && memory[t->cpu.ip] != 0xF1; ++i) {
                    t->cpu.step();
                    now += instruction_ns;
                }
            }
            running = 0;
            t->interrupted = t->state == Thread::kReady;
            if (ticks && now >= next_tick) store<u32>(t->object + 0x18, load<u32>(t->object + 0x18) + static_cast<u32>((now - next_tick) / kTick + 1));
            if (now >= slice) t->turn = ++number_;
        }
    } catch (const Fault& fault) {
        running = 0;
        throw Stopped(std::string(fault.what()) + "\n" + all_threads());
    }
}

// --- kernel -----------------------------------------------------------------------------------------------------------------

void Machine::set_io(Io* io) {
    io_ = io;
    for (auto& t : threads) t->cpu.io = io;
}

void Machine::import(int ordinal, int args, std::function<u32(Thread&)> f, bool fast) {
    if (!exports_.count(ordinal)) exports_[ordinal] = next_trap_++;
    const u32 at = exports_[ordinal];
    trap(at, [args, f, fast](Thread& t) {
        Cpu& cpu = t.cpu;
        const u32 back = cpu.load<u32>(cpu.r[ESP]);
        const u32 sp = cpu.r[ESP];
        const u32 v = f(t);
        cpu.r[EAX] = v;
        cpu.r[ESP] = sp + 4 + 4 * static_cast<u32>(fast ? std::max(0, args - 2) : args);
        cpu.ip = back;
        cpu.returned();
        return false;
    });
}

void Machine::data(int ordinal, u32 bytes, std::function<void(u32)> fill) {
    const u32 at = 0xFE080000 + static_cast<u32>(ordinal) * 64;
    if (bytes > 64) throw std::logic_error("data");
    fill(at);
    exports_[ordinal] = at;
}

u32 Machine::take_virtual(u32 bytes) {
    bytes = (bytes + kPage - 1) & ~(kPage - 1);
    const u32 at = next_virtual_;
    next_virtual_ = (next_virtual_ + bytes + 0x1FFFF) & ~0xFFFFu;
    commit(at, bytes);
    free_pages -= bytes / kPage;
    return at;
}

u32 Machine::take_contiguous(u32 bytes, u32 low, u32 high, u32 align) {
    if (low < kRam) high = std::min(high, kRam - 1);
    const u32 n = (bytes + kPage - 1) / kPage, step = std::max(align / kPage, 1u);
    if (!n || n > pages_.size()) return 0;
    for (s64 first = (std::min(pages_.size(), size_t{high / kPage + 1}) - n) / step * step; first * kPage >= low && first >= 0; first -= step) {
        if (std::any_of(pages_.begin() + first, pages_.begin() + first + n, [](bool used) { return used; })) continue;
        std::fill_n(pages_.begin() + first, n, true);
        const u32 at = kCachedView + static_cast<u32>(first) * kPage;
        blocks_[at] = n;
        free_pages -= n;
        return at;
    }
    if (ram > kRam && high == kRam - 1) return take_contiguous(bytes, kRam, ram - 1, align);
    return 0;
}

bool Machine::map_file(const std::string& path, const std::string& name) {
    const int file = ::open(path.c_str(), O_RDONLY);
    if (file < 0) return false;
    const off_t size = lseek(file, 0, SEEK_END);
    void* const at = size > 0 && size < 0xFFFFFFFF ? mmap(nullptr, static_cast<size_t>(size), PROT_READ, MAP_PRIVATE, file, 0) : MAP_FAILED;
    close(file);
    if (at == MAP_FAILED) return false;
    mapped_[name] = {static_cast<const u8*>(at), static_cast<u32>(size)};
    return true;
}

Machine::View Machine::view(const std::string& name) const {
    const auto found = mapped_.find(name);
    if (found != mapped_.end()) return found->second;
    const std::vector<u8>& file = files.at(name);
    return {file.data(), static_cast<u32>(file.size())};
}

u32 Machine::read_file(Thread& t) {
    // handle, event, function, its argument, status block, buffer, bytes, offset
    Handle& handle = handles_.at(arg(t, 0));
    const u32 status = arg(t, 4), to = arg(t, 5), bytes = arg(t, 6), offset = arg(t, 7) ? load<u32>(arg(t, 7)) : handle.place;
    const u32 size = view(handle.path).size, got = offset < size ? std::min(bytes, size - offset) : 0;
    handle.place = offset + got;
    ++disk_reads;
    disk_bytes += got;
    const u64 place = std::hash<std::string>()(handle.path) + offset;
    u64 begin = std::max(now, disk_free_);
    if (place != disk_next_) begin += seek_ns;
    disk_next_ = place + got;
    disk_free_ = begin + got * 1'000'000'000ull / bytes_per_second;
    const bool good = !disk_good || disk_good(offset, bytes);
    t.state = Thread::kWaiting;
    t.waits_for = 0;
    t.wait_number = ++number_;
    after(disk_free_ - now, [this, &t, path = handle.path, status, to, offset, got, good] {
        if (good && got) memcpy(memory + to, view(path).data + offset, got);
        if (good) cache.replaced(to, got);
        if (good && disk_gave) disk_gave(to, got);
        store<u32>(status, good ? 0 : 0xC0000185);
        store<u32>(status + 4, good ? got : 0);
        t.cpu.r[EAX] = good ? 0 : 0xC0000185;
        ready(t);
    });
    reschedule();
    return 0;
}

void Machine::kernel() {
    using T = Thread&;
    const auto wait_time = [this](u32 at) { return at ? load<s64>(at) : 0; };
    // fastcall
    import(51, 3, [this](T t) {
        const u32 at = t.cpu.r[ECX], v = load<u32>(at);
        if (v == arg(t, 0)) store<u32>(at, t.cpu.r[EDX]);
        return v;
    }, true);
    import(52, 1, [this](T t) { store<u32>(t.cpu.r[ECX], load<u32>(t.cpu.r[ECX]) - 1); return load<u32>(t.cpu.r[ECX]); }, true);
    import(53, 1, [this](T t) { store<u32>(t.cpu.r[ECX], load<u32>(t.cpu.r[ECX]) + 1); return load<u32>(t.cpu.r[ECX]); }, true);
    import(54, 2, [this](T t) {
        const u32 v = load<u32>(t.cpu.r[ECX]);
        store<u32>(t.cpu.r[ECX], t.cpu.r[EDX]);
        return v;
    }, true);
    import(161, 1, [this](T t) { t.irql = static_cast<int>(t.cpu.r[ECX] & 0xFF); reschedule(); return 0; }, true);
    import(160, 1, [](T t) { const u32 old = static_cast<u32>(t.irql); t.irql = static_cast<int>(t.cpu.r[ECX] & 0xFF); return old; }, true);
    import(250, 1, [](T) { return 0; }, true);
    import(129, 0, [](T t) { const u32 old = static_cast<u32>(t.irql); t.irql = 2; return old; });
    import(103, 0, [](T t) { return static_cast<u32>(t.irql); });
    import(104, 0, [](T t) { return t.object; });
    // waits
    import(108, 3, [this](T t) {
        const u32 at = arg(t, 0);
        store<u32>(at, arg(t, 1));
        store<u32>(at + 4, arg(t, 2) & 0xFF);
        store<u32>(at + 8, at + 8);
        store<u32>(at + 12, at + 8);
        return 0;
    });
    import(145, 3, [this](T t) { const u32 old = load<u32>(arg(t, 0) + 4); signal(arg(t, 0)); return old; });
    import(189, 4, [this](T t) {  // NtCreateEvent
        const u32 at = take_virtual(kPage);
        store<u32>(at, arg(t, 2)), store<u32>(at + 4, arg(t, 3) & 0xFF);
        store<u32>(at + 8, at + 8), store<u32>(at + 12, at + 8);
        store<u32>(arg(t, 0), next_handle_);
        handles_[next_handle_] = {Handle::kOther, at, "", false};
        next_handle_ += 4;
        return 0;
    });
    import(225, 2, [this](T t) {  // NtSetEvent
        const u32 at = handles_.at(arg(t, 0)).object, old = load<u32>(at + 4);
        signal(at);
        if (arg(t, 1)) store<u32>(arg(t, 1), old);
        return 0;
    });
    import(159, 5, [this, wait_time](T t) { return wait(t, arg(t, 0), wait_time(arg(t, 4)), arg(t, 4) != 0); });
    import(233, 3, [this, wait_time](T t) { return wait(t, handles_.at(arg(t, 0)).object, wait_time(arg(t, 2)), arg(t, 2) != 0, true); });
    import(234, 4, [this, wait_time](T t) { return wait(t, handles_.at(arg(t, 0)).object, wait_time(arg(t, 3)), arg(t, 3) != 0, true); });
    import(99, 3, [this, wait_time](T t) { return wait(t, 0, wait_time(arg(t, 2)), true); });
    import(238, 0, [this](T t) { t.turn = ++number_; reschedule(); return 0; });
    // time
    import(126, 0, [this](T t) {
        const u64 v = now * 27 / 8000;  // 3.375 MHz
        t.cpu.r[EDX] = static_cast<u32>(v >> 32);
        return static_cast<u32>(v);
    });
    import(127, 0, [](T t) { t.cpu.r[EDX] = 0; return 3375000u; });
    import(128, 1, [this](T t) { store<u64>(arg(t, 0), 134000000000000000ull + now / 100); return 0; });
    import(125, 0, [this](T t) { t.cpu.r[EDX] = static_cast<u32>(now / 100 >> 32); return static_cast<u32>(now / 100); });
    import(151, 1, [this](T t) { now += u64{arg(t, 0)} * 1000; return 0; });
    import(305, 2, [](T) { return 0; });
    import(304, 2, [](T) { return 0; });
    data(156, 4, [this](u32 at) { store<u32>(at, 0); });
    // threads
    import(255, 10, [this](T t) {
        const u32 stack = std::max(arg(t, 2), 0x1000u);
        const u32 a[] = {arg(t, 0), arg(t, 3), arg(t, 4), arg(t, 5), arg(t, 6), arg(t, 7), arg(t, 9)};
        Thread& made = new_thread(stack, a[1]);
        made.name = "started from " + name_of(load<u32>(t.cpu.r[ESP]));
        made.cpu.push(a[4]);
        made.cpu.push(a[3]);
        made.cpu.push(exports_.at(258));
        made.cpu.ip = a[6];
        made.suspended = a[5] & 0xFF ? 1 : 0;
        store<u32>(a[0], next_handle_);
        if (a[2]) store<u32>(a[2], static_cast<u32>(threads.size()));
        handles_[next_handle_] = {Handle::kThread, made.object, "", false};
        next_handle_ += 4;
        return 0;
    });
    import(258, 1, [this](T t) { finish(t); return 0; });
    const auto thread_at = [this](u32 object) -> Thread& {
        for (auto& t : threads) {
            if (t->object == object) return *t;
        }
        throw Fault(text("%08x isn't a thread", object));
    };
    import(143, 2, [this, thread_at](T t) {
        Thread& one = thread_at(arg(t, 0));
        const int old = one.base - 8;
        one.base = std::clamp(8 + static_cast<int>(arg(t, 1)), 1, 15);
        set_priority(one, one.base);
        return static_cast<u32>(old);
    });
    import(144, 2, [](T) { return 0; });
    import(246, 3, [this](T t) { store<u32>(arg(t, 2), handles_.at(arg(t, 0)).object); return 0; });
    import(142, 1, [](T) { return 0; });
    import(139, 1, [](T) { return 0; });
    import(107, 3, [](T) { return 0; });
    import(113, 2, [](T) { return 0; });
    import(149, 4, [](T) { return 0; });
    import(150, 5, [](T) { return 0; });
    import(97, 1, [](T) { return 0; });
    // locks: the kernel's own layout, an event with a count, the depth and the owner after it
    import(291, 1, [this](T t) {
        const u32 at = arg(t, 0);
        memset(memory + at, 0, 28);
        store<u32>(at, 1);
        store<s32>(at + 16, -1);
        return 0;
    });
    import(277, 1, [this](T t) {
        const u32 at = arg(t, 0);
        const s32 count = load<s32>(at + 16) + 1;
        store<s32>(at + 16, count);
        if (count == 0 || load<u32>(at + 24) == t.object) {
            store<u32>(at + 20, load<u32>(at + 20) + 1);
            store<u32>(at + 24, t.object);
            return 0u;
        }
        // Whoever leaves hands it over before it sets the event.
        return wait(t, at, 0, false);
    });
    import(294, 1, [this](T t) {
        const u32 at = arg(t, 0);
        if (load<u32>(at + 24) != t.object) throw Fault("a lock is given back by another thread");
        const u32 depth = load<u32>(at + 20) - 1;
        store<u32>(at + 20, depth);
        const s32 count = load<s32>(at + 16) - 1;
        store<s32>(at + 16, count);
        if (depth) return 0;
        store<u32>(at + 24, 0);
        if (count >= 0) {
            Thread* next = nullptr;
            for (auto& one : threads) {
                if (one->state == Thread::kWaiting && one->waits_for == at && (!next || one->wait_number < next->wait_number)) next = one.get();
            }
            if (!next) throw Fault("a lock counts a thread that isn't there");
            store<u32>(at + 24, next->object);
            store<u32>(at + 20, 1);
            next->cpu.r[EAX] = 0;
            ready(*next);
        }
        return 0;
    });
    // memory
    import(166, 5, [this](T t) {
        const u32 at = take_contiguous(arg(t, 0), arg(t, 1), arg(t, 2), arg(t, 3));
        // PAGE_NOCACHE or PAGE_WRITECOMBINE
        if (at) std::fill_n(cache.combined.begin() + (at - kCachedView) / kPage, blocks_[at], (arg(t, 4) & 0x600) != 0);
        return at;
    });
    import(165, 1, [this](T t) { return take_contiguous(arg(t, 0), 0, kRam - 1, 0); });
    import(171, 1, [this](T t) {
        const auto found = blocks_.find(arg(t, 0));
        if (found == blocks_.end()) throw Fault("freeing memory that isn't");
        std::fill_n(pages_.begin() + (found->first - kCachedView) / kPage, found->second, false);
        free_pages += found->second;
        blocks_.erase(found);
        return 0;
    });
    import(167, 2, [this](T t) { return take_virtual(arg(t, 0)); });
    import(172, 2, [this](T t) { free_pages += arg(t, 1) / kPage; return 0; });
    import(173, 1, [](T t) { return arg(t, 0) & 0x0FFFFFFF; });
    import(174, 1, [](T t) { return arg(t, 0) >= 0x10000; });
    import(182, 3, [](T) { return 0; });
    import(179, 1, [](T) { return 4u; });
    import(180, 1, [this](T t) {  // the bytes from here to the end of its block
        const u32 at = arg(t, 0);
        const auto next = blocks_.upper_bound(at);
        if (next == blocks_.begin()) return 0u;
        const auto& [first, pages] = *std::prev(next);
        return at < first + pages * kPage ? first + pages * kPage - (at & ~(kPage - 1)) : 0;
    });
    import(181, 1, [this](T t) {
        const u32 at = arg(t, 0);
        memset(memory + at + 4, 0, 32);
        store<u32>(at + 4, kRam / kPage);
        store<u32>(at + 8, free_pages - std::min(free_pages, (ram - kRam) / kPage));
        return 0;
    });
    import(184, 5, [this](T t) {
        const u32 where = arg(t, 0), size = arg(t, 2);
        if (!load<u32>(where)) {
            store<u32>(size, (load<u32>(size) + kPage - 1) & ~(kPage - 1));
            store<u32>(where, take_virtual(load<u32>(size)));
        }
        return 0;
    });
    import(199, 3, [](T) { return 0; });
    import(217, 2, [this](T t) { memset(memory + arg(t, 1), 0, 28); return 0; });
    // files
    const auto open = [this](T t, u32 how, u32 options) -> u32 {
        const u32 name = load<u32>(arg(t, 2) + 4);
        std::string path(reinterpret_cast<const char*>(memory + load<u32>(name + 4)), load<u16>(name));
        const size_t drive = path.find(":\\");
        path = drive == std::string::npos ? "?" + path : path[drive - 1] == 'D' ? path.substr(drive + 2) : path.substr(drive - 1);
        store<u32>(arg(t, 3), 0);
        // Only E: can be written to. how: 0 supersede, 1 open, 2 create, 3 open or create, 4 overwrite, 5 overwrite or create
        const bool may_create = path[0] == 'E' && path[1] == ':' && how != 1 && how != 4, folder = options & 1;
        const bool there = files.count(path) || mapped_.count(path) || folders_.count(path);
        if (there && how == 2) return 0xC0000035;
        if (!there && !may_create) return 0xC0000034;
        if (folder) folders_.insert(path);
        else if (!there || how == 0 || how >= 4) files[path].clear();
        store<u32>(arg(t, 0), next_handle_);
        handles_[next_handle_] = {Handle::kFile, 0, path, false};
        next_handle_ += 4;
        return 0;
    };
    import(190, 9, [open](T t) { return open(t, arg(t, 7), arg(t, 8)); });
    import(202, 6, [open](T t) { return open(t, 1, arg(t, 5)); });
    import(219, 8, [this](T t) { return read_file(t); });
    import(236, 8, [this](T t) {  // at once: nothing here is about how long a write takes
        Handle& handle = handles_.at(arg(t, 0));
        const u32 from = arg(t, 5), bytes = arg(t, 6), offset = arg(t, 7) ? load<u32>(arg(t, 7)) : handle.place;
        store<u32>(arg(t, 4), 0);
        store<u32>(arg(t, 4) + 4, bytes);
        std::vector<u8>& file = files.at(handle.path);
        if (file.size() < offset + bytes) file.resize(offset + bytes);
        memcpy(file.data() + offset, memory + from, bytes);
        handle.place = offset + bytes;
        return 0;
    });
    import(187, 1, [this](T t) { handles_.erase(arg(t, 0)); return 0; });
    import(198, 2, [](T) { return 0; });
    import(226, 5, [this](T t) {
        Handle& handle = handles_.at(arg(t, 0));
        if (arg(t, 4) == 14) handle.place = load<u32>(arg(t, 2));                   // where the file goes on
        if (arg(t, 4) == 20) files.at(handle.path).resize(load<u32>(arg(t, 2)));    // its end
        return 0;
    });
    import(218, 5, [](T) { return 0xC0000001; });
    import(211, 5, [this](T t) {
        const File one = {handles_.at(arg(t, 0)).path, {}};
        const u32 out = arg(t, 2), size = view(one.path).size;
        memset(memory + out, 0, arg(t, 3));
        if (arg(t, 4) == 14) return store<u32>(out, handles_.at(arg(t, 0)).place), 0;
        if (arg(t, 4) == 5) return store<u32>(out, size), store<u32>(out + 8, size), 0;
        if (arg(t, 4) != 34) throw Fault("facts about a file that the test doesn't have");
        store<u32>(out + 16, 0x12345678);  // last written
        store<u32>(out + 32, size);
        store<u32>(out + 40, size);
        return 0;
    });
    import(67, 2, [](T) { return 0; });
    import(301, 1, [](T t) { return arg(t, 0) == 0xC0000034 ? 2u : arg(t, 0) == 0xC0000035 ? 183u : 5u; });
    import(289, 2, [this](T t) {
        const u32 s = arg(t, 1), n = s ? static_cast<u32>(strlen(string(s).c_str())) : 0;
        store<u16>(arg(t, 0), static_cast<u16>(n));
        store<u16>(arg(t, 0) + 2, static_cast<u16>(n + (s != 0)));
        store<u32>(arg(t, 0) + 4, s);
        return 0;
    });
    import(24, 5, [this](T t) {
        if (arg(t, 2)) memset(memory + arg(t, 2), 0, arg(t, 3));
        const auto found = settings.find(arg(t, 0));
        if (found != settings.end() && arg(t, 3) >= 4) store<u32>(arg(t, 2), found->second);
        if (arg(t, 4)) store<u32>(arg(t, 4), arg(t, 3));
        return 0;
    });
    import(47, 2, [](T) { return 0; });
    import(46, 6, [this](T t) { store<u32>(arg(t, 3), 0); return 0; });
    import(327, 1, [](T) { return 0; });
    import(328, 1, [](T) { return 0; });
    import(8, 0, [this](T t) { say("kernel: " + format(arg(t, 0), t.cpu.r[ESP] + 8)); return 0; });
    import(49, 1, [](T) -> u32 { throw Fault("the program went back to the dashboard"); });
    for (int type : {16, 22, 30, 31, 64, 70, 71, 240, 249, 259}) data(type, 4, [this](u32 at) { store<u32>(at, 0); });
    data(40, 4, [this](u32 at) { store<u32>(at, 3); });
    data(356, 4, [this](u32 at) { store<u32>(at, 1); });  // the plain AV cable
    data(164, 4, [this](u32 at) { store<u32>(at, 0); });
    data(322, 8, [this](u32 at) { store<u32>(at, 0x202); store<u32>(at + 4, 0xA1D3); });
    data(324, 8, [this](u32 at) { store<u16>(at, 1); store<u16>(at + 4, 5838); });
    data(326, 64, [this](u32 at) {  // XeImageFileName
        const std::string name = "\\Device\\Harddisk0\\Partition1\\default.xbe";
        store<u16>(at, static_cast<u16>(name.size())), store<u16>(at + 2, static_cast<u16>(name.size() + 1)), store<u32>(at + 4, at + 8);
        memcpy(memory + at + 8, name.c_str(), name.size() + 1);
    });
}

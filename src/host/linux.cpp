// Linux calls for the host build, compiled with Linux's own data layout. See linux.h.
#include "host/linux.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

extern "C" {

uint64_t linux_time_ns() {
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000000000u + static_cast<uint64_t>(now.tv_nsec);
}

void linux_local_date(int out[5]) {
    time_t now = time(nullptr);
    tm local = {};
    localtime_r(&now, &local);
    out[0] = local.tm_year + 1900;
    out[1] = local.tm_mon + 1;
    out[2] = local.tm_mday;
    out[3] = local.tm_hour;
    out[4] = local.tm_min;
}

int linux_open(const char* path, int write) {
    return open(path, write ? O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC : O_RDONLY | O_CLOEXEC, 0644);
}

int64_t linux_size(int file) {
    struct stat info;
    return fstat(file, &info) == 0 && S_ISREG(info.st_mode) ? static_cast<int64_t>(info.st_size) : -1;
}

int32_t linux_read(int file, void* to, uint32_t at, uint32_t bytes) {
    uint32_t done = 0;
    while (done < bytes) {
        ssize_t got = pread(file, static_cast<char*>(to) + done, bytes - done, static_cast<off_t>(at) + done);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) return -1;
        if (got == 0) break;
        done += static_cast<uint32_t>(got);
    }
    return static_cast<int32_t>(done);
}

int linux_write(int file, const void* from, uint32_t bytes) {
    uint32_t done = 0;
    while (done < bytes) {
        ssize_t put = write(file, static_cast<const char*>(from) + done, bytes - done);
        if (put < 0 && errno == EINTR) continue;
        if (put <= 0) return -1;
        done += static_cast<uint32_t>(put);
    }
    return 0;
}

void linux_close(int file) { close(file); }
int linux_exists(const char* path) { return access(path, F_OK) == 0; }
int linux_remove(const char* path) { return unlink(path); }

uint64_t linux_written(int file) {
    struct stat info;
    if (fstat(file, &info) != 0) return 0;
    return static_cast<uint64_t>(info.st_mtim.tv_sec) * 1000000000u + static_cast<uint64_t>(info.st_mtim.tv_nsec);
}

uint32_t linux_room_kb(const char* folder) {
    struct statvfs info;
    if (statvfs(folder, &info) != 0) return 0xFFFFFFFFu;
    uint64_t kb = static_cast<uint64_t>(info.f_bavail) * info.f_frsize / 1024;
    return kb < 0xFFFFFFFEu ? static_cast<uint32_t>(kb) : 0xFFFFFFFEu;
}

int linux_make_folder(const char* path) { return mkdir(path, 0755) == 0 || errno == EEXIST ? 0 : -1; }
int linux_rename(const char* from, const char* to) { return rename(from, to); }

int linux_find(const char* folder, const char* name, char* out, uint32_t out_size) {
    DIR* list = opendir(folder);
    if (!list) return -1;
    int found = -1;
    while (dirent* entry = readdir(list)) {
        if (strcasecmp(entry->d_name, name) != 0 || strlen(entry->d_name) >= out_size) continue;
        strcpy(out, entry->d_name);
        found = 0;
        break;
    }
    closedir(list);
    return found;
}

[[noreturn]] void linux_exit(int code) { _exit(code); }

// --- threads ---------------------------------------------------------------------------------------

static pthread_mutex_t the_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t the_thread;
static void (*thread_run)();

void linux_lock() { pthread_mutex_lock(&the_lock); }
void linux_unlock() { pthread_mutex_unlock(&the_lock); }

static void* thread_entry(void*) {
    thread_run();
    return nullptr;
}

int linux_thread_start(void (*run)(), uint32_t stack) {
    thread_run = run;
    pthread_attr_t settings;
    pthread_attr_init(&settings);
    pthread_attr_setstacksize(&settings, stack);
    int error = pthread_create(&the_thread, &settings, thread_entry, nullptr);
    pthread_attr_destroy(&settings);
    return error;
}

void linux_thread_join() { pthread_join(the_thread, nullptr); }

void linux_flag_set(int* flag) {
    __atomic_store_n(flag, 1, __ATOMIC_SEQ_CST);
    syscall(SYS_futex, flag, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
}

void linux_flag_wait(int* flag) {
    while (!__atomic_exchange_n(flag, 0, __ATOMIC_SEQ_CST)) {
        syscall(SYS_futex, flag, FUTEX_WAIT_PRIVATE, 0, nullptr, nullptr, 0);
    }
}

void linux_sleep_ms(uint32_t ms) { usleep(ms * 1000); }

// --- stack -----------------------------------------------------------------------------------------

static const char* overflow_message;
static int overflow_code;
static char* overflow_page;
static uint32_t page_size;
static void (*stack_run)();

static void on_fault(int, siginfo_t* info, void*) {
    char* at = static_cast<char*>(info->si_addr);
    if (at >= overflow_page && at < overflow_page + page_size) {
        linux_write(STDOUT_FILENO, overflow_message, static_cast<uint32_t>(strlen(overflow_message)));
        _exit(overflow_code);
    }
    signal(SIGSEGV, SIG_DFL);  // any other crash: return and crash again, now for real
}

static void stack_entry() { stack_run(); }

void linux_run_on_stack(void (*run)(), uint32_t bytes, const char* message, int exit_code) {
    page_size = static_cast<uint32_t>(sysconf(_SC_PAGESIZE));
    void* block = mmap(nullptr, bytes + page_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (block == MAP_FAILED || mprotect(block, page_size, PROT_NONE) != 0) {
        perror("the main stack");
        _exit(1);
    }
    overflow_page = static_cast<char*>(block);
    overflow_message = message;
    overflow_code = exit_code;
    stack_run = run;

    static char signal_stack[16384];  // the handler can't run on the stack that has just run out
    stack_t other = {};
    other.ss_sp = signal_stack;
    other.ss_size = sizeof signal_stack;
    sigaltstack(&other, nullptr);
    struct sigaction action = {};
    action.sa_sigaction = on_fault;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &action, nullptr);

    static ucontext_t before, inside;
    getcontext(&inside);
    inside.uc_stack.ss_sp = overflow_page + page_size;
    inside.uc_stack.ss_size = bytes;
    inside.uc_link = &before;
    makecontext(&inside, stack_entry, 0);
    if (swapcontext(&before, &inside) != 0) {
        perror("the main stack");
        _exit(1);
    }
}

}

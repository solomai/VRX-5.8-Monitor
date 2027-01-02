// SPDX-License-Identifier: GPL-2.0-only
#include "log/crash.h"

#include <algorithm>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iterator>
#include <string>

#include "log/log.h"
#include "platform/threads.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#endif

namespace vrx::log {
namespace {

[[noreturn]] void ended() {
    std::string reason = "std::terminate";
    const char *brief = "crash: std::terminate";
    if (const std::exception_ptr thrown = std::current_exception()) {
        reason = "unknown exception", brief = "crash: exception";
        try {
            std::rethrow_exception(thrown);
        } catch (const std::exception &e) {
            reason = std::string("exception: ") + e.what();
        } catch (...) {
        }
    }
    const std::string text = "crash: " + reason + ", thread " + platform::thread_name();
    last_words(text.c_str(), brief);
    std::fprintf(stderr, "%s\n", text.c_str());
    std::abort();
}

#ifdef _WIN32
LPTOP_LEVEL_EXCEPTION_FILTER before = nullptr;

// From here to last_words() nothing asks for memory: it may be what is broken, or there may be none left
void add_thread(char *to, size_t size) {
    if (const char *const name = platform::known_name(); *name) std::snprintf(to, size, ", thread %s", name);
    else std::snprintf(to, size, ", thread %lu", GetCurrentThreadId());
}

// The library without its folder. GetModuleFileNameA would ask for memory to convert the name
void name_file(HMODULE module, char *to, size_t size) {
    wchar_t whole[MAX_PATH];
    const DWORD length = GetModuleFileNameW(module, whole, MAX_PATH);
    size_t n = 0;
    for (DWORD k = 0; k < length; k++) {
        if (whole[k] == L'\\') n = 0;
        else if (n + 1 < size) to[n++] = whole[k] < 128 ? static_cast<char>(whole[k]) : '?';
    }
    to[n] = 0;
}

LONG WINAPI failed(EXCEPTION_POINTERS *info) {
    const EXCEPTION_RECORD &r = *info->ExceptionRecord;
    // mingw throws C++ exceptions the same way. std::terminate follows, and it has the text
    if ((r.ExceptionCode & 0x20ffffff) != 0x20474343) {
        char text[400], brief[40], file[64] = "?";
        HMODULE module = nullptr;
        const auto at = reinterpret_cast<uintptr_t>(r.ExceptionAddress);
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char *>(r.ExceptionAddress), &module))
            name_file(module, file, sizeof file);
        int length = std::snprintf(text, sizeof text, "crash: code %08lx at %s+0x%llx", r.ExceptionCode, file,
                                   static_cast<unsigned long long>(at - reinterpret_cast<uintptr_t>(module)));
        if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2)
            length += std::snprintf(text + length, sizeof text - static_cast<size_t>(length), ", %s 0x%llx",
                                    r.ExceptionInformation[0] == 0 ? "reading" : r.ExceptionInformation[0] == 1 ? "writing" : "running", static_cast<unsigned long long>(r.ExceptionInformation[1]));
        add_thread(text + length, sizeof text - static_cast<size_t>(length));
        std::snprintf(brief, sizeof brief, "crash: code %08lx", r.ExceptionCode);
        last_words(text, brief);
    }
    return before ? before(info) : EXCEPTION_CONTINUE_SEARCH;
}

// abort() of a library: the filter above does not see it
void aborted(int) {
    char text[60] = "crash: abort";
    add_thread(text + std::strlen(text), sizeof text - std::strlen(text));
    last_words(text, "crash: abort");
}

void watch_faults() {
    before = SetUnhandledExceptionFilter(failed);
    std::signal(SIGABRT, aborted);
}
#else
constexpr struct {
    int number;
    const char *name;
} kSignals[] = {{SIGSEGV, "SIGSEGV"}, {SIGBUS, "SIGBUS"}, {SIGILL, "SIGILL"}, {SIGFPE, "SIGFPE"}, {SIGTRAP, "SIGTRAP"}, {SIGABRT, "SIGABRT"}, {SIGSYS, "SIGSYS"}};
struct sigaction before[std::size(kSignals)];

// Only what is allowed in a signal handler, so no snprintf
struct Text {
    char all[160] = "crash: ";
    size_t size = 7;
    Text &operator<<(const char *text) {
        while (*text && size + 1 < sizeof all) all[size++] = *text++;
        all[size] = 0;
        return *this;
    }
    Text &operator<<(uintptr_t number) {
        char digits[2 * sizeof number + 1] = "";
        size_t at = sizeof digits - 1;
        do digits[--at] = "0123456789abcdef"[number % 16];
        while (number /= 16);
        return *this << "0x" << digits + at;
    }
};

// Bad memory that was noticed only later (Android with memory tags, a memory module): the instruction will not fail again
bool late([[maybe_unused]] int number, [[maybe_unused]] int code) {
#ifdef SEGV_MTEAERR
    if (number == SIGSEGV && code == SEGV_MTEAERR) return true;
#endif
#ifdef BUS_MCEERR_AO
    if (number == SIGBUS && code == BUS_MCEERR_AO) return true;
#endif
    return false;
}

// To the handler that was there before, with all that the system said: Android puts it into its report
void send_again(int number, [[maybe_unused]] siginfo_t *info) {
#ifdef __linux__
    if (syscall(SYS_rt_tgsigqueueinfo, getpid(), syscall(SYS_gettid), number, info) == 0) return;
#endif
    raise(number);
}

// Apple silicon: macOS gives a fault and the same signal from raise() or kill() the same code. But a thread that is in a system
// call, as in raise() or while it waits, has not touched any memory of its own
bool in_call([[maybe_unused]] const void *context) {
#if defined(__APPLE__) && defined(__aarch64__)
    return static_cast<const ucontext_t *>(context)->uc_mcontext->__es.__esr >> 26 == 0x15;  // the class of the exception: SVC
#else
    return false;
#endif
}

void failed(int number, siginfo_t *info, void *context) {
    const size_t k = static_cast<size_t>(std::find_if(std::begin(kSignals), std::end(kSignals), [&](const auto &one) { return one.number == number; }) - std::begin(kSignals));
    // Sent by kill() or raise() and not by the instruction that failed. macOS numbers such codes from 0x10001
    const bool sent = info->si_code <= 0 || info->si_code > 0x10000 || in_call(context);
    Text text;
    text << kSignals[k].name;
    bool known = true;  // the 0 there would look like a null pointer
#ifdef SI_KERNEL  // x64 does not tell an address that cannot exist at all
    known = known && info->si_code != SI_KERNEL;
#endif
#ifdef SEGV_MTEAERR  // noticed later, and by then nobody knows where
    known = known && !(number == SIGSEGV && info->si_code == SEGV_MTEAERR);
#endif
    if (!sent && (number == SIGSEGV || number == SIGBUS)) {
        if (known) text << ", address " << reinterpret_cast<uintptr_t>(info->si_addr);
        else text << ", address unknown";
    }
    const Text brief = text;
    char thread[16] = "";
    pthread_getname_np(pthread_self(), thread, sizeof thread);
    text << ", thread " << thread;
    last_words(text.all, brief.all);
    // On return the same instruction fails again, and this time it is the system's turn: a dump, a report, the end. What was
    // sent will not repeat by itself, and neither will what was noticed late, a forbidden system call or, on x86, a breakpoint:
    // the program would go on
    sigaction(number, &before[k], nullptr);
    if (sent || late(number, info->si_code) || number == SIGTRAP || number == SIGSYS) send_again(number, info);
}

void watch_faults() {
    for (size_t k = 0; k < std::size(kSignals); k++) {
        struct sigaction ours{};
        ours.sa_sigaction = failed, ours.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigaction(kSignals[k].number, &ours, &before[k]);
    }
}
#endif

}  // namespace

void watch_crashes() {
    platform::prepare_for_crash();
    std::set_terminate(ended);
    static const bool once = [] { return watch_faults(), true; }();
    (void)once;
}

}  // namespace vrx::log

// SPDX-License-Identifier: GPL-2.0-only
#include "platform/threads.h"

#include <thread>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace vrx::platform {

#ifdef _WIN32

void set_priority(Priority priority) {
    SetThreadPriority(GetCurrentThread(), priority == Priority::Highest ? THREAD_PRIORITY_TIME_CRITICAL
                                          : priority == Priority::High  ? THREAD_PRIORITY_HIGHEST
                                          : priority == Priority::Low   ? THREAD_PRIORITY_BELOW_NORMAL
                                                                        : THREAD_PRIORITY_NORMAL);
}

void name_thread(const char *name, Priority priority) {
    wchar_t wide[16] = {};
    for (int i = 0; i < 15 && name[i]; i++) wide[i] = static_cast<wchar_t>(name[i]);
    SetThreadDescription(GetCurrentThread(), wide);
    if (priority != Priority::Normal) set_priority(priority);
}

std::string thread_name() {
    std::string name;
    wchar_t *wide = nullptr;
    if (SUCCEEDED(GetThreadDescription(GetCurrentThread(), &wide)) && wide) {
        for (const wchar_t *c = wide; *c; c++) name += *c < 128 ? static_cast<char>(*c) : '?';
        LocalFree(wide);
    }
    return name.empty() ? std::to_string(GetCurrentThreadId()) : name;
}

void sleep_until(Time when) {
    struct Timer {
        HANDLE handle = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        ~Timer() {
            if (handle) CloseHandle(handle);
        }
    };
    thread_local Timer timer;
    const auto left = when - Clock::now();
    if (left <= Clock::duration::zero()) return;
    LARGE_INTEGER due;  // negative: from now, in units of 100 ns
    due.QuadPart = -std::chrono::duration_cast<std::chrono::nanoseconds>(left).count() / 100;
    if (timer.handle && SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE))
        WaitForSingleObject(timer.handle, INFINITE);
    else
        std::this_thread::sleep_until(when);
}

#elif defined(__APPLE__)

// A class instead of a number: by it the system also chooses between the fast and the economical cores
void set_priority(Priority priority) {
    pthread_set_qos_class_self_np(priority == Priority::Highest ? QOS_CLASS_USER_INTERACTIVE
                                  : priority == Priority::High  ? QOS_CLASS_USER_INITIATED
                                  : priority == Priority::Low   ? QOS_CLASS_UTILITY
                                                                : QOS_CLASS_DEFAULT, 0);
}

void name_thread(const char *name, Priority priority) {
    pthread_setname_np(name);
    if (priority != Priority::Normal) set_priority(priority);
}

#else

namespace {

#ifndef __ANDROID__
// A regular Linux user may not raise the priority by themselves. On a desktop system the rtkit service does it,
// sound asks it the same way. libsystemd is loaded at run time: where it or the service is missing, the priority stays normal.
void ask_rtkit(uint64_t thread, int32_t nice) {
    struct Bus;
    static void *const library = dlopen("libsystemd.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!library) return;
    static const auto open = reinterpret_cast<int (*)(Bus **)>(dlsym(library, "sd_bus_open_system"));
    static const auto limit = reinterpret_cast<int (*)(Bus *, uint64_t)>(dlsym(library, "sd_bus_set_method_call_timeout"));
    static const auto call = reinterpret_cast<int (*)(Bus *, const char *, const char *, const char *, const char *, void *,
                                                      void **, const char *, ...)>(dlsym(library, "sd_bus_call_method"));
    static const auto close = reinterpret_cast<Bus *(*)(Bus *)>(dlsym(library, "sd_bus_flush_close_unref"));
    if (!open || !limit || !call || !close) return;
    Bus *bus = nullptr;
    if (open(&bus) < 0) return;
    limit(bus, 300'000);  // µs
    call(bus, "org.freedesktop.RealtimeKit1", "/org/freedesktop/RealtimeKit1", "org.freedesktop.RealtimeKit1",
         "MakeThreadHighPriority", nullptr, nullptr, "ti", thread, nice);
    close(bus);
}
#endif

}  // namespace

void set_priority(Priority priority) {
    const auto thread = static_cast<id_t>(syscall(SYS_gettid));
#ifdef __ANDROID__
    constexpr int kHighest = -10;  // with a higher one than the processing threads the phone loses more banks
#else
    constexpr int kHighest = -15;  // rtkit gives at least this
#endif
    const int nice = priority == Priority::Highest ? kHighest : priority == Priority::High ? -10 : priority == Priority::Low ? 5 : 0;
    if (setpriority(PRIO_PROCESS, thread, nice) == 0) return;
#ifndef __ANDROID__
    ask_rtkit(thread, nice);
#endif
}

void name_thread(const char *name, Priority priority) {
    pthread_setname_np(pthread_self(), name);
    if (priority != Priority::Normal) set_priority(priority);
}

#endif

#ifndef _WIN32
std::string thread_name() {
    char name[16] = "";
    pthread_getname_np(pthread_self(), name, sizeof name);
    return name;
}

void sleep_until(Time when) { std::this_thread::sleep_until(when); }

#endif

}  // namespace vrx::platform

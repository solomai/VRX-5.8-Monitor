// SPDX-License-Identifier: GPL-2.0-only
#include "platform/threads.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <pthread/qos.h>
#include <sys/event.h>
#else
#include <dlfcn.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#endif
#endif

namespace vrx::platform {
namespace {
thread_local bool must_hurry = false;

// As the systems count the time to wait: whole milliseconds, not less than asked, and -1 without a limit (INFINITE is the same)
int left(Time until) {
    if (until == Time::max()) return -1;
    return static_cast<int>(std::clamp<int64_t>(std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now()).count(), 0, 3'600'000));
}
}  // namespace
bool urgent() { return must_hurry; }

#ifdef _WIN32

void set_priority(Priority priority) {
    must_hurry = priority >= Priority::High;
    SetThreadPriority(GetCurrentThread(), priority == Priority::Highest ? THREAD_PRIORITY_TIME_CRITICAL
                                          : priority == Priority::High  ? THREAD_PRIORITY_HIGHEST
                                          : priority == Priority::Low   ? THREAD_PRIORITY_BELOW_NORMAL
                                                                        : THREAD_PRIORITY_NORMAL);
}

thread_local char known[16] = "";
const char *known_name() { return known; }

void prepare_for_crash() {
    ULONG room = 32768;
    SetThreadStackGuarantee(&room);
    const std::string name = thread_name();
    known[name.copy(known, sizeof known - 1)] = 0;
}

void name_thread(const char *name, Priority priority) {
    wchar_t wide[16] = {};
    for (int i = 0; i < 15 && name[i]; i++) wide[i] = static_cast<wchar_t>(name[i]);
    SetThreadDescription(GetCurrentThread(), wide);
    prepare_for_crash();  // it also remembers the name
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

Clock::duration thread_time() {
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return Clock::duration{-1};
    const auto units = [](const FILETIME &t) { return int64_t{t.dwHighDateTime} << 32 | t.dwLowDateTime; };  // of 100 ns
    return std::chrono::duration_cast<Clock::duration>(std::chrono::nanoseconds(100 * (units(kernel) + units(user))));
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

Bell::Bell() : event_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
Bell::~Bell() {
    if (event_) CloseHandle(event_);
}
void Bell::ring() { SetEvent(event_); }
void Bell::wait(Time until) {
    if (WaitForSingleObject(event_, static_cast<DWORD>(left(until))) == WAIT_FAILED) Sleep(10);  // no event: look at the clock instead
}

#elif defined(__APPLE__)

// A class instead of a number: by it the system also chooses between the fast and the economical cores
void set_priority(Priority priority) {
    must_hurry = priority >= Priority::High;
    pthread_set_qos_class_self_np(priority == Priority::Highest ? QOS_CLASS_USER_INTERACTIVE
                                  : priority == Priority::High  ? QOS_CLASS_USER_INITIATED
                                  : priority == Priority::Low   ? QOS_CLASS_UTILITY
                                                                : QOS_CLASS_DEFAULT, 0);
}

void name_thread(const char *name, Priority priority) {
    prepare_for_crash();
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
    must_hurry = priority >= Priority::High;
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
    prepare_for_crash();
    pthread_setname_np(pthread_self(), name);
    if (priority != Priority::Normal) set_priority(priority);
}

#endif

#ifndef _WIN32
// The handler of a signal runs on a stack of its own. Android gives one to every thread, so does the memory checker: theirs stay
void prepare_for_crash() {
    struct Stack {
        std::unique_ptr<char[]> room;
        Stack() {
            stack_t now{};
            if (sigaltstack(nullptr, &now) != 0 || !(now.ss_flags & SS_DISABLE)) return;
            const size_t size = std::max<size_t>(131072, static_cast<size_t>(SIGSTKSZ));
            room.reset(new char[size]);
            now = {};
            now.ss_sp = room.get(), now.ss_size = size;
            if (sigaltstack(&now, nullptr) != 0) room.reset();
        }
        ~Stack() {
            stack_t none{};
            none.ss_flags = SS_DISABLE, none.ss_size = SIGSTKSZ;  // macOS may look at the size here too
            if (room && sigaltstack(&none, nullptr) != 0) (void)room.release();  // still in use
        }
    };
    thread_local const Stack stack;
    (void)stack;
}

std::string thread_name() {
    char name[16] = "";
    pthread_getname_np(pthread_self(), name, sizeof name);
    return name;
}

Clock::duration thread_time() {
    timespec time{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) != 0) return Clock::duration{-1};
    return std::chrono::duration_cast<Clock::duration>(std::chrono::seconds(time.tv_sec) + std::chrono::nanoseconds(time.tv_nsec));
}

#ifdef __APPLE__
// To save power macOS wakes an ordinary sleep later, in a background process by up to 100 ms. A critical timer it does not touch
void sleep_until(Time when) {
    struct Queue {
        const int number = kqueue();
        ~Queue() {
            if (number >= 0) close(number);
        }
    };
    thread_local Queue queue;
    const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(when - Clock::now()).count();
    if (left <= 0) return;
    struct kevent timer{}, rang{};
    EV_SET(&timer, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_NSECONDS | NOTE_CRITICAL, left, nullptr);
    if (kevent(queue.number, &timer, 1, &rang, 1, nullptr) != 1 || (rang.flags & EV_ERROR)) std::this_thread::sleep_until(when);
}
#else
void sleep_until(Time when) { std::this_thread::sleep_until(when); }
#endif

// A pipe: write() is among the few calls allowed in a signal handler, and macOS has no unnamed POSIX semaphores. It does
// not block: a full one means that the thread is being woken already
Bell::Bell() {
    if (pipe(ends_) != 0) ends_[0] = ends_[1] = -1;
    for (const int end : ends_)
        if (end >= 0) fcntl(end, F_SETFL, O_NONBLOCK), fcntl(end, F_SETFD, FD_CLOEXEC);
}
Bell::~Bell() {
    for (const int end : ends_)
        if (end >= 0) close(end);
}
void Bell::ring() {
    const char one = 0;
    [[maybe_unused]] const auto sent = write(ends_[1], &one, 1);
}
void Bell::wait(Time until) {
    pollfd all{ends_[0], POLLIN, 0};
    poll(&all, 1, ends_[0] < 0 ? 10 : left(until));  // no pipe: look at the clock instead
    char some[64];
    while (read(ends_[0], some, sizeof some) > 0) {}
}

#endif

}  // namespace vrx::platform

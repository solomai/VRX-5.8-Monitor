// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <string>

#include "clock.h"

namespace vrx::platform {

enum class Priority { Low, Normal, High, Highest };

// Priority of the current thread. If the OS does not allow raising it, it stays normal.
void set_priority(Priority priority);
bool urgent();  // the current thread asked for High or Highest: it must not spend time on others

// Leaves the current thread room to say why it crashes when its stack is full. name_thread() does the same.
void prepare_for_crash();

// Name for the debugger (up to 15 characters) and the priority of the current thread.
void name_thread(const char *name, Priority priority = Priority::Normal);
std::string thread_name();  // of the current thread: our own name or the one the system or a library gave
#ifdef _WIN32
const char *known_name();   // the same at the time of prepare_for_crash(), without asking for memory. Empty if that was not called
#endif

// How long the current thread has been running on a core; < 0: the system does not tell. It counts in steps of kThreadTimeStep
Clock::duration thread_time();
#ifdef _WIN32
constexpr std::chrono::microseconds kThreadTimeStep{15625};
#else
constexpr std::chrono::microseconds kThreadTimeStep{1};
#endif

// Sleep with about 1 ms precision. The regular one on Windows wakes up once every 15.6 ms.
void sleep_until(Time when);

// Wakes the thread that waits. ring() never waits itself and may be called from a signal handler, where a condition
// variable may not. A ring nobody waits for yet is not lost: the next wait() returns at once. Several count as one
class Bell {
public:
    Bell();
    Bell(const Bell &) = delete;
    Bell &operator=(const Bell &) = delete;
    ~Bell();
    void ring();
    void wait(Time until = Time::max());  // may also return without a ring

private:
#ifdef _WIN32
    void *event_;
#else
    int ends_[2] = {-1, -1};
#endif
};

}  // namespace vrx::platform

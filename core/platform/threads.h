// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <string>

#include "clock.h"

namespace vrx::platform {

enum class Priority { Low, Normal, High, Highest };

// Priority of the current thread. If the OS does not allow raising it, it stays normal.
void set_priority(Priority priority);

// Name for the debugger (up to 15 characters) and the priority of the current thread.
void name_thread(const char *name, Priority priority = Priority::Normal);
std::string thread_name();  // of the current thread: our own name or the one the system or a library gave

// Sleep with about 1 ms precision. The regular one on Windows wakes up once every 15.6 ms.
void sleep_until(Time when);

}  // namespace vrx::platform

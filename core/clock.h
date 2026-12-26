// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <chrono>

namespace vrx {

// Capture time, data age and timers use a monotonic clock: changing the OS time does not affect them
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;

inline double milliseconds(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }
inline Clock::duration seconds(double s) {
    return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(s));
}

}  // namespace vrx

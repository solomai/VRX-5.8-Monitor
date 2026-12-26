// An exact sleep_for for devourer and wifi-sdr. After every write to the chip they sleep 1 µs, and Windows turns that into
// 15.6 ms: the adapter took 45 s to open instead of one and dropped off meanwhile. We do not change the driver code, so
// CMakeLists.txt adds this file to each of its sources.
#pragma once
#include <chrono>
#include <thread>

void vrx_exact_sleep(std::chrono::nanoseconds time);

namespace std::this_thread {  // the driver says std::this_thread::sleep_for
template <class Rep, class Period>
inline void vrx_sleep_for(const chrono::duration<Rep, Period> &time) {
    ::vrx_exact_sleep(chrono::duration_cast<chrono::nanoseconds>(time));
}
}  // namespace std::this_thread
#define sleep_for vrx_sleep_for

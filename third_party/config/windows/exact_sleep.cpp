#include "exact_sleep.h"

#include <windows.h>

void vrx_exact_sleep(std::chrono::nanoseconds time) {
    using namespace std::chrono_literals;
    if (time <= 0ns) return;
    if (time < 100us) {  // no timer can do shorter than 0.5 ms
        for (const auto end = std::chrono::steady_clock::now() + time; std::chrono::steady_clock::now() < end;) YieldProcessor();
        return;
    }
    struct Timer {
        HANDLE handle = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        ~Timer() {
            if (handle) CloseHandle(handle);
        }
    };
    thread_local const Timer timer;
    LARGE_INTEGER due;
    due.QuadPart = -(time.count() + 99) / 100;  // negative: from now, in units of 100 ns
    if (timer.handle && SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer.handle, INFINITE);
    else Sleep(static_cast<DWORD>(time / 1ms + 1));
}

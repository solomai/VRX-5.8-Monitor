// SPDX-License-Identifier: GPL-2.0-only
// App latency for each line: from the capture of the bank to the moment a frame with this line is handed to the screen.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <vector>

#include "clock.h"

namespace vrx {

class DelayMeter {
public:
    struct Result {
        float median_ms = 0, p99_ms = 0;  // over the last seconds
        float draws = 0;                  // frames with new lines per second
    };

    // render thread: lines taken for drawing
    void taken(const std::vector<Time> &captured) {
        std::lock_guard lock(mutex_);
        waiting_.insert(waiting_.end(), captured.begin(), captured.end());
        if (waiting_.size() > kMostWaiting) waiting_.clear();  // a reader that does not report showing
    }
    // render thread: the frame was handed over
    void shown(Time now) {
        std::lock_guard lock(mutex_);
        if (waiting_.empty()) return;
        Second &s = second(now);
        for (const Time t : waiting_) {
            const auto bin = static_cast<int64_t>(milliseconds(now - t) / kBinMs);
            s.count[static_cast<size_t>(std::clamp<int64_t>(bin, 0, kBins - 1))]++;
        }
        s.draws++;
        waiting_.clear();
    }
    Result result(Time now) const {
        std::lock_guard lock(mutex_);
        std::array<uint32_t, kBins> sum{};
        uint64_t rows = 0;
        uint32_t draws = 0, full = 0;
        const int64_t current = number(now);
        for (const Second &s : seconds_) {
            if (current - s.number >= static_cast<int64_t>(kSeconds) || s.number > current) continue;
            for (size_t b = 0; b < kBins; b++) sum[b] += s.count[b], rows += s.count[b];
            if (s.number != current) draws += s.draws, full++;  // the current second is not over yet
        }
        Result r;
        if (rows == 0) return r;
        const auto level = [&](double part) {
            uint64_t passed = 0;
            size_t b = 0;
            while (b + 1 < kBins && static_cast<double>(passed += sum[b]) < part * static_cast<double>(rows)) b++;
            return static_cast<float>((static_cast<double>(b) + 0.5) * kBinMs);
        };
        r.median_ms = level(0.5), r.p99_ms = level(0.99);
        r.draws = full ? static_cast<float>(draws) / static_cast<float>(full) : 0;
        return r;
    }

private:
    static constexpr double kBinMs = 0.1;
    static constexpr size_t kBins = 2000, kSeconds = 5, kMostWaiting = 20000;
    struct Second {
        int64_t number = -1;
        std::array<uint32_t, kBins> count{};
        uint32_t draws = 0;
    };
    static int64_t number(Time t) { return std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count(); }
    Second &second(Time now) {
        const int64_t n = number(now);
        Second &s = seconds_[static_cast<size_t>(n) % kSeconds];
        if (s.number != n) s = {}, s.number = n;
        return s;
    }

    mutable std::mutex mutex_;
    std::array<Second, kSeconds> seconds_{};
    std::vector<Time> waiting_;
};

}  // namespace vrx

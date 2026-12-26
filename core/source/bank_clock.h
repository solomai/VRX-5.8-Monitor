// SPDX-License-Identifier: GPL-2.0-only
// When a bank was captured. The banks of a stream come back to back, so after a host pause each gets its own time rather
// than the time they were all taken together. Works like CaptureClock from wifi-sdr, but on a monotonic clock:
// BankMeta::t_utc follows the system clock, and changing the OS time would make all data "stale".
#pragma once
#include <optional>

#include "clock.h"
#include "receiver.h"

namespace vrx {

class BankClock {
public:
    // Time of the last sample. arrival: when the bank arrived, gap: how many were lost before it.
    Time captured(Time arrival, const wsdr::BankMeta &meta, double bank_s) {
        if (!clock_ || gen_ != meta.gen) clock_.emplace(bank_s, false), gen_ = meta.gen, zero_ = arrival;
        const double first = clock_->stamp(std::chrono::duration<double>(arrival - zero_).count(), 0, 0, meta.gap);
        return zero_ + seconds(first + bank_s);
    }

private:
    std::optional<wsdr::CaptureClock> clock_;
    uint32_t gen_ = 0;
    Time zero_{};
};

}  // namespace vrx

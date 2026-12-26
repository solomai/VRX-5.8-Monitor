// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <optional>

#include "clock.h"

namespace vrx {

// Whether there is a video signal. The sign is the cleanliness of sync: on pure noise sync_snr does not even reach 0.3,
// and after the signal disappears it drops below the threshold within 1 ms. A short fade of kHold is waited out.
class SignalWatch {
public:
    static constexpr float kMinSync = 2;
    static constexpr std::chrono::milliseconds kHold{250};

    // frames: there were new lines since the last call
    bool update(Time now, float sync_snr, bool frames) {
        if (frames) frame_ = now;
        if (sync_snr >= kMinSync) sync_ = now;
        const bool lately = frame_ && sync_ && now - *frame_ <= kHold && now - *sync_ <= kHold;
        signal_ = lately && (signal_ || sync_snr >= kMinSync);
        return signal_;
    }
    bool signal() const { return signal_; }

private:
    bool signal_ = false;
    std::optional<Time> frame_, sync_;
};

}  // namespace vrx

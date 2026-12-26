// SPDX-License-Identifier: GPL-2.0-only
// Warnings while viewing: weak reception and persistent data losses.
#pragma once
#include <algorithm>
#include <cstdint>

#include "clock.h"

namespace vrx {

// Weak reception: there is still a picture, but it is close to breaking up. Stays silent until reception has been good
// at least once, otherwise it would fire every time a transmitter is just being turned on.
class WeakWatch {
public:
    // SNR, dB. At 9 the picture is still good, at 3 the OSD can no longer be read: a 6 dB margin, that is twice the distance
    static constexpr float kWeak = 9, kOver = 10, kGood = 12;
    static constexpr std::chrono::milliseconds kWindow{500};
    static constexpr int kLow = 2, kReady = 4;    // measurements in a row: weak reception and good
    static constexpr std::chrono::seconds kGone{2};  // no picture for this long, and the transmitter counts as another one

    void reset() {  // numbers do not repeat: the app recognizes a new warning by them
        const uint32_t number = number_;
        *this = {};
        number_ = number;
    }
    // watching: viewing is on and there is a signal
    void update(Time now, bool watching, float snr_db) {
        if (!watching) {
            weak_ = false, low_ = good_ = samples_ = 0, sum_ = 0;
            if (gone_ == Time{}) gone_ = now;
            if (now - gone_ >= kGone) ready_ = false;
            return;
        }
        if (samples_ == 0) window_ = now;
        gone_ = {};
        sum_ += snr_db, samples_++;
        if (now - window_ < kWindow) return;
        const float mean = sum_ / static_cast<float>(samples_);
        samples_ = 0, sum_ = 0;
        low_ = mean < kWeak ? low_ + 1 : 0;
        good_ = mean >= kGood ? good_ + 1 : 0;
        if (good_ >= kReady) ready_ = fresh_ = true;
        if (weak_) weak_ = mean < kOver;
        else if (ready_ && low_ >= kLow) weak_ = true, number_ += fresh_, fresh_ = false;
    }
    // Warning number, 0: reception is not weak. A new number only after reception has been good again
    uint32_t warning() const { return weak_ ? number_ : 0; }

private:
    bool ready_ = false, fresh_ = false, weak_ = false;
    int low_ = 0, good_ = 0, samples_ = 0;
    float sum_ = 0;
    uint32_t number_ = 0;
    Time window_{}, gone_{};
};

// Persistent losses: a single bad second happens even on a good port
class LossWatch {
public:
    static constexpr float kShare = 0.01f;            // per second
    static constexpr int kSeconds = 5, kBad = 3;      // this many bad ones of the last

    void reset() { *this = {}; }
    // taken, lost: counters since opening
    void update(Time now, uint64_t taken, uint64_t lost) {
        if (second_ == Time{} || taken < taken_ || lost < lost_) second_ = now, taken_ = taken, lost_ = lost;
        if (now - second_ < std::chrono::seconds(1)) return;
        const uint64_t more = lost - lost_, all = more + taken - taken_;
        second_ = now, taken_ = taken, lost_ = lost;
        if (all == 0) return;  // scanning: this counter stands still
        shares_[at_++ % kSeconds] = static_cast<float>(more) / static_cast<float>(all);
        const auto bad = std::count_if(shares_, shares_ + kSeconds, [](float s) { return s > kShare; });
        losing_ = losing_ ? bad > 0 : bad >= kBad;
    }
    // Fraction lost over the last seconds, 0: losses are unnoticeable
    float losing() const {
        float sum = 0;
        for (const float s : shares_) sum += s;
        return losing_ ? sum / kSeconds : 0;
    }

private:
    Time second_{};
    uint64_t taken_ = 0, lost_ = 0;
    float shares_[kSeconds] = {};
    unsigned at_ = 0;
    bool losing_ = false;
};

}  // namespace vrx

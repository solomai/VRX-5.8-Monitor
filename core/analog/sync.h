// SPDX-License-Identifier: GPL-2.0-only
// Sync. LineSearch finds lines in an unknown signal, LineTracker follows them further,
// FieldTracker finds the start of a field. Positions in the signal: video sample number since the start.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "analog/standard.h"

namespace vrx::analog {

// The last video samples
class Samples {
public:
    void push(const float *x, size_t n) { data_.insert(data_.end(), x, x + n), end_ += static_cast<int64_t>(n); }
    void jump(int64_t lost) { data_.clear(), end_ += lost; }  // a gap: older samples are no longer needed
    void forget(int64_t before);
    int64_t begin() const { return end_ - static_cast<int64_t>(data_.size()); }
    int64_t end() const { return end_; }
    bool has(double from, double to) const { return from >= static_cast<double>(begin()) && to < static_cast<double>(end_); }
    const float *at(int64_t i) const { return data_.data() + (i - begin()); }

private:
    std::vector<float> data_;
    int64_t end_ = 0;
};

// Stacks many lines on top of each other with the NTSC and PAL period. Picture and noise average out, the sync pulse stays.
class LineSearch {
public:
    void push(const float *x, size_t n);
    void jump(int64_t lost);
    struct Found {
        const Standard *standard;
        double at;          // leading edge of the sync pulse
        float tip, blank;   // MHz
        float sureness;     // pulse depth relative to its error
    };
    std::optional<Found> find(bool weak = true) const;  // weak: a weak signal too, four times more work

private:
    static constexpr int kStep = 8;       // 2.5 MS/s is enough for a 4.7 µs pulse
    static constexpr int kBins = 160;
    static constexpr float kSure = 9;
    static constexpr size_t kKeep = 40000;  // 16 ms
    std::optional<Found> fold(const Standard &s, int lines) const;

    std::vector<float> data_;
    int64_t begin_ = 0;  // position of data_[0], in video samples
    float sum_ = 0;
    int part_ = 0;
};

class LineTracker {
public:
    // Samples around a line that the decoder reads: grid margins and the interpolation filter, with a reserve for an inaccurate period
    static constexpr double kReach = 36;

    void start(const LineSearch::Found &found);
    // Measure the current line and correct the phase. false: it is not in the buffer or is incomplete.
    // plain: the line is not in vertical sync, the levels are visible after it
    // faded: the line has no good carrier
    bool measure(const Samples &samples, bool plain, bool faded = false);
    // The same for a faded line of a short fade: noise says nothing about the phase and the levels, so they stay. The quality is
    // measured all the same, or snow would be shown when the transmitter is gone; after the fade it is as it was before
    bool coast(const Samples &samples, bool plain);
    void next() { at_ += period_, line_++, spread(); }

    double at() const { return at_; }
    double period() const { return period_; }
    int64_t line() const { return line_; }
    double line_us() const { return period_ / 20; }
    float tip() const { return tip_; }
    float blank() const { return blank_; }
    float depth() const { return blank_ - tip_; }
    float snr() const { return snr_; }        // squared sync pulse depth relative to its spread
    bool torn() const { return torn_; }       // the sync pulse of this line is misplaced or has the wrong depth
    std::array<float, 2> broad() const { return broad_; }  // whether each half-line has a broad pulse: 0…1

private:
    struct Levels {
        float tip, blank;
    };
    Levels levels(const Samples &samples) const;
    void judge(float deep);
    void spread();
    double at_ = 0, period_ = 0, usual_ = 0;
    int64_t line_ = 0;
    double p_at_ = 0, p_both_ = 0, p_period_ = 0;  // covariance of phase and period
    double error_ = 1;                             // variance of the edge measurement
    float tip_ = 0, blank_ = 0;
    float mean_ = 0, variance_ = 0, snr_ = 0;
    std::optional<std::array<float, 3>> before_;  // these three before the fade
    bool torn_ = false;
    std::array<float, 2> broad_{};
};

class FieldTracker {
public:
    void start(const Standard &s, int64_t half) { *this = {}, standard_ = &s, half_ = half; }  // half: number of the next half-line
    void push(float broad);  // the next half-line
    void skip() { push(0); }
    bool locked() const { return locked_; }
    // The frame line that starts at half-line half, or a negative number or one beyond the height
    int64_t row(int64_t half) const { return half - start_ - standard_->first_row; }
    bool near_sync(int64_t half) const;  // the half-line is in vertical sync or next to it
    bool interlaced() const { return same_ < 4; }

private:
    void accept(int64_t at, float sum);
    const Standard *standard_ = &kNtsc;
    int64_t half_ = 0, start_ = 0;
    std::array<float, 8> last_{};
    float best_ = 0;
    int64_t best_at_ = 0, stray_at_ = 0;
    bool locked_ = false;
    int missed_ = 0, same_ = 0;
};

}  // namespace vrx::analog

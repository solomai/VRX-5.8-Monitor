// SPDX-License-Identifier: GPL-2.0-only
// Separation of luma and color. The line already lies on a grid tied to the sync pulse, in IRE from the blanking level.
#pragma once
#include <array>
#include <complex>
#include <cstdint>
#include <vector>

#include "analog/standard.h"

namespace vrx::analog {

constexpr int kPad = 16;  // grid margin on both sides of a line

struct GridLine {
    int64_t number = -1;
    bool missing = true;  // the line's samples are lost
    bool torn = true;     // the same, or the sync pulse is misplaced
    std::array<float, 864 + 2 * kPad> x{}, band{};  // video and its band around the subcarrier; band only in the visible part
    std::complex<float> phase{1, 0};  // subcarrier phase at the start of the line
    float v_sign = 1;                 // PAL: sign of V in this line
};

// Color is twice as rare as luma: the filter passes only 1.1 MHz of it. Sample c is at pixel 2c.
constexpr int kColours = kWidth / 2;
constexpr int kSpare = 8;  // so that whole registers fit

struct Yuv {
    std::array<float, kWidth> y;
    std::array<float, kColours + kSpare> u, v;
};

class Colour {
public:
    void start(const Standard &s);
    // For each line in order. visible: the line has a burst (not vertical blanking)
    void add(GridLine &line, bool visible);
    // above, below: adjacent lines of the same field, lines_apart() away, if they exist and are intact
    void split(const GridLine &line, const GridLine *above, const GridLine *below, bool comb, Yuv &out);
    int lines_apart() const { return standard_->pal ? 2 : 1; }  // the subcarrier changes sign after this many lines
    bool on() const { return on_; }
    float noise() const { return noise_; }  // noise of U and V, IRE

private:
    using C = std::complex<float>;
    void forget();
    const Standard *standard_ = nullptr;
    std::vector<float> band_taps_, low_taps_;
    static constexpr int kBandTaps = 21, kLowTaps = 17, kEdge = kLowTaps / 2;
    // The subcarrier over the visible part and kEdge samples around it: even samples, odd ones
    using Half = std::array<float, kColours + kEdge>;
    std::array<Half, 2> cos_{}, sin_{};
    static constexpr size_t kBurst = 24;
    std::array<float, kBurst> burst_re_{}, burst_im_{};
    size_t burst_from_ = 0;
    double turns_ = 0;               // subcarrier turns per line, fractional part
    double drift_ = 0;               // correction: the camera's subcarrier is not an exact multiple of the line rate
    double carried_ = 0;             // accumulated phase, turns
    double p_phase_ = 0, p_both_ = 0, p_drift_ = 0;  // covariance of carried_ and drift_
    int64_t seen_ = 0;               // bursts since the start
    std::array<C, 2> bursts_{};      // average burst of even and odd lines without the accumulated phase
    float spread_ = 0, size_ = 0;    // spread of bursts, average amplitude
    float noise_ = 0;
    bool on_ = false;
    int dark_ = 0;                   // bursts in a row without color
    Yuv last_{};                     // previous line: PAL averages adjacent ones
    int64_t last_number_ = -10;
};

}  // namespace vrx::analog

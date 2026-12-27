// SPDX-License-Identifier: GPL-2.0-only
// From IQ words to the transmitter's instantaneous frequency: channel filter, combining two receivers, FM demodulation.
#pragma once
#include <array>
#include <atomic>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

#include "analog/carrier.h"
#include "vrx/core.h"

namespace vrx::analog {

constexpr double kVideoMhz = 20;  // rate at the demodulator output, MS/s
constexpr auto kMhzPerRadian = static_cast<float>(kVideoMhz / (2 * std::numbers::pi));  // from the turn between two samples

// What the decoder already knows about the transmitter. Written by the decode thread, read by demod.
struct Hints {
    std::atomic<float> centre_mhz{0};  // midway between the sync tip and white
    std::atomic<float> line{0};        // samples per line; 0: no sync
    std::atomic<float> subcarrier_mhz{0};
};

struct Iq {
    std::vector<float> i, q;
    size_t size() const { return i.size(); }
    void resize(size_t n) { i.resize(n), q.resize(n); }
};

// Weights for the best sum of two receivers: the principal eigenvector of their covariance. The signal itself finds the
// phase and weight.
class Combiner {
public:
    using C = std::complex<float>;
    struct Weights {
        C a{1, 0}, b{};
    };
    // The same samples of both receivers. Returns the weights by which they are to be multiplied from now on
    const Weights &listen(const float *ai, const float *aq, const float *bi, const float *bq, size_t count);
    const Weights &now() const { return weights_; }
    bool known() const { return known_; }
    void cut() { known_ = false; }

private:
    bool known_ = false;
    float power_a_ = 0, power_b_ = 0;
    C cross_{};
    Weights weights_;
};

// IQ words into one signal at 20 MS/s: frequency shift, the sum of two receivers, channel filter
class ChannelFilter {
public:
    explicit ChannelFilter(double sample_rate);
    // turns_*: phase and step of the reference oscillation, in turns
    void process(const uint64_t *words, size_t count, vrx_antenna antenna, double turns, double turns_step, Iq &out);
    void cut();

private:
    static constexpr size_t kTaps = 25, kKeep = kTaps - 1;
    static constexpr size_t kBlock = 512;  // output samples at a time: the intermediate data stays in the L1 cache
    static constexpr size_t kSpare = 32;   // the last group of samples may go beyond the block
    using Rail = std::array<float, kKeep + 2 * kBlock + kSpare>;
    struct Share {  // what a receiver is multiplied by, and how much this changes per sample
        std::complex<float> now, step{};
    };
    void tune(double turns_step);
    template <bool kBoth>
    void mix(const uint64_t *words, size_t count, const Share &a, const Share &b, std::complex<double> &phase, float *i, float *q) const;
    const Combiner::Weights &listen(const uint64_t *words, size_t all);
    void filter(const float *in, float *out, size_t n);

    const bool halve_;  // 40 → 20 MS/s
    std::array<float, kTaps> taps_;
    // The reference oscillation: its step in turns, kTurn samples from phase 0 and the turn after them
    static constexpr size_t kTurn = 64;
    double step_ = 0;
    std::array<float, kTurn> cos_, sin_;
    std::complex<double> next_ = 1;
    Combiner combiner_;
    Rail i_, q_;  // kKeep previous samples, then the new ones
    Rail even_, odd_;
};

class FrontEnd {
public:
    // shift_hz: transmitter relative to the band center
    FrontEnd(double sample_rate, double shift_hz);
    struct Mode {
        vrx_antenna antenna = VRX_ANTENNA_A;
        bool weak_signal = false;
        bool sparkles = false;  // remove specks
    };
    static constexpr size_t kPart = 256;  // video samples, 12.8 µs: the carrier level does not change in that time
    // out: frequency in MHz relative to the transmitter, kVideoMhz samples per µs
    void process(const uint64_t *words, size_t count, const Mode &mode, const Hints &hints, std::vector<float> &out);
    void cut();  // there is a gap before the next samples
    float snr_db() const { return snr_db_; }  // carrier to noise within the filter band
    // 1: no carrier visible in this part of kPart samples, only noise
    const std::vector<uint8_t> &gone() const { return gone_; }

private:
    void measure();
    const double sample_rate_, shift_mhz_;
    double centre_mhz_ = 0, turns_ = 0;
    ChannelFilter filter_;
    Iq z_;
    CarrierFollower follower_;
    bool weak_ = false;
    std::vector<float> powers_;  // per part
    std::vector<uint8_t> gone_;
    float carrier_ = 0, noise_ = 0, snr_db_ = 0;
};

}  // namespace vrx::analog

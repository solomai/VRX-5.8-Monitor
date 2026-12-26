// SPDX-License-Identifier: GPL-2.0-only
// From IQ words to the transmitter's instantaneous frequency: channel filter, combining two receivers, FM demodulation.
#pragma once
#include <array>
#include <atomic>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "analog/carrier.h"
#include "vrx/core.h"

namespace vrx::analog {

constexpr double kVideoMhz = 20;  // rate at the demodulator output, MS/s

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

// Frequency shift, channel filter and 20 MS/s at the output
class ChannelFilter {
public:
    explicit ChannelFilter(double sample_rate);
    // turns_*: phase and step of the reference oscillation, in turns
    void process(const uint64_t *words, size_t count, bool path_b, double turns, double turns_step, Iq &out);
    void cut();

private:
    static constexpr size_t kTaps = 25, kKeep = kTaps - 1;
    const bool halve_;  // 40 → 20 MS/s
    std::array<float, kTaps> taps_;
    Iq in_;  // kKeep previous samples, then the new ones
    std::vector<float> even_, odd_;
    void filter(const std::vector<float> &in, size_t count, std::vector<float> &out);
};

// Best sum of two receivers: the principal eigenvector of their covariance. The signal itself finds the phase and weight.
class Combiner {
public:
    void process(Iq &a, const Iq &b);  // result in a
    void cut() { known_ = false; }

private:
    using C = std::complex<float>;
    bool known_ = false;
    float power_a_ = 0, power_b_ = 0;
    C cross_{};
    C weight_a_{1, 0}, weight_b_{};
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
    ChannelFilter filter_a_, filter_b_;
    Combiner combiner_;
    Iq z_, other_;
    CarrierFollower follower_;
    bool weak_ = false;
    std::vector<float> powers_;  // per part
    std::vector<uint8_t> gone_;
    float carrier_ = 0, noise_ = 0, snr_db_ = 0;
};

}  // namespace vrx::analog

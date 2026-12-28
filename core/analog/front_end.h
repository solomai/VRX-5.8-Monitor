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

// What the receivers add themselves: a leak of their own oscillator in the middle of the band. It is constant at any gain, and
// beating with the carrier it covers the whole picture with a fine pattern. An FM carrier goes around a circle and noise around
// a point: the leak is the center of both. A plain mean would take a carrier that stands in the middle of the band for the leak.
class Leak {
public:
    using C = std::complex<float>;
    void listen(const uint64_t *words, size_t count);  // whole banks, so that every circle is complete
    C a() const { return sides_[0].centre; }           // ADC units
    C b() const { return sides_[1].centre; }

private:
    struct Side {
        std::array<double, 5> spread{};  // of I, of Q, of both together; of I and of Q together with the power
        C centre;
    };
    // The leak does not change, so after the first banks every eighth one is enough. Averaged over 0.4 s at 40 MS/s
    static constexpr int kFirst = 40, kEvery = 8, kMost = 250;
    int heard_ = 0, skipped_ = 0;
    std::array<Side, 2> sides_;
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
    void remove(const Leak &leak) { leak_a_ = leak.a(), leak_b_ = leak.b(); }  // from the samples that follow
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
    const Combiner::Weights &listen(const uint64_t *words, size_t n);
    void filter(const float *in, float *out, size_t n);

    const bool halve_;  // 40 → 20 MS/s
    std::array<float, kTaps> taps_;
    // The reference oscillation: its step in turns, kTurn samples from phase 0 and the turn after them
    static constexpr size_t kTurn = 64;
    double step_ = 0;
    std::array<float, kTurn> cos_, sin_;
    std::complex<double> next_ = 1;
    std::complex<float> leak_a_, leak_b_;
    Combiner combiner_;
    Rail i_, q_;  // kKeep previous samples, then the new ones
    Rail even_, odd_;
};

// Behind the oscillator the chip has a high-pass filter of 26–43 kHz, another one at every gain. The carrier comes through the
// middle of the band at sync pulses and black outlines, and on R2 and R7 gray is right there. The filter charges up, and for the
// next 5 µs this charge beats with the carrier: waves to the right of every sharp edge. The charge is the sum of all that has
// come out of the filter, times its share per sample, so it can be added back. The share is found from the signal itself: with
// the right one the amplitude of an FM carrier is steady. A receiver without such a filter gets a share of 0.
class Coupling {
public:
    // z: whole parts, the leak already removed. turns_step: how much the middle of the band turns in it per sample
    void undo(Iq &z, double turns_step);
    void cut() { sum_ = rest_ = {}, silent_ = 0; }

private:
    using C = std::complex<float>;
    float share_ = 0, sure_ = 0;  // how well the share is known
    float power_ = 0;             // of the carrier
    size_t silent_ = 0;           // blocks in a row without it
    C sum_, rest_;                // rest: what the sum is on average, from an error of the leak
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
    static constexpr size_t kPiece = 64;  // 3.2 µs: in such a piece it is seen that the carrier is not alone or not there
    // out: frequency in MHz relative to the transmitter, kVideoMhz samples per µs
    void process(const uint64_t *words, size_t count, const Mode &mode, const Hints &hints, std::vector<float> &out);
    void cut();  // there is a gap before the next samples
    float snr_db() const { return snr_db_; }  // carrier to noise within the filter band
    // For every kPiece samples
    enum Carrier : uint8_t { kHere, kLow, kBroken };  // kLow: not visible in the noise. kBroken: a hole or interference as strong as the carrier
    const std::vector<uint8_t> &gone() const { return gone_; }

private:
    void measure();
    const double sample_rate_, shift_mhz_;
    double centre_mhz_ = 0, turns_ = 0;
    Leak leak_;
    ChannelFilter filter_;
    Coupling coupling_;
    Iq z_;
    CarrierFollower follower_;
    bool weak_ = false;
    std::vector<float> powers_;  // per part
    std::vector<float> steady_;  // of every piece: 1 for a carrier alone, 0 for noise alone
    std::vector<uint8_t> gone_;
    float carrier_ = 0, noise_ = 0, snr_db_ = 0;
};

}  // namespace vrx::analog

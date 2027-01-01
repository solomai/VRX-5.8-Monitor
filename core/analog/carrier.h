// SPDX-License-Identifier: GPL-2.0-only
// Weak-signal demodulation. An ordinary demodulator hears the whole channel, 18 MHz of noise. Here we first find where
// the carrier is right now, shift it to zero and keep a narrow band: luma around the carrier and two strips of color.
// Three times less noise gets through.
//
// The carrier frequency is searched for as the most probable path (the Viterbi algorithm). A short 0.4 µs spectrum gives
// the probability of each frequency, and a jump to another one has a cost. So on flat areas the noise is averaged for
// long, while picture edges stay sharp.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "analog/sparkles.h"

namespace vrx::analog {

struct Iq;

class CarrierFollower {
public:
    // Every sample comes out delayed by kDelay, even when there is nothing to follow: turning the mode on does not shift the line
    static constexpr size_t kDelay = 64;

    CarrierFollower();
    void cut();
    struct Known {
        float line = 0;            // samples per line, 0: unknown
        float subcarrier_mhz = 0;  // 0: unknown
        float carrier = 0, noise = 0;  // powers
    };
    // active: the signal is really weak. repair: remove specks when active is off: a narrow band has almost none anyway.
    // z: a multiple of kStep samples. out: frequency, MHz
    void process(const Iq &z, const Known &known, bool active, bool repair, std::vector<float> &out);
    uint32_t specks() const { return followed_ ? 0 : sparkles_.repaired(); }  // removed in the last call

private:
    static constexpr size_t kStep = 4;      // samples: path step. The spectrum window is two steps
    static constexpr size_t kReach = 12;    // frequencies on each side of zero: 0, 0.5 … 5.5 MHz
    static constexpr size_t kSide = 16;     // the same in whole registers
    static constexpr size_t kTaps = 33, kKeep = 2 * kDelay;
    static constexpr size_t kRing = 1024;   // steps; longer than a line
    static constexpr size_t kPart = 512;    // samples at a time: the intermediate data stays in the L1 cache
    // Log-probability of each frequency: up from zero, then down from zero. Zero itself is in both sides
    struct alignas(32) Levels {
        std::array<int16_t, 2 * kSide> all{};
        int at(int f) const { return all[static_cast<size_t>(f < 0 ? static_cast<int>(kSide) - f : f)]; }
    };

    void spectrum(const Known &known, size_t first);
    void path();
    void shape(const Known &known);
    void follow(size_t n, float floor, float *out);

    std::vector<float> i_, q_;  // kKeep previous samples, then the new ones
    bool followed_ = false;     // the path has been traced to the end of i_, q_
    // Rotations of each frequency over 0.5, 1.5, 2.5 and 3.5 samples: from the middle of the window
    std::array<std::array<float, kSide>, kStep> cos_{}, sin_{};
    std::vector<Levels> above_;  // the same place in the previous lines
    size_t at_ = 0;              // step number
    Levels score_;               // the best path that ends at each frequency
    std::vector<Levels> scores_;  // the same before each step, 0 is the best: kKeep / kStep previous steps, then the new ones
    std::vector<int8_t> track_;  // the best path: a frequency for each step
    std::vector<float> video_;   // like out, with a margin of Sparkles::kEdge on both sides
    Sparkles sparkles_;
    std::array<float, kTaps> luma_taps_{}, colour_taps_{};
    float shaped_subcarrier_ = -1, shaped_band_ = 0;
};

}  // namespace vrx::analog

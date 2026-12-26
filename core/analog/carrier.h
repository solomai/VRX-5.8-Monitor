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
    // out: frequency, MHz
    void process(const Iq &z, const Known &known, bool active, bool repair, std::vector<float> &out);

private:
    static constexpr size_t kStep = 4, kWindow = 2 * kStep;  // samples: path step and spectrum window
    static constexpr size_t kBins = 24;              // from -6 MHz in steps of 0.5
    static constexpr size_t kTaps = 33, kKeep = 2 * kDelay;
    static constexpr size_t kRing = 1024;            // steps; longer than a line
    using Bins = std::array<float, kBins>;

    void spectrum(const Known &known, size_t first);
    void path();
    void shape(const Known &known);

    std::vector<float> i_, q_;  // kKeep previous samples, then the new ones
    bool followed_ = false;     // the path has been traced to the end of i_, q_
    // Rotations of each frequency over 0…kStep samples and half a window from the previous step
    std::array<Bins, kStep + 1> turn_re_, turn_im_;
    Bins re_{}, im_{};
    std::vector<Bins> above_;   // the same place in the previous lines
    size_t at_ = 0;             // step number
    Bins score_{};              // best path ending at each frequency
    struct Step {
        std::array<uint8_t, kBins> from;
    };
    std::vector<Step> steps_;   // where the path came from: kKeep / kStep previous steps, then the new ones
    std::vector<float> track_;  // carrier frequency for samples i_, q_
    std::vector<uint32_t> phase_;
    std::vector<float> ri_, rq_, fi_, fq_, ci_, cq_, chroma_;
    std::vector<float> video_;  // like out, with a margin of Sparkles::kEdge on both sides
    Sparkles sparkles_;
    std::array<float, kTaps> luma_taps_{}, colour_taps_{};
    float shaped_subcarrier_ = -1, shaped_band_ = 0;
};

}  // namespace vrx::analog

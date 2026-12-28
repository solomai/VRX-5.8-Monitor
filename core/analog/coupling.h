// SPDX-License-Identifier: GPL-2.0-only
// Behind the oscillator the chip has a high-pass filter of 26–43 kHz, another one at every gain. The carrier comes through the
// middle of the band at sync pulses and black outlines, and on R2 and R7 gray is right there. The filter charges up, and for the
// next 5 µs this charge beats with the carrier: waves to the right of every sharp edge.
//
// The charge is the sum of all that has come out of the filter, times its share per sample, so it can be added back. The share is
// found from the signal itself: with the right one the amplitude of an FM carrier is steady. A receiver without such a filter
// gets a share of 0.
#pragma once
#include <complex>
#include <cstddef>

namespace vrx::analog {

struct Iq;

class Coupling {
public:
    // z: whole parts, the leak already removed. turns_step: how much the middle of the band turns in it per sample
    void undo(Iq &z, double turns_step);
    void cut() { sum_ = rest_ = {}, silent_ = 0; }

private:
    using C = std::complex<float>;
    void hold(C sum, C pull, C turn);
    float share_ = 0, sure_ = 0;  // how well the share is known
    float power_ = 0;             // of the carrier
    size_t silent_ = 0;           // blocks in a row without it
    C sum_, rest_;                // rest: what the sum is on average, from an error of the leak
};

}  // namespace vrx::analog

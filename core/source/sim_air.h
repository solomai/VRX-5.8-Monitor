// SPDX-License-Identifier: GPL-2.0-only
// Synthetic 5.8 GHz air: two analog transmitters, digital video and a Wi-Fi network. Levels as on a T3U Plus at 30 dB.
#pragma once
#include <vector>

#include "source/sim_signal.h"

namespace vrx {

// Band-limited noise: that is how OFDM looks to anyone who does not decode it
class SimBlock {
public:
    explicit SimBlock(double width_mhz);
    void add(Rails &rails, size_t count, float rms, double offset_hz, uint64_t at) const;

private:
    std::vector<float> i_, q_;
};

class SimAir {
public:
    static constexpr double kVideoMhz = 5917, kSecondMhz = 5769, kSecondSnr = 25;  // R8, R4
    static constexpr double kDigitalMhz = 5695, kDigitalSnr = 21;                  // R2
    static constexpr double kWifiMhz = 5530, kWifiSnr = 16;                        // 80 MHz

    SimAir();
    // sim describes the first transmitter, the rest are fixed. The words get what is heard at centre_hz ±20 MHz.
    void next(uint64_t *words, size_t count, double centre_hz, const vrx_sim &sim);
    void skip(size_t count);

private:
    SimSignal ntsc_, pal_;
    SimBlock digital_, wifi_;
    SimNoise noise_;
    uint64_t at_ = 0;
};

}  // namespace vrx

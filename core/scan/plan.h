// SPDX-License-Identifier: GPL-2.0-only
// Where and how long to listen: the channel table and the steps of a pass.
#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

#include "source/bank.h"

namespace vrx::scan {

struct Channel {
    char band;
    int number, mhz;
    std::string name() const { return band + std::to_string(number); }
};

// Raceband, Fatshark, Boscam A, B, E, Lowband
inline constexpr size_t kChannels = 48, kPerBand = 8;
inline const std::array<Channel, kChannels> &channels() {
    static constexpr struct {
        char band;
        int mhz[kPerBand];
    } kBands[] = {{'R', {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917}}, {'F', {5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880}},
                  {'A', {5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725}}, {'B', {5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866}},
                  {'E', {5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945}}, {'L', {5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621}}};
    static const auto table = [] {
        std::array<Channel, kChannels> t{};
        for (size_t k = 0; k < kChannels; k++) t[k] = {kBands[k / kPerBand].band, static_cast<int>(k % kPerBand) + 1, kBands[k / kPerBand].mhz[k % kPerBand]};
        return t;
    }();
    return table;
}

inline double channels_mhz(int channel) { return channels()[static_cast<size_t>(channel)].mhz; }

// A step sees ±20 MHz but takes only the middle ±10 from it. At the edge the chip's filter no longer holds back what folds
// in from 40 MHz away, and a transmitter on the boundary of two steps is seen whole in both. The chip can switch frequency
// quickly in steps of 5 MHz.
inline constexpr double kLowMhz = 5340, kHighMhz = 5960, kStepMhz = 20;
inline constexpr size_t kSteps = static_cast<size_t>((kHighMhz - kLowMhz) / kStepMhz);
inline constexpr double step_mhz(size_t step) { return kLowMhz + kStepMhz * (static_cast<double>(step) + 0.5); }
inline size_t step_of(double mhz) {
    const double k = std::floor((mhz - kLowMhz) / kStepMhz);
    return k < 0 ? 0 : k >= static_cast<double>(kSteps) ? kSteps - 1 : static_cast<size_t>(k);
}

// A weak signal is confirmed by 200 lines, 13 ms
inline constexpr size_t kStepBanks = 69;                          // 14 ms at 40 MS/s
inline constexpr double kStepSeconds = (kStepBanks + 1) * 204.8e-6;  // one bank may get spoiled

// Video transmits all the time, so a short step is enough for it. An access point without load answers once every
// 102.4 ms: a short step hears it once in seven passes. So Wi-Fi has its own pass: two channels per step, longer than
// that interval.
inline constexpr std::array<int, 10> kWifiCentres{5510, 5550, 5590, 5630, 5670, 5710, 5755, 5795, 5835, 5875};
inline constexpr int kWifiParts = 8;  // of kStepBanks each, 113 ms together. Analyzed separately
inline constexpr double kWifiSeconds = (kWifiParts * kStepBanks + 1) * 204.8e-6;

// The round the scanner asks the source for
struct Plan {
    uint32_t id = 0;
    bool wifi = false;
    std::vector<ScanStep> steps;
    double step_s = 0;
    int parts() const { return wifi ? kWifiParts : 1; }
};

// Graph: level above noise
inline constexpr double kGridMhz = 0.25;
inline constexpr size_t kPoints = static_cast<size_t>((kHighMhz - kLowMhz) / kGridMhz) + 1;

}  // namespace vrx::scan

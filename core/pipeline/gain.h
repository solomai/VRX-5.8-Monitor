// SPDX-License-Identifier: GPL-2.0-only
// Automatic receiver gain. FM is not as afraid of clipping as AM, but an overloaded ADC spoils color and SNR,
// while too low a level loses a weak signal in the ADC's own noise.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

#include "clock.h"

namespace vrx {

class GainControl {
public:
    static constexpr float kMin = 0, kMax = 49;  // dB, RTL8812BU limits

    // Bank power relative to the ADC full scale, dB: the stronger of the receivers. Every 16th word is enough.
    static float level(const uint64_t *words, size_t count, int paths) {
        const auto component = [](uint64_t w, int shift) {
            return static_cast<float>(static_cast<int32_t>(static_cast<uint32_t>(w >> shift) << 20) >> 20);
        };
        float strongest = 0;
        for (int path = 0; path < std::min(paths, 2); path++) {
            float sum = 0;
            for (size_t k = 0; k < count; k += 16) {
                const float i = component(words[k], 24 * path), q = component(words[k], 24 * path + 12);
                sum += i * i + q * q;
            }
            strongest = std::max(strongest, sum);
        }
        const float mean = strongest / static_cast<float>((count + 15) / 16);
        return 10 * std::log10(std::max(mean, 1.f) / (2048.f * 2048.f));
    }

    // The new gain, if it should change. gain: the one this bank was captured with, < 0: unknown.
    std::optional<float> update(Time now, float level, float gain) {
        if (gain < 0) return {};
        // The chip applies a change after about 6 banks. Until then the level is still the old one, and another change would be redundant.
        if (asked_ && std::abs(gain - *asked_) > kStep && now - asked_at_ < kApplies) return {};
        asked_.reset();
        if (since_ == Time{} || gain != gain_) since_ = now, loudest_ = -200, loud_ = 0, gain_ = gain;
        loudest_ = std::max(loudest_, level);
        loud_ = level > kHigh ? loud_ + 1 : 0;
        if (loud_ >= kLoudBanks && gain > kMin) return ask(now, gain + std::max(kTarget - level, -kMostStep));
        if (now - since_ < kQuiet) return {};
        // It must be quiet all this time: gain does not grow between Wi-Fi bursts
        const float quiet = loudest_;
        since_ = now, loudest_ = -200;
        if (quiet < kLow && gain < kMax - kStep) return ask(now, gain + std::min(kTarget - quiet, kMostStep));
        return {};
    }

private:
    static constexpr float kTarget = -12, kHigh = -6, kLow = -18;  // dB from full scale
    static constexpr float kStep = 1;      // the chip's step is 0.95 dB
    static constexpr float kMostStep = 6;  // wifi-sdr did not test larger steps in the middle of a signal
    static constexpr int kLoudBanks = 4;   // ~1 ms at 40 MS/s
    static constexpr std::chrono::milliseconds kQuiet{50}, kApplies{100};

    std::optional<float> ask(Time now, float gain) {
        asked_ = std::clamp(gain, kMin, kMax), asked_at_ = now, since_ = {};
        return asked_;
    }

    std::optional<float> asked_;
    Time asked_at_{}, since_{};
    float gain_ = -1, loudest_ = -200;
    int loud_ = 0;
};

}  // namespace vrx

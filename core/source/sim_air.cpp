// SPDX-License-Identifier: GPL-2.0-only
#include "source/sim_air.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

#include "analog/math.h"

namespace vrx {
namespace {

constexpr float kNoise = 9.6f;  // each component, in ADC units

// The chip's filter does not pass what is beyond ±20 MHz from the middle. It weakens at the edge: 3.5 dB at 16.5 MHz.
float pass(double offset_mhz) {
    const double f = std::fabs(offset_mhz);
    if (f > 28) return 0;
    const double db = f < 10 ? 0 : f < 20 ? 0.074 * (f - 10) * (f - 10) : 7.4 + 5 * (f - 20);
    return static_cast<float>(std::pow(10, -db / 20));
}

float level_of(double snr_db) { return kNoise * std::numbers::sqrt2_v<float> * static_cast<float>(std::pow(10, snr_db / 20)); }

}  // namespace

SimBlock::SimBlock(double width_mhz) {
    constexpr size_t kLength = 1 << 16;
    constexpr int kTaps = 96;
    const std::vector<float> taps = analog::low_pass(kTaps, width_mhz / 2 / 40, 6);
    std::mt19937 random(5);
    std::normal_distribution<float> normal;
    for (auto *rail : {&i_, &q_}) {
        std::vector<float> white(kLength + kTaps);
        for (size_t k = 0; k < kLength; k++) white[k] = normal(random);
        std::copy_n(white.begin(), kTaps, white.begin() + kLength);  // in a loop without a jump
        rail->assign(kLength, 0);
        analog::convolve(white.data(), taps.data(), kTaps, 1, rail->data(), kLength);
        double energy = 0;
        for (const float v : *rail) energy += static_cast<double>(v * v);
        const auto scale = static_cast<float>(1 / std::sqrt(energy / kLength));
        for (float &v : *rail) v *= scale;
    }
}

void SimBlock::add(Rails &rails, size_t count, float rms, double offset_hz, uint64_t at) const {
    const double turns = offset_hz / SimSignal::kSampleRate;
    const auto step = static_cast<uint32_t>(static_cast<int64_t>(std::llround(turns * 4294967296.0)));
    auto phase = static_cast<uint32_t>(at) * step;
    for (size_t k = 0; k < count; k++, phase += step) {
        const size_t n = (at + k) & (i_.size() - 1);
        float c, s;
        analog::turn_to(phase, c, s);
        const float i = rms * (i_[n] * c - q_[n] * s), q = rms * (i_[n] * s + q_[n] * c);
        rails.ai[k] += i, rails.aq[k] += q;
        rails.bi[k] += 0.7f * q, rails.bq[k] -= 0.7f * i;
    }
}

SimAir::SimAir() : ntsc_(false), pal_(true), digital_(27), wifi_(17) {}

void SimAir::skip(size_t count) { ntsc_.skip(count), pal_.skip(count), at_ += count; }

void SimAir::next(uint64_t *words, size_t count, double centre_hz, const vrx_sim &sim) {
    constexpr uint64_t kPeriod = 40'000, kOn = 12'000;  // a network under load: 0.3 ms out of every 1 ms
    const auto offset = [&](double mhz) { return mhz - centre_hz / 1e6; };
    const double video = offset(kVideoMhz) + sim.offset_hz / 1e6, second = offset(kSecondMhz);
    SimSignal &ours = sim.pal ? pal_ : ntsc_, &other = sim.pal ? ntsc_ : pal_;
    Rails rails;
    while (count > 0) {
        const size_t n = std::min({count, Rails::kMost, static_cast<size_t>(1000)});
        rails.clear();
        if (const float a = pass(video); a > 0 && !sim.muted) ours.add(rails, n, a * level_of(sim.snr_db), video * 1e6);
        else ours.skip(n);
        if (const float a = pass(second); a > 0) other.add(rails, n, a * level_of(kSecondSnr), second * 1e6);
        else other.skip(n);
        if (const float a = pass(offset(kDigitalMhz)); a > 0) digital_.add(rails, n, a * level_of(kDigitalSnr) / std::numbers::sqrt2_v<float>, offset(kDigitalMhz) * 1e6, at_);
        if (at_ % kPeriod < kOn)
            for (int part = -3; part <= 3; part += 2)  // four 20 MHz channels
                if (const float a = pass(offset(kWifiMhz + 10 * part)); a > 0)
                    wifi_.add(rails, n, a * level_of(kWifiSnr) / 2 / std::numbers::sqrt2_v<float>, offset(kWifiMhz + 10 * part) * 1e6, at_ * 3 + static_cast<uint64_t>(part + 3) * 9000);
        noise_.add(rails, n, kNoise);
        rails.pack(words, n);
        words += n, count -= n, at_ += n;
    }
}

}  // namespace vrx

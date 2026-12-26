// SPDX-License-Identifier: GPL-2.0-only
// Power over time and frequency in one step, divided by the receiver noise.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "scan/plan.h"

namespace vrx::scan {

inline constexpr size_t kFft = 256, kLanes = 8;               // eight transforms in a row: one slice
inline constexpr size_t kSlice = kFft * kLanes;               // 51 µs, shorter than a Wi-Fi frame
inline constexpr size_t kCells = 160;                         // 40 MHz in steps of 0.25
inline constexpr double cell_mhz(double cell) { return (cell - static_cast<double>(kCells) / 2) * kGridMhz; }  // from the middle of the step

using Cells = std::array<float, kCells>;

// Sum of the powers of eight transforms of 256 samples. ADC full scale: 1.
class PowerSpectrum {
public:
    PowerSpectrum();
    void add(const float *i, const float *q, std::array<float, kFft> &power);  // kSlice samples

private:
    struct alignas(32) Lane {
        float v[kLanes];
    };
    std::array<float, kFft> window_, cos_, sin_;
    std::array<Lane, kFft> re_, im_, re2_, im2_;
};

struct Spectrogram {
    std::vector<Cells> slices;  // 1: receiver noise; the two receivers are averaged
    Cells steady;               // median over time: what is always there
    Cells low;                  // the level below which only a tenth of the time is: pauses between bursts
    float loudest_db = -200;    // the stronger of the receivers relative to full scale, without the DC component

    // floor: receiver noise in the middle of the band from previous steps, 0: unknown. After the call, the noise of this step.
    void measure(const uint64_t *words, size_t count, int paths, std::array<float, 2> &floor);

private:
    PowerSpectrum transform_;
};

}  // namespace vrx::scan

// SPDX-License-Identifier: GPL-2.0-only
// Small branch-free functions: the compiler processes several samples with them at once.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

namespace vrx::analog {

constexpr double kTurn = 2 * std::numbers::pi;

// Error up to 0.0015 radian
inline float fast_atan2(float y, float x) {
    const float ax = std::fabs(x), ay = std::fabs(y);
    const float r = std::min(ax, ay) / (std::max(ax, ay) + 1e-20f), s = r * r;
    float a = r * (0.99997726f + s * (-0.33262347f + s * (0.19354346f + s * (-0.11643287f + s * (0.05265332f - s * 0.01172120f)))));
    a = ay > ax ? std::numbers::pi_v<float> / 2 - a : a;
    a = x < 0 ? std::numbers::pi_v<float> - a : a;
    return y < 0 ? -a : a;
}

// cos and sin of a phase in turns, 2³² per turn. Error up to 0.0002.
inline void turn_to(uint32_t phase, float &c, float &s) {
    // A polynomial computes a quarter turn, signs and a swap give the rest
    const uint32_t shifted = phase + 0x20000000u;
    const auto t = static_cast<float>(static_cast<int32_t>((shifted & 0x3FFFFFFFu)) - 0x20000000) * (1 / 4294967296.f);
    const float q = t * t;
    const float sine = t * (6.2831853f + q * (-41.341702f + q * (81.605249f - q * 76.70586f)));
    const float cosine = 1 + q * (-19.739209f + q * (64.939394f + q * (-85.456817f + q * 60.244641f)));
    const bool swap = (shifted & 0x40000000u) != 0, minus = (shifted & 0x80000000u) != 0;
    const float x = swap ? -sine : cosine, y = swap ? cosine : sine;
    c = minus ? -x : x;
    s = minus ? -y : y;
}

// out[m] += Σ taps[j] · in[m + j]
inline void convolve(const float *in, const float *taps, size_t count, size_t taps_step, float *out, size_t n) {
    size_t j = 0;
    for (; j + 4 <= count; j += 4) {
        const float a = taps[j * taps_step], b = taps[(j + 1) * taps_step], c = taps[(j + 2) * taps_step], d = taps[(j + 3) * taps_step];
        const float *const x = in + j;
        for (size_t m = 0; m < n; m++) out[m] += a * x[m] + b * x[m + 1] + c * x[m + 2] + d * x[m + 3];
    }
    for (; j < count; j++) {
        const float a = taps[j * taps_step];
        for (size_t m = 0; m < n; m++) out[m] += a * in[m + j];
    }
}

// Low-pass filter, Kaiser window. cut: fraction of the sample rate, at level 0.5. The coefficients sum to 1.
inline std::vector<float> low_pass(int taps, double cut, double beta) {
    const auto bessel = [](double x) {
        double sum = 1, term = 1;
        for (int k = 1; k < 30; k++) term *= (x / 2 / k) * (x / 2 / k), sum += term;
        return sum;
    };
    std::vector<double> h(static_cast<size_t>(taps));
    double sum = 0;
    const double middle = (taps - 1) / 2.0;
    for (int i = 0; i < taps; i++) {
        const double t = i - middle, w = 2 * i / (taps - 1.0) - 1;
        const double sinc = t == 0 ? 2 * cut : std::sin(kTurn * cut * t) / (std::numbers::pi * t);
        sum += h[static_cast<size_t>(i)] = sinc * bessel(beta * std::sqrt(std::max(0.0, 1 - w * w)));
    }
    std::vector<float> out;
    for (const double v : h) out.push_back(static_cast<float>(v / sum));
    return out;
}

}  // namespace vrx::analog

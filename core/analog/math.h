// SPDX-License-Identifier: GPL-2.0-only
// Small branch-free functions: the compiler processes several samples with them at once.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <type_traits>
#include <vector>

#include "analog/simd.h"

namespace vrx::analog {

constexpr double kTurn = 2 * std::numbers::pi;

inline std::complex<double> phasor(double turns) { return std::polar(1.0, kTurn * std::fmod(turns, 1.0)); }

// cos and sin of 0, 1, 2 … steps, a step in turns. Returns the rotation by all of them together
template <size_t kCount>
std::complex<double> rotations(double step, std::array<float, kCount> &cos, std::array<float, kCount> &sin) {
    const std::complex<double> one = phasor(step);
    std::complex<double> phase = 1;
    for (size_t k = 0; k < kCount; k++, phase *= one) cos[k] = static_cast<float>(phase.real()), sin[k] = static_cast<float>(phase.imag());
    return phase;
}

// Error up to 0.0015 radian
inline simd::V fast_atan2(simd::V y, simd::V x) {
    using namespace simd;
    const V ax = size_of(x), ay = size_of(y);
    const V r = least(ax, ay) / (most(ax, ay) + 1e-20f), s = r * r;
    V a = r * (0.99997726f + s * (-0.33262347f + s * (0.19354346f + s * (-0.11643287f + s * (0.05265332f - s * 0.01172120f)))));
    a = ay > ax ? std::numbers::pi_v<float> / 2 - a : a;
    a = x < 0 ? std::numbers::pi_v<float> - a : a;
    return with_sign_of(a, y);
}

// How the signal turns from the samples before k to those from k: along the previous sample and across it
struct Turned {
    simd::V along, across;
    Turned(const float *i, const float *q, size_t k) {
        using simd::load;
        const simd::V ai = load(i + k - 1), aq = load(q + k - 1), bi = load(i + k), bq = load(q + k);
        along = ai * bi + aq * bq, across = ai * bq - aq * bi;
    }
    simd::V angle() const { return fast_atan2(across, along); }
};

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

// out[m] = Σ taps[j · taps_step] · in[m + j], or added to what is already in out
inline void convolve(const float *in, const float *taps, size_t count, size_t taps_step, float *out, size_t n, bool add = false) {
    using namespace simd;
    size_t m = 0;
    // The sums of one part stay in registers: eight of them fit, together with the coefficient
    const auto part = [&]<size_t kSums>(std::integral_constant<size_t, kSums>) {
        for (; m + kSums * kLanes <= n; m += kSums * kLanes) {
            V sums[kSums] = {};
            if (add)
                for (size_t r = 0; r < kSums; r++) sums[r] = load(out + m + r * kLanes);
            for (size_t j = 0; j < count; j++) {
                const V tap = all(taps[j * taps_step]);
                for (size_t r = 0; r < kSums; r++) sums[r] += tap * load(in + m + j + r * kLanes);
            }
            for (size_t r = 0; r < kSums; r++) store(out + m + r * kLanes, sums[r]);
        }
    };
    part(std::integral_constant<size_t, 8>{});
    part(std::integral_constant<size_t, 1>{});
    for (; m < n; m++) {
        float sum = add ? out[m] : 0;
        for (size_t j = 0; j < count; j++) sum += taps[j * taps_step] * in[m + j];
        out[m] = sum;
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

// SPDX-License-Identifier: GPL-2.0-only
#include "scan/spectrum.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "source/bank.h"

namespace vrx::scan {
namespace {

// The chip's filter at 40 MS/s: noise level by distance from the middle, dB. Measured on a T3U Plus, the receivers are identical.
float slope_db(double mhz) {
    static constexpr double at[] = {0, 4, 7, 10, 13, 15, 16.5, 17.5, 18.5, 19.5, 20};
    static constexpr double db[] = {0.7, 0, 0, -0.6, -1.5, -2.9, -3.6, -4.2, -5.3, -6.7, -7.4};
    const double f = std::fabs(mhz);
    for (size_t k = 1; k < std::size(at); k++)
        if (f <= at[k]) return static_cast<float>(db[k - 1] + (db[k] - db[k - 1]) * (f - at[k - 1]) / (at[k] - at[k - 1]));
    return static_cast<float>(db[std::size(db) - 1]);
}

template <class T>
float part_of(T &values, double part) {
    const auto at = values.begin() + static_cast<std::ptrdiff_t>(part * static_cast<double>(values.size() - 1));
    std::nth_element(values.begin(), at, values.end());
    return *at;
}

float component(uint64_t word, int shift) {
    return static_cast<float>(static_cast<int32_t>(static_cast<uint32_t>(word >> shift) << 20) >> 20);
}

}  // namespace

PowerSpectrum::PowerSpectrum() {
    double energy = 0;
    for (size_t k = 0; k < kFft; k++) {
        const double turn = 2 * std::numbers::pi * static_cast<double>(k) / kFft;
        window_[k] = static_cast<float>(0.5 - 0.5 * std::cos(turn));
        energy += window_[k] * window_[k];
        cos_[k] = static_cast<float>(std::cos(turn)), sin_[k] = static_cast<float>(-std::sin(turn));
    }
    const float scale = static_cast<float>(1 / (std::sqrt(energy * kFft) * 2048));
    for (float &w : window_) w *= scale;
}

void PowerSpectrum::add(const float *i, const float *q, std::array<float, kFft> &power) {
    for (size_t k = 0; k < kFft; k++)
        for (size_t lane = 0; lane < kLanes; lane++) {
            re_[k].v[lane] = window_[k] * i[lane * kFft + k];
            im_[k].v[lane] = window_[k] * q[lane * kFft + k];
        }
    // Stockham, radix 4: four passes, the order comes out right
    Lane *re = re_.data(), *im = im_.data(), *to_re = re2_.data(), *to_im = im2_.data();
    for (size_t n = kFft, s = 1; n > 1; n /= 4, s *= 4) {
        const size_t m = n / 4;
        for (size_t p = 0; p < m; p++) {
            const size_t t1 = p * s, t2 = 2 * t1 % kFft, t3 = 3 * t1 % kFft;
            for (size_t j = 0; j < s; j++) {
                const size_t a = j + s * p, b = a + s * m, c = b + s * m, d = c + s * m, out = j + s * 4 * p;
                for (size_t l = 0; l < kLanes; l++) {
                    const float ac_r = re[a].v[l] + re[c].v[l], ac_i = im[a].v[l] + im[c].v[l];
                    const float a_c_r = re[a].v[l] - re[c].v[l], a_c_i = im[a].v[l] - im[c].v[l];
                    const float bd_r = re[b].v[l] + re[d].v[l], bd_i = im[b].v[l] + im[d].v[l];
                    const float b_d_r = re[b].v[l] - re[d].v[l], b_d_i = im[b].v[l] - im[d].v[l];
                    const float x1_r = a_c_r + b_d_i, x1_i = a_c_i - b_d_r, x3_r = a_c_r - b_d_i, x3_i = a_c_i + b_d_r;
                    const float x2_r = ac_r - bd_r, x2_i = ac_i - bd_i;
                    to_re[out].v[l] = ac_r + bd_r, to_im[out].v[l] = ac_i + bd_i;
                    to_re[out + s].v[l] = cos_[t1] * x1_r - sin_[t1] * x1_i, to_im[out + s].v[l] = cos_[t1] * x1_i + sin_[t1] * x1_r;
                    to_re[out + 2 * s].v[l] = cos_[t2] * x2_r - sin_[t2] * x2_i, to_im[out + 2 * s].v[l] = cos_[t2] * x2_i + sin_[t2] * x2_r;
                    to_re[out + 3 * s].v[l] = cos_[t3] * x3_r - sin_[t3] * x3_i, to_im[out + 3 * s].v[l] = cos_[t3] * x3_i + sin_[t3] * x3_r;
                }
            }
        }
        std::swap(re, to_re), std::swap(im, to_im);
    }
    for (size_t k = 0; k < kFft; k++) {
        float sum = 0;
        for (size_t l = 0; l < kLanes; l++) sum += re[k].v[l] * re[k].v[l] + im[k].v[l] * im[k].v[l];
        power[(k + kFft / 2) % kFft] = sum / kLanes;  // zero frequency in the middle
    }
}

void Spectrogram::measure(const uint64_t *words, size_t count, int paths, std::array<float, 2> &floor) {
    static const Cells slope = [] {
        Cells s;
        for (size_t c = 0; c < kCells; c++) s[c] = std::pow(10.f, slope_db(cell_mhz(static_cast<double>(c))) / 10);
        return s;
    }();
    const size_t n = count / kSlice;
    slices.assign(n, Cells{});
    std::vector<Cells> path(n);
    std::vector<float> in_time(n);
    std::array<float, kSlice> i, q;
    std::array<float, kFft> power;
    loudest_db = -200;
    paths = std::clamp(paths, 1, 2);
    for (int p = 0; p < paths; p++) {
        const int shift = 24 * p;
        double mean_i = 0, mean_q = 0, total = 0;
        for (size_t s = 0; s < n; s++) {
            const uint64_t *const w = words + s * kSlice;
            if (s % (kBankSamples / kSlice) == 0) {  // DC component: per bank, since there may be a gap between banks
                mean_i = mean_q = 0;
                const size_t end = std::min(kBankSamples, count - s * kSlice);
                for (size_t k = 0; k < end; k++) mean_i += component(w[k], shift), mean_q += component(w[k], shift + 12);
                mean_i /= static_cast<double>(end), mean_q /= static_cast<double>(end);
            }
            for (size_t k = 0; k < kSlice; k++)
                i[k] = component(w[k], shift) - static_cast<float>(mean_i), q[k] = component(w[k], shift + 12) - static_cast<float>(mean_q);
            transform_.add(i.data(), q.data(), power);
            for (const float v : power) total += v;
            for (size_t c = 0; c < kCells; c++) {
                const double bin = static_cast<double>(c) * kFft / kCells;
                const auto a = static_cast<size_t>(bin);
                const auto part = static_cast<float>(bin - static_cast<double>(a));
                path[s][c] = (power[a] * (1 - part) + power[std::min(a + 1, kFft - 1)] * part) / slope[c];
            }
        }
        loudest_db = std::max(loudest_db, static_cast<float>(10 * std::log10(std::max(total / static_cast<double>(std::max<size_t>(n, 1)), 1e-20))));

        // Noise: the quietest fifth of the band. If the whole step is occupied, the level can come only from adjacent steps.
        std::vector<float> across;
        for (size_t c = 6; c < kCells - 6; c++) {
            for (size_t s = 0; s < n; s++) in_time[s] = path[s][c];
            across.push_back(part_of(in_time, 0.5));
        }
        float here = part_of(across, 0.2);
        float &known = floor[static_cast<size_t>(p)];
        if (known > 0) here = std::min(here, 2 * known);
        known = std::max(here, 1e-12f);
        for (size_t s = 0; s < n; s++)
            for (size_t c = 0; c < kCells; c++) slices[s][c] += path[s][c] / (known * static_cast<float>(paths));
    }
    for (size_t c = 0; c < kCells; c++) {
        for (size_t s = 0; s < n; s++) in_time[s] = slices[s][c];
        steady[c] = n ? part_of(in_time, 0.5) : 0;
        low[c] = n ? part_of(in_time, 0.1) : 0;
    }
}

}  // namespace vrx::scan

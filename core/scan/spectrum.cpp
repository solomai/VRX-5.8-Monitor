// SPDX-License-Identifier: GPL-2.0-only
#include "scan/spectrum.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "analog/unpack.h"
#include "source/bank.h"

namespace vrx::scan {
using namespace analog::simd;
using analog::kUnpacked, analog::Received, analog::unpack, analog::Words;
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

// For each cell: the value that this part of the slices does not exceed, exactly as after sorting. Values are not negative,
// so their bits grow together with them: we look for the bits by halving, for several cells at once
Cells part_of(const std::vector<Cells> &slices, double part) {
    Cells out{};
    if (slices.empty()) return out;
    const auto needed = static_cast<int32_t>(part * static_cast<double>(slices.size() - 1)) + 1;
    static_assert(kCells % kLanes == 0);
    for (size_t c = 0; c < kCells; c += kLanes) {
        N low{}, high{};  // the answer is within them
        for (const Cells &s : slices) high = most(high, load<N>(&s[c]));
        while (any(low < high)) {
            const N middle = low + ((high - low) >> 1);
            N count{};
            for (const Cells &s : slices) count -= load<N>(&s[c]) <= middle;
            const N enough = count >= needed;
            high = enough ? middle : high, low = enough ? low : middle + 1;
        }
        store(&out[c], high);
    }
    return out;
}

// Constant part of the receivers
PowerSpectrum::Offset mean(const uint64_t *words, size_t count) {
    V ai{}, aq{}, bi{}, bq{};
    count = count / kLanes * kLanes;
    for (size_t k = 0; k < count; k += kLanes) {
        const Received x = unpack(words + k);
        ai += x.ai, aq += x.aq, bi += x.bi, bq += x.bq;
    }
    const auto one = [count](V sum) {
        float all = 0;
        for (size_t k = 0; k < kLanes; k++) all += sum[k];
        return all * kUnpacked / static_cast<float>(count);
    };
    return {one(ai), one(aq), one(bi), one(bq)};
}

// Rows of 64-bit words into columns
template <size_t n>
void to_columns(std::array<Words, n> &x) {
    if constexpr (n == 4) {
        const Words a = __builtin_shufflevector(x[0], x[1], 0, 4, 2, 6), b = __builtin_shufflevector(x[0], x[1], 1, 5, 3, 7);
        const Words c = __builtin_shufflevector(x[2], x[3], 0, 4, 2, 6), d = __builtin_shufflevector(x[2], x[3], 1, 5, 3, 7);
        x = {__builtin_shufflevector(a, c, 0, 1, 4, 5), __builtin_shufflevector(b, d, 0, 1, 4, 5), __builtin_shufflevector(a, c, 2, 3, 6, 7), __builtin_shufflevector(b, d, 2, 3, 6, 7)};
    } else {
        x = {__builtin_shufflevector(x[0], x[1], 0, 2), __builtin_shufflevector(x[0], x[1], 1, 3)};
    }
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
    const float scale = static_cast<float>(1 / (std::sqrt(energy * kFft) * 2048)) * kUnpacked;
    for (float &w : window_) w *= scale;
}

void PowerSpectrum::measure(const uint64_t *words, const Offset &offset, int paths, std::array<Power, 2> &power) {
    constexpr size_t kColumns = kLanes / 2;  // words in a register
    const V ai = all(offset[0] / kUnpacked), aq = all(offset[1] / kUnpacked), bi = all(offset[2] / kUnpacked), bq = all(offset[3] / kUnpacked);
    for (Power &p : power) p.fill(0);
    for (size_t first = 0; first < kInRow; first += kLanes) {  // so many transforms side by side
        const uint64_t *const from = words + first * kFft;
        for (size_t k = 0; k < kFft; k += kColumns) {
            std::array<Words, kColumns> low, high;
            for (size_t row = 0; row < kColumns; row++) low[row] = load<Words>(from + row * kFft + k), high[row] = load<Words>(from + (kColumns + row) * kFft + k);
            to_columns(low), to_columns(high);
            for (size_t c = 0; c < kColumns; c++) {
                const Received x = unpack(low[c], high[c]);
                const V w = all(window_[k + c]);
                in_[0].re[k + c] = (x.ai - ai) * w, in_[0].im[k + c] = (x.aq - aq) * w;
                in_[1].re[k + c] = (x.bi - bi) * w, in_[1].im[k + c] = (x.bq - bq) * w;
            }
        }
        for (size_t p = 0; p < static_cast<size_t>(paths); p++) transform(in_[p], power[p]);
    }
}

// Stockham, radix 4: four passes, the order comes out right
void PowerSpectrum::transform(Side &x, Power &power) {
    Side *from = &x, *to = &spare_;
    for (size_t n = kFft, s = 1; n > 1; n /= 4, s *= 4) {
        const size_t m = n / 4;
        const V *const re = from->re.data(), *const im = from->im.data();
        V *const to_re = to->re.data(), *const to_im = to->im.data();
        for (size_t p = 0; p < m; p++) {
            const size_t t1 = p * s, t2 = 2 * t1 % kFft, t3 = 3 * t1 % kFft;
            const V c1 = all(cos_[t1]), s1 = all(sin_[t1]), c2 = all(cos_[t2]), s2 = all(sin_[t2]), c3 = all(cos_[t3]), s3 = all(sin_[t3]);
            for (size_t j = 0; j < s; j++) {
                const size_t a = j + s * p, b = a + s * m, c = b + s * m, d = c + s * m, out = j + s * 4 * p;
                const V ar = re[a], ai = im[a], br = re[b], bi = im[b], cr = re[c], ci = im[c], dr = re[d], di = im[d];
                const V ac_r = ar + cr, ac_i = ai + ci, a_c_r = ar - cr, a_c_i = ai - ci;
                const V bd_r = br + dr, bd_i = bi + di, b_d_r = br - dr, b_d_i = bi - di;
                const V x1_r = a_c_r + b_d_i, x1_i = a_c_i - b_d_r, x3_r = a_c_r - b_d_i, x3_i = a_c_i + b_d_r;
                const V x2_r = ac_r - bd_r, x2_i = ac_i - bd_i;
                to_re[out] = ac_r + bd_r, to_im[out] = ac_i + bd_i;
                to_re[out + s] = c1 * x1_r - s1 * x1_i, to_im[out + s] = c1 * x1_i + s1 * x1_r;
                to_re[out + 2 * s] = c2 * x2_r - s2 * x2_i, to_im[out + 2 * s] = c2 * x2_i + s2 * x2_r;
                to_re[out + 3 * s] = c3 * x3_r - s3 * x3_i, to_im[out + 3 * s] = c3 * x3_i + s3 * x3_r;
            }
        }
        std::swap(from, to);
    }
    for (size_t k = 0; k < kFft; k += kLanes) {
        V squares[kLanes];
        for (size_t l = 0; l < kLanes; l++) squares[l] = from->re[k + l] * from->re[k + l] + from->im[k + l] * from->im[k + l];
        float *const out = &power[(k + kFft / 2) % kFft];  // zero frequency in the middle
        store(out, load(out) + totals(squares) / static_cast<float>(kInRow));
    }
}

void Spectrogram::measure(const uint64_t *words, size_t count, int paths, std::array<float, 2> &floor) {
    struct Cell {  // from bins of the transform, without the slope of the filter
        size_t bin;
        float here, next;
    };
    static const std::array<Cell, kCells> cells = [] {
        std::array<Cell, kCells> all;
        for (size_t c = 0; c < kCells; c++) {
            const double bin = static_cast<double>(c) * kFft / kCells, whole = std::floor(bin);
            const float slope = std::pow(10.f, slope_db(cell_mhz(static_cast<double>(c))) / 10), part = static_cast<float>(bin - whole);
            all[c] = {static_cast<size_t>(whole), (1 - part) / slope, part / slope};
        }
        return all;
    }();
    const size_t n = count / kSlice;
    slices.assign(n, Cells{});
    std::array<std::vector<Cells>, 2> path{std::vector<Cells>(n), std::vector<Cells>(n)};
    std::array<PowerSpectrum::Power, 2> power;
    std::array<double, 2> total{};
    PowerSpectrum::Offset offset{};
    paths = std::clamp(paths, 1, 2);
    for (size_t s = 0; s < n; s++) {
        const uint64_t *const w = words + s * kSlice;
        if (s % (kBankSamples / kSlice) == 0) offset = mean(w, std::min(kBankSamples, count - s * kSlice));  // per bank: there may be a gap between banks
        transform_.measure(w, offset, paths, power);
        for (size_t p = 0; p < static_cast<size_t>(paths); p++) {
            float sum = 0;
            for (const float v : power[p]) sum += v;
            total[p] += sum;
            for (size_t c = 0; c < kCells; c++) path[p][s][c] = power[p][cells[c].bin] * cells[c].here + power[p][(cells[c].bin + 1) % kFft] * cells[c].next;
        }
    }
    loudest_db = -200;
    for (size_t p = 0; p < static_cast<size_t>(paths); p++) {
        loudest_db = std::max(loudest_db, static_cast<float>(10 * std::log10(std::max(total[p] / static_cast<double>(std::max<size_t>(n, 1)), 1e-20))));

        // Noise: the quietest fifth of the band. If the whole step is occupied, the level can come only from adjacent steps.
        Cells across = part_of(path[p], 0.5);
        const auto from = across.begin() + 6, end = across.end() - 6, fifth = from + (end - from - 1) / 5;
        std::nth_element(from, fifth, end);
        float here = *fifth;
        float &known = floor[p];
        if (known > 0) here = std::min(here, 2 * known);
        known = std::max(here, 1e-12f);
        for (size_t s = 0; s < n; s++)
            for (size_t c = 0; c < kCells; c++) slices[s][c] += path[p][s][c] / (known * static_cast<float>(paths));
    }
    steady = part_of(slices, 0.5), low = part_of(slices, 0.1);
}

}  // namespace vrx::scan

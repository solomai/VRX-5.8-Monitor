// SPDX-License-Identifier: GPL-2.0-only
#include "analog/sparkles.h"

#include <algorithm>
#include <cmath>

#include "analog/front_end.h"
#include "analog/math.h"
#include "analog/simd.h"

namespace vrx::analog {
using namespace simd;
namespace {

constexpr float kNear = 0.2f;  // fraction of the carrier power: closer to zero the video is no longer visible
constexpr float kSlip = 0.6f;  // from what fraction of a turn a phase change is spurious
constexpr size_t kWide = 1;    // a speck is this many samples wider than the place where the signal is near zero
constexpr double kPhaseNoise = 0.15 * (kVideoMhz / kTurn) * (kVideoMhz / kTurn);  // 0.15 radian², as at 5 dB
constexpr auto kTurnArea = static_cast<float>(kVideoMhz);  // area of a spurious turn: sum of frequencies, MHz

// How similar video samples are at distance lag. Measured on a PAL camera.
double alike(double lag, double subcarrier_mhz) {
    lag = std::fabs(lag);
    return std::exp(-lag / 90) + 0.03 * std::cos(kTurn * subcarrier_mhz / kVideoMhz * lag) * std::exp(-lag / 25);
}

// Rows x: solutions of a·x = b for each row b, a is symmetric
void solve(std::vector<std::vector<double>> a, std::vector<std::vector<double>> &b) {
    const size_t n = a.size();
    for (size_t p = 0; p < n; p++) {
        for (size_t r = p + 1; r < n; r++) {
            const double m = a[r][p] / a[p][p];
            for (size_t c = p; c < n; c++) a[r][c] -= m * a[p][c];
            for (auto &row : b) row[r] -= m * row[p];
        }
    }
    for (auto &row : b)
        for (size_t p = n; p-- > 0;) {
            for (size_t c = p + 1; c < n; c++) row[p] -= a[p][c] * row[c];
            row[p] /= a[p][p];
        }
}

}  // namespace

void Sparkles::tune(float subcarrier_mhz) {
    if (subcarrier_mhz <= 0 || subcarrier_mhz == subcarrier_) return;
    subcarrier_ = subcarrier_mhz;
    for (size_t length = 1; length <= kLongest; length++) {
        // Each known number is a sum of frequencies from sample first to last, that is a difference of two phases. So the
        // noise of adjacent samples is correlated: the same phase enters both. The area is taken as exact: otherwise the
        // luma around would drift.
        struct Known {
            int first, last;
        };
        std::array<Known, kKnown> sums{};
        const int side = static_cast<int>(kSide), gap = static_cast<int>(length);
        for (int s = 0; s < side; s++) sums[static_cast<size_t>(s)] = {s - side, s - side}, sums[static_cast<size_t>(side + s)] = {gap + s, gap + s};
        sums.back() = {0, gap - 1};
        const auto video = [&](const Known &x, const Known &y) {
            double sum = 0;
            for (int m = x.first; m <= x.last; m++)
                for (int k = y.first; k <= y.last; k++) sum += alike(m - k, subcarrier_mhz);
            return sum;
        };
        const auto noise = [&](const Known &x, const Known &y) {
            const bool area = &x == &sums.back() || &y == &sums.back();
            return area ? 0 : kPhaseNoise * ((x.last == y.last) - (x.last == y.first - 1) - (x.first - 1 == y.last) + (x.first == y.first));
        };
        for (const bool area : {false, true}) {
            const size_t known = 2 * kSide + area;
            std::vector a(known, std::vector<double>(known)), b(length, std::vector<double>(known));
            for (size_t x = 0; x < known; x++) {
                for (size_t y = 0; y < known; y++) a[x][y] = video(sums[x], sums[y]) + noise(sums[x], sums[y]) + (x == y ? 1e-3 : 0);
                for (int g = 0; g < gap; g++) b[static_cast<size_t>(g)][x] = video(sums[x], {g, g});
            }
            solve(a, b);
            Gap &out = gaps_[length];
            if (!area) out.area.fill(0);
            for (size_t g = 0; g < length; g++)
                for (size_t x = 0; x < known; x++)
                    if (area) out.video[g][x] = static_cast<float>(b[g][x]);
                    else out.area[x] += static_cast<float>(b[g][x]);
        }
    }
}

// Whether the straight line between samples k - 1 and k comes closer to zero than the limit, a squared distance. The
// closest point is one of the ends, or it lies between them: at across / (length of the line)
template <class T>
inline auto passes_near(T a, T b, T along, T across, T limit) {
    return (a < limit) | (b < limit) | ((along < a) & (along < b) & (across * across < limit * (a + b - 2 * along)));
}

void Sparkles::demodulate(const float *i, const float *q, size_t n, float carrier, float *f) {
    repaired_ = 0;
    if (carrier <= 0) {
        for (size_t k = 0; k < n; k += kLanes) {
            const size_t at = std::min(k, n - kLanes);  // the last ones may be computed twice
            store(f + at, kMhzPerRadian * Turned(i, q, at).angle());
        }
        return;
    }
    near_.assign(n + 1, 0);
    seen_.resize(n / kPart + 1);
    const float limit = kNear * carrier;
    bool found = false;
    for (size_t part = 0; part * kPart < n; part++) {
        N near{};
        for (size_t k = part * kPart; k < std::min(n, (part + 1) * kPart); k += kLanes) {
            const size_t at = std::min(k, n - kLanes);
            const Turned turned(i, q, at);
            store(f + at, kMhzPerRadian * turned.angle());
            const auto power = [&](size_t s) { return load(i + s) * load(i + s) + load(q + s) * load(q + s); };
            near |= passes_near(power(at - 1), power(at), turned.along, turned.across, all(limit));
        }
        seen_[part] = any(near);
        if (!seen_[part]) continue;
        found = true;
        for (size_t k = part * kPart; k < std::min(n, (part + 1) * kPart); k++) {
            const float ai = i[k - 1], aq = q[k - 1], bi = i[k], bq = q[k];
            near_[k] = passes_near(ai * ai + aq * aq, bi * bi + bq * bq, ai * bi + aq * bq, ai * bq - aq * bi, limit);
        }
    }
    if (found) repair(n, f);
}

void Sparkles::repair(size_t n, float *f) {
    constexpr size_t kMargin = kSide + kWide;
    for (size_t k = kMargin; k + kMargin < n; k++) {
        if (!near_[k]) {
            if (k % kPart == 0 && !seen_[k / kPart]) k += kPart - 1;
            continue;
        }
        size_t end = k + 1;
        while (end + kMargin < n && (near_[end] || near_[end + 1])) end++;
        const size_t from = k - kWide, length = end + kWide - from;
        k = end;
        if (length > kLongest) continue;
        repaired_++;
        std::array<float, kKnown> known;
        float mean = 0;
        for (size_t s = 0; s < kSide; s++) known[s] = f[from - kSide + s], known[kSide + s] = f[from + length + s];
        for (size_t s = 0; s < 2 * kSide; s++) mean += known[s] / (2 * kSide);
        for (size_t s = 0; s < 2 * kSide; s++) known[s] -= mean;
        const Gap &gap = gaps_[length];
        float area = 0, expected = 0;
        for (size_t g = 0; g < length; g++) area += f[from + g] - mean;
        for (size_t s = 0; s < 2 * kSide; s++) expected += gap.area[s] * known[s];
        const float extra = (area - expected) / kTurnArea;
        known[2 * kSide] = std::fabs(extra) < kSlip ? area : area - std::copysign(kTurnArea, extra);
        for (size_t g = 0; g < length; g++) {
            float v = mean;
            for (size_t s = 0; s < kKnown; s++) v += gap.video[g][s] * known[s];
            f[from + g] = v;
        }
    }
}

}  // namespace vrx::analog

// SPDX-License-Identifier: GPL-2.0-only
#include "analog/carrier.h"

#include <algorithm>
#include <cmath>

#include "analog/front_end.h"
#include "analog/math.h"
#include "analog/simd.h"

namespace vrx::analog {
using namespace simd;
namespace {

constexpr float kStepMhz = 0.5f;
constexpr int kUnit = 64;  // log-probabilities are whole numbers of 1 / kUnit
// Transition cost: to the adjacent frequency and to any other
constexpr int16_t kDrift = 2 * kUnit, kJump = 9 * kUnit;
constexpr float kMost = 10000;  // together with the previous lines it still fits 16 bits
constexpr auto kScale = static_cast<float>(kVideoMhz / kTurn);

void plain(const float *i, const float *q, size_t n, float *out) {  // out[k] from samples k and k - 1
    for (size_t k = 0; k < n; k++) {
        const float *const a = i + k, *const b = q + k;
        out[k] = kScale * fast_atan2(b[0] * a[-1] - a[0] * b[-1], a[0] * a[-1] + b[0] * b[-1]);
    }
}

using Four = float __attribute__((vector_size(16)));
using Turns = uint32_t __attribute__((vector_size(16)));  // 2³² per turn

// The path has one frequency for four samples. Smoothed over five of them, each sample is a sum of what the previous step,
// its own and the next one give. mhz: this frequency, phase: its sum from the beginning of the step
struct Smooth {
    static constexpr int kMost = 12;
    struct Part {
        Four mhz;
        Turns phase;
    };
    std::array<std::array<Part, 2 * kMost + 1>, 3> parts;
    Smooth() {
        constexpr int kShare[3][4] = {{3, 1, 0, 0}, {6, 8, 8, 6}, {0, 0, 1, 3}};  // of 9
        for (size_t from = 0; from < 3; from++)
            for (int f = -kMost; f <= kMost; f++) {
                Part &part = parts[from][static_cast<size_t>(f + kMost)];
                for (size_t k = 0, sum = 0; k < 4; k++) {
                    sum += static_cast<size_t>(kShare[from][k]);
                    part.mhz[k] = kStepMhz * static_cast<float>(f * kShare[from][k]) / 9;
                    part.phase[k] = static_cast<uint32_t>(std::llround(4294967296.0 / kVideoMhz * kStepMhz * f * static_cast<double>(sum) / 9));
                }
            }
    }
    const Part &of(size_t from, int f) const { return parts[from][static_cast<size_t>(f + kMost)]; }
};
const Smooth kSmooth;

// Two filters at once, symmetric: the samples at the same distance from the middle are added first.
// n is rounded up to four registers
template <size_t kTaps>
void two_bands(const float *in, const std::array<float, kTaps> &a, const std::array<float, kTaps> &b, float *out_a, float *out_b, size_t n) {
    constexpr size_t kSums = 4, kHalf = kTaps / 2;
    for (size_t m = 0; m < n; m += kSums * kLanes) {
        const V am = all(a[kHalf]), bm = all(b[kHalf]);
        V sa[kSums], sb[kSums];
        for (size_t r = 0; r < kSums; r++) {
            const V x = load(in + m + kHalf + r * kLanes);
            sa[r] = am * x, sb[r] = bm * x;
        }
        for (size_t j = 0; j < kHalf; j++) {
            const V at = all(a[j]), bt = all(b[j]);
            for (size_t r = 0; r < kSums; r++) {
                const V x = load(in + m + j + r * kLanes) + load(in + m + kTaps - 1 - j + r * kLanes);
                sa[r] += at * x, sb[r] += bt * x;
            }
        }
        for (size_t r = 0; r < kSums; r++) store(out_a + m + r * kLanes, sa[r]), store(out_b + m + r * kLanes, sb[r]);
    }
}

}  // namespace

CarrierFollower::CarrierFollower() {
    for (size_t j = 0; j < kStep; j++)
        for (size_t f = 0; f < kReach; f++) {
            const double a = kTurn * static_cast<double>(kStepMhz) * static_cast<double>(f) / kVideoMhz * (static_cast<double>(j) + 0.5);
            cos_[j][f] = static_cast<float>(std::cos(a)), sin_[j][f] = static_cast<float>(std::sin(a));
        }
    cut();
}

void CarrierFollower::cut() {
    i_.assign(kKeep, 0), q_.assign(kKeep, 0);
    followed_ = false;
}

void CarrierFollower::shape(const Known &known) {
    // The weaker the signal, the narrower the luma band: a softer picture is better than solid specks
    const float snr = 10 * std::log10(std::max(known.carrier, 1e-9f) / std::max(known.noise, 1e-9f));
    const float band = std::clamp(1.1f + (snr + 1) * 0.13f, 1.1f, 2.2f);
    if (shaped_subcarrier_ == known.subcarrier_mhz && std::fabs(band - shaped_band_) < 0.1f) return;
    shaped_subcarrier_ = known.subcarrier_mhz, shaped_band_ = band;
    const auto luma = low_pass(kTaps, band / kVideoMhz, 2), colour = low_pass(kTaps, 0.9 / kVideoMhz, 2);
    const double carrier = known.subcarrier_mhz > 0 ? known.subcarrier_mhz : 4;
    for (size_t j = 0; j < kTaps; j++) {
        luma_taps_[j] = luma[j];
        colour_taps_[j] = colour[j] * static_cast<float>(2 * std::cos(kTurn * carrier / kVideoMhz * (static_cast<double>(j) - kTaps / 2)));
    }
}

// Spectrum around every step from the first one and extension of all paths
void CarrierFollower::spectrum(const Known &known, size_t first) {
    constexpr size_t kFloats = (kReach + kLanes - 1) / kLanes, kWhole = kSide / (2 * kLanes);  // registers per side
    const size_t steps = i_.size() / kStep;
    scores_.resize(steps);
    const bool has_line = known.line > 1200 && known.line < 1350;
    const auto back = static_cast<size_t>(std::lround(known.line / kStep));
    // The log-probability of a tone grows as 2A|S|/σ². Adjacent windows overlap, so we divide.
    const V gain = all(std::min(2 * std::sqrt(std::max(known.carrier, 0.f)) / std::max(known.noise, 1e-6f), 1e6f) / 2 * kUnit);

    S up[kWhole], down[kWhole];
    for (size_t r = 0; r < kWhole; r++) up[r] = load<S>(&score_.all[r * 2 * kLanes]), down[r] = load<S>(&score_.all[kSide + r * 2 * kLanes]);
    S only_first = all16(-32768);
    only_first[0] = 32767;

    constexpr size_t kGroup = 64;
    alignas(32) std::array<std::array<Four, 4>, kGroup> pairs;
    for (size_t s = first; s < steps;) {
        // The samples at the same distance from the middle of the window: their sum and difference. Then one multiplication
        // serves two samples and two frequencies, f and -f
        const size_t group = std::min(kGroup, steps - s);
        for (size_t g = 0; g < group; g++) {
            const float *const i = i_.data() + (s + g) * kStep, *const q = q_.data() + (s + g) * kStep;
            const Four i0 = load<Four>(i - 4), q0 = load<Four>(q - 4), i1 = load<Four>(i), q1 = load<Four>(q);
            const Four ib = __builtin_shufflevector(i0, i0, 3, 2, 1, 0), qb = __builtin_shufflevector(q0, q0, 3, 2, 1, 0);
            pairs[g] = {i1 + ib, q1 + qb, i1 - ib, q1 - qb};
        }
        for (size_t g = 0; g < group; g++, s++, at_++) {
            const float *const pair = reinterpret_cast<const float *>(&pairs[g]);
            V a[kFloats] = {}, b[kFloats] = {}, c[kFloats] = {}, d[kFloats] = {};
            for (size_t j = 0; j < kStep; j++) {
                const V si = all(pair[j]), sq = all(pair[4 + j]), di = all(pair[8 + j]), dq = all(pair[12 + j]);
                for (size_t r = 0; r < kFloats; r++) {
                    const V cos = load(&cos_[j][r * kLanes]), sin = load(&sin_[j][r * kLanes]);
                    a[r] += si * cos, b[r] += dq * sin, c[r] += sq * cos, d[r] += di * sin;
                }
            }
            V above[4] = {}, below[4] = {};
            for (size_t r = 0; r < kFloats; r++) {
                const auto level = [&](V re, V im) { return least(rough_root(re * re + im * im) * gain, all(kMost)); };
                above[r] = level(a[r] + b[r], c[r] - d[r]), below[r] = level(a[r] - b[r], c[r] + d[r]);
            }
            Levels &mine = above_[at_ % kRing];
            const Levels &before = above_[(at_ + kRing - back) % kRing];
            S top = all16(-32768);
            for (size_t r = 0; r < kWhole; r++) top = most(top, most(up[r], down[r]));
            top = highest(top);
            for (size_t r = 0; r < kWhole; r++) up[r] -= top, down[r] -= top;
            for (size_t r = 0; r < kWhole; r++) store(&scores_[s].all[r * 2 * kLanes], up[r]), store(&scores_[s].all[kSide + r * 2 * kLanes], down[r]);
            // The best neighbor of each frequency. That of zero on the other side is the first one further from it
            S near_up[kWhole], near_down[kWhole];
            const S none = all16(-30000);
            for (size_t r = 0; r < kWhole; r++) {
                const bool last = r + 1 == kWhole;
                near_up[r] = most(next(up[r], last ? none : up[r + 1 - last]), previous(r ? up[r - (r > 0)] : none, up[r]));
                near_down[r] = most(next(down[r], last ? none : down[r + 1 - last]), previous(r ? down[r - (r > 0)] : none, down[r]));
            }
            const S other = least(near_down[0], only_first);
            near_down[0] = most(near_down[0], least(near_up[0], only_first));
            near_up[0] = most(near_up[0], other);
            for (size_t r = 0; r < kWhole; r++) {
                const auto extend = [&](S &side, S near, V low, V high, size_t place) {
                    S level = narrow(low, high);
                    if (has_line) {  // adjacent lines are almost identical, while their noise differs
                        const S own = level, then = load<S>(&before.all[place]);
                        level = own + (then >> 1);
                        store(&mine.all[place], S((own + then) >> 1));
                    } else {
                        store(&mine.all[place], level);
                    }
                    side = most(most(side, S(near - kDrift)), all16(-kJump)) + level;
                };
                extend(up[r], near_up[r], above[2 * r], above[2 * r + 1], r * 2 * kLanes);
                extend(down[r], near_down[r], below[2 * r], below[2 * r + 1], kSide + r * 2 * kLanes);
            }
        }
    }
    for (size_t r = 0; r < kWhole; r++) store(&score_.all[r * 2 * kLanes], up[r]), store(&score_.all[kSide + r * 2 * kLanes], down[r]);
}

// Back along the best path. The last steps may still change, but they are not in the output: that is what kDelay is for.
void CarrierFollower::path() {
    const auto best = [](const Levels &levels) {
        const auto at = static_cast<int>(std::max_element(levels.all.begin(), levels.all.end()) - levels.all.begin());
        return at < static_cast<int>(kSide) ? at : static_cast<int>(kSide) - at;
    };
    track_.resize(scores_.size());
    int f = best(score_);
    for (size_t s = scores_.size(); s-- > 1;) {
        track_[s] = static_cast<int8_t>(f);
        const Levels &from = scores_[s];
        const int down = from.at(f - 1), up = from.at(f + 1), stay = from.at(f), near = std::max(down, up) - kDrift;
        // Most often nothing changes. With a jump here the CPU guesses that and does not wait for the previous step
        if (std::max(near, stay) < -kJump) [[unlikely]] f = best(from);
        else if (near > stay) [[unlikely]] f += down >= up ? -1 : 1;
    }
    track_[0] = static_cast<int8_t>(f);
}

// Shifts the carrier to zero, keeps two narrow bands and demodulates them. Samples kDelay … kDelay + n
void CarrierFollower::follow(size_t n, float floor, float *out) {
    // The first output needs samples from kDelay - 1 - kTaps / 2. They are taken in whole steps, a window ends at its own
    // step, while the frequency belongs to its middle: step s is the samples from 4s - 2
    constexpr size_t kFirst = 12, kStart = kFirst * kStep - kStep / 2, kHead = 48;
    constexpr size_t kLead = kDelay - 1 - kTaps / 2 - kStart, kMargin = 4 * kLanes;
    static_assert(kLead + 1 + kTaps + kMargin <= kHead + kMargin && kHead % kStep == 0);
    alignas(32) std::array<float, kHead + kPart + kMargin> i, q, mhz;
    alignas(32) std::array<uint32_t, kPart + kMargin> phases;
    alignas(32) std::array<float, kPart + kMargin + 1> fi, fq, ci, cq, chroma;
    alignas(32) std::array<float, kPart + kMargin> video;
    Turns phase{};
    size_t s = kFirst;
    const auto shift = [&](size_t to, size_t count) {  // the next samples into i, q
        const float *const zi = i_.data() + s * kStep - kStep / 2, *const zq = q_.data() + s * kStep - kStep / 2;
        for (size_t k = 0; k < count; k += kStep, s++) {
            const auto &a = kSmooth.of(0, track_[s - 1]), &b = kSmooth.of(1, track_[s]), &c = kSmooth.of(2, track_[s + 1]);
            store(&mhz[to + k], Four(a.mhz + b.mhz + c.mhz));
            phase += a.phase + b.phase + c.phase;
            store(&phases[k], phase);
            phase = __builtin_shufflevector(phase, phase, 3, 3, 3, 3);
        }
        for (size_t k = 0; k < count; k++) {
            float c, t;
            turn_to(phases[k], c, t);
            i[to + k] = zi[k] * c + zq[k] * t;
            q[to + k] = zq[k] * c - zi[k] * t;
        }
    };
    const auto filter = [&](size_t from, size_t to, size_t count) {
        two_bands(&i[from], luma_taps_, colour_taps_, &fi[to], &ci[to], count);
        two_bands(&q[from], luma_taps_, colour_taps_, &fq[to], &cq[to], count);
        // Color only slightly rocks the phase around the carrier, so it shows up as a component across it. This is linear: no phase breaks.
        for (size_t k = to; k < to + count; k++) chroma[k] = (cq[k] * fi[k] - ci[k] * fq[k]) / std::max(fi[k] * fi[k] + fq[k] * fq[k], floor);
    };
    shift(0, kHead);
    filter(kLead, 0, 1);
    for (size_t at = 0; at < n; at += kPart) {
        const size_t part = std::min(kPart, n - at);
        shift(kHead, part);
        filter(kLead + 1, 1, part);
        plain(&fi[1], &fq[1], part, video.data());
        const float *const middle = &mhz[kDelay - kStart];
        for (size_t k = 0; k < part; k++) out[at + k] = std::clamp(video[k], -4.f, 4.f) + kScale * (chroma[k + 1] - chroma[k]) + middle[k];
        fi[0] = fi[part], fq[0] = fq[part], chroma[0] = chroma[part];
        for (auto *rail : {&i, &q, &mhz}) std::copy_n(rail->begin() + part, kHead, rail->begin());
    }
}

void CarrierFollower::process(const Iq &z, const Known &known, bool active, bool repair, std::vector<float> &out) {
    const size_t n = z.size(), all = kKeep + n;
    i_.resize(all), q_.resize(all);
    std::copy(z.i.begin(), z.i.end(), i_.begin() + kKeep);
    std::copy(z.q.begin(), z.q.end(), q_.begin() + kKeep);
    out.resize(n);
    if (!active) {
        constexpr size_t kEdge = Sparkles::kEdge;
        const float *const i = i_.data() + kDelay - kEdge, *const q = q_.data() + kDelay - kEdge;
        video_.resize(n + 2 * kEdge);
        plain(i, q, video_.size(), video_.data());
        sparkles_.tune(known.subcarrier_mhz);
        if (repair) sparkles_.repair(i, q, video_.size(), known.carrier, video_.data());
        std::copy_n(video_.begin() + kEdge, n, out.begin());
        followed_ = false;
    } else {
        shape(known);
        if (!followed_) {  // the mode has just turned on: start the path from the samples that are still kept
            above_.assign(kRing, {});
            score_ = {};
        }
        spectrum(known, followed_ ? kKeep / kStep : 1);
        followed_ = true;
        path();
        follow(n, 0.35f * known.carrier, out.data());
        std::copy(scores_.end() - kKeep / kStep, scores_.end(), scores_.begin());
    }
    std::copy(i_.end() - kKeep, i_.end(), i_.begin());
    std::copy(q_.end() - kKeep, q_.end(), q_.begin());
}

}  // namespace vrx::analog

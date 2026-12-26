// SPDX-License-Identifier: GPL-2.0-only
#include "analog/carrier.h"

#include <algorithm>
#include <cmath>

#include "analog/front_end.h"
#include "analog/math.h"

namespace vrx::analog {
namespace {

constexpr float kFirstMhz = -6, kBinMhz = 0.5f;
// Transition cost in units of log-probability: to the adjacent frequency and to any other
constexpr float kDrift = 2, kJump = 9;
constexpr float kAbove = 0.5f;  // weight of the previous lines

void plain(const float *i, const float *q, size_t n, float *out) {  // out[k] from samples k and k - 1
    constexpr auto kScale = static_cast<float>(kVideoMhz / kTurn);
    for (size_t k = 0; k < n; k++) {
        const float *const a = i + k, *const b = q + k;
        out[k] = kScale * fast_atan2(b[0] * a[-1] - a[0] * b[-1], a[0] * a[-1] + b[0] * b[-1]);
    }
}

}  // namespace

CarrierFollower::CarrierFollower() {
    for (size_t j = 0; j <= kStep; j++)
        for (size_t b = 0; b < kBins; b++) {
            const double a = kTurn * (kFirstMhz + kBinMhz * static_cast<double>(b)) / kVideoMhz * static_cast<double>(j);
            turn_re_[j][b] = static_cast<float>(std::cos(a)), turn_im_[j][b] = static_cast<float>(std::sin(a));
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

// Spectrum of the new samples and extension of all paths
void CarrierFollower::spectrum(const Known &known, size_t first) {
    steps_.resize(i_.size() / kStep);
    const bool has_line = known.line > 1200 && known.line < 1350;
    const auto back = static_cast<size_t>(std::lround(known.line / kStep));
    // The log-probability of a tone grows as 2A|S|/σ². Adjacent windows overlap, so we divide.
    const float gain = std::min(2 * std::sqrt(std::max(known.carrier, 0.f)) / std::max(known.noise, 1e-6f), 1e6f) * kStep / kWindow;
    for (size_t s = first; s < steps_.size(); s++, at_++) {
        const float *const i = i_.data() + s * kStep, *const q = q_.data() + s * kStep;
        Bins level;
        for (size_t b = 0; b < kBins; b++) {
            // Four new samples rotated to the phase of the last one, and half a window from the previous step
            float re = i[3], im = q[3];
            for (size_t j = 1; j < kStep; j++) {
                const float c = turn_re_[j][b], t = turn_im_[j][b];
                re += i[3 - j] * c - q[3 - j] * t, im += i[3 - j] * t + q[3 - j] * c;
            }
            const float c = turn_re_[kStep][b], t = turn_im_[kStep][b];
            const float wr = re + re_[b] * c - im_[b] * t, wi = im + re_[b] * t + im_[b] * c;
            re_[b] = re, im_[b] = im;
            level[b] = std::sqrt(wr * wr + wi * wi) * gain;
        }
        Bins &mine = above_[at_ % kRing];
        if (has_line) {  // adjacent lines are almost identical, while their noise differs
            const Bins &before = above_[(at_ + kRing - back) % kRing];
            for (size_t b = 0; b < kBins; b++) {
                const float own = level[b];
                level[b] = own + kAbove * before[b];
                mine[b] = 0.5f * (own + before[b]);
            }
        } else {
            mine = level;
        }
        float top = score_[0];
        for (size_t b = 1; b < kBins; b++) top = std::max(top, score_[b]);
        int32_t best = 0;
        for (size_t b = 0; b < kBins; b++) best = std::max(best, score_[b] == top ? static_cast<int32_t>(b) : 0);
        const float jump = top - kJump;
        std::array<float, kBins + 2> before;
        before.front() = before.back() = -1e9f;
        std::copy(score_.begin(), score_.end(), before.begin() + 1);
        std::array<int32_t, kBins> from;
        for (size_t b = 0; b < kBins; b++) {
            const auto here = static_cast<int32_t>(b);
            float v = before[b + 1];
            int32_t f = here;
            const float down = before[b] - kDrift, up = before[b + 2] - kDrift;
            f = down > v ? here - 1 : f, v = down > v ? down : v;
            f = up > v ? here + 1 : f, v = up > v ? up : v;
            f = jump > v ? best : f, v = jump > v ? jump : v;
            from[b] = f;
            score_[b] = v - top + level[b];
        }
        for (size_t b = 0; b < kBins; b++) steps_[s].from[b] = static_cast<uint8_t>(from[b]);
    }
}

// Back along the best path. The last steps may still change, but they are not in the output: that is what kDelay is for.
void CarrierFollower::path() {
    track_.resize(i_.size());
    auto b = static_cast<size_t>(std::max_element(score_.begin(), score_.end()) - score_.begin());
    const auto mhz = [](size_t bin) { return kFirstMhz + kBinMhz * static_cast<float>(static_cast<int>(bin)); };
    std::fill(track_.end() - kWindow, track_.end(), mhz(b));
    for (size_t s = steps_.size(); s-- > 1;) {
        // A window ends at its own step, while the frequency belongs to its middle
        std::fill_n(track_.data() + s * kStep - kStep / 2, kStep, mhz(b));
        b = steps_[s].from[b];
    }
    std::fill_n(track_.data(), kStep / 2, track_[kStep / 2]);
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
            re_.fill(0), im_.fill(0), score_.fill(0);
        }
        spectrum(known, followed_ ? kKeep / kStep : 0);
        followed_ = true;
        path();
        ri_.resize(all), rq_.resize(all);
        // Slightly smoothed steps, then the phase in turns
        fi_.assign(all, 0);
        for (size_t k = 2; k + 2 < all; k++)
            fi_[k] = (track_[k - 2] + track_[k + 2] + 2 * (track_[k - 1] + track_[k + 1]) + 3 * track_[k]) / 9;
        track_ = fi_;
        uint32_t phase = 0;
        phase_.resize(all);
        for (size_t k = 0; k < all; k++) {
            phase += static_cast<uint32_t>(static_cast<int32_t>(track_[k] * static_cast<float>(4294967296.0 / kVideoMhz)));
            phase_[k] = phase;
        }
        for (size_t k = 0; k < all; k++) {
            float c, s;
            turn_to(phase_[k], c, s);
            ri_[k] = i_[k] * c + q_[k] * s;
            rq_[k] = q_[k] * c - i_[k] * s;
        }
        const size_t from = kDelay - 1 - kTaps / 2;
        const auto filter = [&](const std::array<float, kTaps> &taps, std::vector<float> &fi, std::vector<float> &fq) {
            fi.assign(n + 1, 0), fq.assign(n + 1, 0);
            constexpr size_t kPart = 512;
            for (size_t at = 0; at <= n; at += kPart) {
                const size_t part = std::min(kPart, n + 1 - at);
                convolve(ri_.data() + from + at, taps.data(), kTaps, 1, fi.data() + at, part);
                convolve(rq_.data() + from + at, taps.data(), kTaps, 1, fq.data() + at, part);
            }
        };
        filter(luma_taps_, fi_, fq_);
        filter(colour_taps_, ci_, cq_);
        plain(fi_.data() + 1, fq_.data() + 1, n, out.data());
        // Color only slightly rocks the phase around the carrier, so it shows up as a component across it. This is linear: no phase breaks.
        chroma_.resize(n + 1);
        const float floor = 0.35f * known.carrier;
        for (size_t k = 0; k <= n; k++) chroma_[k] = (cq_[k] * fi_[k] - ci_[k] * fq_[k]) / std::max(fi_[k] * fi_[k] + fq_[k] * fq_[k], floor);
        constexpr auto kScale = static_cast<float>(kVideoMhz / kTurn);
        for (size_t k = 0; k < n; k++) out[k] = std::clamp(out[k], -4.f, 4.f) + kScale * (chroma_[k + 1] - chroma_[k]);
        for (size_t k = 0; k < n; k++) out[k] += track_[kDelay + k];
        std::copy(steps_.end() - kKeep / kStep, steps_.end(), steps_.begin());
    }
    std::copy(i_.end() - kKeep, i_.end(), i_.begin());
    std::copy(q_.end() - kKeep, q_.end(), q_.begin());
}

}  // namespace vrx::analog

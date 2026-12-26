// SPDX-License-Identifier: GPL-2.0-only
#include "analog/colour.h"

#include <algorithm>
#include <cmath>

#include "analog/math.h"

namespace vrx::analog {
namespace {

constexpr int kBandTaps = 21, kLowTaps = 17;

// Sample out[k] corresponds to in[k]
void fir(const float *in, const std::vector<float> &taps, float *out, int n) {
    std::fill(out, out + n, 0.f);
    convolve(in - taps.size() / 2, taps.data(), taps.size(), 1, out, static_cast<size_t>(n));
}

}  // namespace

void Colour::start(const Standard &s) {
    standard_ = &s;
    const double cycle = s.subcarrier_mhz / kGridMhz;
    band_taps_ = low_pass(kBandTaps, 1.5 / kGridMhz, 2.5);
    for (int j = 0; j < kBandTaps; j++)
        band_taps_[static_cast<size_t>(j)] *= static_cast<float>(2 * std::cos(kTurn * cycle * (j - kBandTaps / 2)));
    low_taps_ = low_pass(kLowTaps, 1.1 / kGridMhz, 2.5);
    for (size_t k = 0; k < cos_.size(); k++) {
        cos_[k] = static_cast<float>(std::cos(kTurn * cycle * static_cast<double>(k)));
        sin_[k] = static_cast<float>(std::sin(kTurn * cycle * static_cast<double>(k)));
    }
    // Burst = a·cos + b·sin + level. Plain correlation is off by 2°, because the window holds a non-integer number of periods,
    // so the coefficients come from least squares.
    burst_from_ = static_cast<size_t>(std::lround(s.burst_us * kGridMhz)) + 4;  // middle of the burst
    double mc = 0, ms = 0, cc = 0, cs = 0, ss = 0;
    for (size_t k = 0; k < kBurst; k++) mc += cos_[burst_from_ + k] / double{kBurst}, ms += sin_[burst_from_ + k] / double{kBurst};
    for (size_t k = 0; k < kBurst; k++) {
        const double c = cos_[burst_from_ + k] - mc, q = sin_[burst_from_ + k] - ms;
        cc += c * c, cs += c * q, ss += q * q;
    }
    for (size_t k = 0; k < kBurst; k++) {
        const double c = cos_[burst_from_ + k] - mc, q = sin_[burst_from_ + k] - ms, d = cc * ss - cs * cs;
        burst_re_[k] = static_cast<float>((ss * c - cs * q) / d), burst_im_[k] = static_cast<float>((cs * c - cc * q) / d);
    }
    turns_ = std::fmod(cycle * s.samples, 1.0);
    carried_ = 0;
    forget();
    on_ = false;
    last_number_ = -10;
}

void Colour::forget() {
    drift_ = 0;
    p_phase_ = 0.1, p_both_ = 0, p_drift_ = 1e-4;
    seen_ = 0, dark_ = 0;
    bursts_ = {};
    spread_ = size_ = 0;
}

void Colour::add(GridLine &line, bool visible) {
    carried_ = std::fmod(carried_ + turns_ + drift_, 1.0);
    const auto turned = [this](double by) {
        const double a = kTurn * (carried_ + by);
        return C(static_cast<float>(std::cos(a)), static_cast<float>(std::sin(a)));
    };
    const auto parity = static_cast<size_t>(line.number & 1);
    C ahead = turned(0);
    p_phase_ += 2 * p_both_ + p_drift_ + 1e-5;  // the line sits on the grid to within ~1 ns, that is 0.003 of a turn
    p_both_ += p_drift_;
    p_drift_ += 1e-12;

    if (visible && !line.torn) {
        const float *const x = line.x.data() + kPad;
        fir(x + standard_->active - 12, band_taps_, line.band.data() + kPad + standard_->active - 12, kWidth + 24);
        float re = 0, im = 0;
        for (size_t k = 0; k < kBurst; k++) re += x[burst_from_ + k] * burst_re_[k], im += x[burst_from_ + k] * burst_im_[k];
        C burst = C(re, im) * std::conj(ahead);
        C &mean = bursts_[parity];
        seen_++;
        if (std::norm(mean) > 1) {
            // Phase error in turns. How far to trust it is decided by a Kalman filter: after skipped lines the phase
            // is uncertain and is taken from the burst, while a drift that is already well known will not change from one burst.
            const double off = std::arg(burst * std::conj(mean)) / kTurn;
            const double noise = spread_ / (2 * std::norm(mean) * kTurn * kTurn) + 1e-7;
            const double sum = p_phase_ + noise, phase_gain = p_phase_ / sum, drift_gain = p_both_ / sum;
            carried_ += phase_gain * off;
            drift_ = std::clamp(drift_ + drift_gain * off, -0.03, 0.03);
            p_drift_ -= drift_gain * p_both_;
            p_both_ -= phase_gain * p_both_;
            p_phase_ -= phase_gain * p_phase_;
            burst *= turned(-carried_ - phase_gain * off);
            ahead = turned(0);
        }
        const C off = burst - mean;
        spread_ += 0.02f * (std::min(std::norm(off), 10 * spread_ + 1) - spread_);  // one broken line does not destroy the confidence
        mean += std::max(0.03f, 1 / static_cast<float>(seen_ / 2 + 1)) * off;
    }

    // The filter trusts a false drift and will not correct itself: without color we start over
    constexpr int kDarkLines = 200;
    if (visible && !line.torn && (dark_ = on_ ? 0 : dark_ + 1) > kDarkLines) forget();

    // Reference phase, the U axis. NTSC: burst at -U. PAL: at ±135°, the sign alternates together with the sign of V
    C reference;
    if (!standard_->pal) {
        reference = (bursts_[0] + bursts_[1]) * C(0, -0.5f);
        line.v_sign = 1;
    } else {
        const C plus = std::polar(1.f, static_cast<float>(-kTurn / 8)), minus = std::polar(1.f, static_cast<float>(-3 * kTurn / 8));
        const C even = (bursts_[0] * plus + bursts_[1] * minus) * 0.5f, odd = (bursts_[0] * minus + bursts_[1] * plus) * 0.5f;
        const bool even_plus = std::norm(even) > std::norm(odd);
        reference = even_plus ? even : odd;
        line.v_sign = even_plus == (parity == 0) ? 1.f : -1.f;
    }
    size_ = std::abs(reference);
    const float noise = std::sqrt(spread_);
    on_ = size_ > (on_ ? 0.15f : 0.25f) * standard_->burst_ire && size_ > (on_ ? 0.35f : 0.5f) * noise;
    line.phase = size_ > 0 ? reference / size_ * ahead : ahead;
}

void Colour::split(const GridLine &line, const GridLine *above, const GridLine *below, bool comb, Yuv &out) {
    const float *const x = line.x.data() + kPad + standard_->active;
    if (!on_) {
        std::copy_n(x, kWidth, out.y.begin());
        out.u.fill(0), out.v.fill(0);
        noise_ = 0;
        last_number_ = -10;
        return;
    }
    constexpr int kEdge = kLowTaps / 2, kSpan = kWidth + 2 * kEdge;
    std::array<float, kSpan> chroma;
    const float *const b = line.band.data() + kPad + standard_->active - kEdge;
    std::copy_n(b, kSpan, chroma.begin());

    if (comb && (above || below)) {
        // In the adjacent line color has the opposite sign and luma the same. The neighbor that is more similar gets more weight.
        const float *const up = (above ? above : below)->band.data() + kPad + standard_->active - kEdge;
        const float *const down = (below ? below : above)->band.data() + kPad + standard_->active - kEdge;
        std::array<float, kSpan + 8> du{}, dd{};
        for (int k = 0; k < kSpan; k++) {
            const auto at = static_cast<size_t>(k + 4);
            du[at] = std::min(std::fabs(b[k] + up[k]), std::fabs(b[k] - up[k]));
            dd[at] = std::min(std::fabs(b[k] + down[k]), std::fabs(b[k] - down[k]));
        }
        for (int k = 0; k < kSpan; k++) {
            float u = 1, d = 1;  // IRE: on flat areas both neighbors are equally good
            for (int j = 0; j < 9; j++) u += du[static_cast<size_t>(k + j)], d += dd[static_cast<size_t>(k + j)];
            const float neighbour = (d * d * up[k] + u * u * down[k]) / (u * u + d * d);
            chroma[static_cast<size_t>(k)] = 0.5f * (b[k] - neighbour);
        }
    }
    for (int k = 0; k < kWidth; k++) out.y[static_cast<size_t>(k)] = x[k] - chroma[static_cast<size_t>(k + kEdge)];

    // Synchronous detector: (V - jU) rotated to the phase of the line
    std::array<float, kSpan> re, im;
    const float *const c = cos_.data() + standard_->active - kEdge, *const s = sin_.data() + standard_->active - kEdge;
    for (size_t k = 0; k < kSpan; k++) re[k] = chroma[k] * c[k], im[k] = -chroma[k] * s[k];
    std::array<float, kWidth> i, q;
    fir(re.data() + kEdge, low_taps_, i.data(), kWidth);
    fir(im.data() + kEdge, low_taps_, q.data(), kWidth);
    const float gain = 2 * std::clamp(standard_->burst_ire / std::max(size_, 1e-3f), 0.4f, 3.f);
    // The burst is averaged four times longer than the color filter passes; adjacent lines reduce the noise
    noise_ = 0.5f * gain * std::sqrt(spread_) * (comb ? 1.2f : 1.4f);
    const float pr = line.phase.real() * gain, pi = line.phase.imag() * gain, sign = line.v_sign;
    for (size_t k = 0; k < kWidth; k++) {
        out.v[k] = (i[k] * pr + q[k] * pi) * sign;
        out.u[k] = i[k] * pi - q[k] * pr;
    }
    if (standard_->pal) {  // the phase error in adjacent lines is opposite: the average removes it
        const bool follows = last_number_ == line.number - 1;
        for (size_t k = 0; k < kWidth; k++) {
            const float u = out.u[k], v = out.v[k];
            out.u[k] = follows ? 0.5f * (u + last_.u[k]) : u, out.v[k] = follows ? 0.5f * (v + last_.v[k]) : v;
            last_.u[k] = u, last_.v[k] = v;
        }
        last_number_ = line.number;
    }
}

}  // namespace vrx::analog

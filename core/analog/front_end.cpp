// SPDX-License-Identifier: GPL-2.0-only
#include "analog/front_end.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "analog/math.h"
#include "source/bank.h"

namespace vrx::analog {
namespace {

// Half of the channel band. Peak white (+4 MHz) together with the color subcarrier (4.43 MHz) still passes.
constexpr double kHalfBandMhz = 9;
constexpr size_t kBlock = 512;  // at a time, to stay in cache
// Below this there is no picture anymore: carrier to noise. The narrow band of the weak signal mode sees deeper.
constexpr float kGone = 1.4f, kGoneWeak = 0.3f;

inline float component(uint64_t w, int shift) {  // 12 bits, signed
    return static_cast<float>(static_cast<int32_t>(static_cast<uint32_t>(w >> shift) << 20) >> 20);
}

// Frequency shift: the reference oscillation in parts, to get by with multiplications
void rotate(float *i, float *q, size_t count, double turns, double step) {
    constexpr size_t kBlock = 64;
    std::array<float, kBlock> c, s;
    for (size_t k = 0; k < kBlock; k++) {
        c[k] = static_cast<float>(std::cos(kTurn * step * static_cast<double>(k)));
        s[k] = static_cast<float>(std::sin(kTurn * step * static_cast<double>(k)));
    }
    for (size_t at = 0; at < count; at += kBlock) {
        const double a = kTurn * std::fmod(turns + step * static_cast<double>(at), 1.0);
        const auto c0 = static_cast<float>(std::cos(a)), s0 = static_cast<float>(std::sin(a));
        const size_t n = std::min(kBlock, count - at);
        float *const x = i + at, *const y = q + at;
        for (size_t k = 0; k < n; k++) {
            const float cr = c0 * c[k] - s0 * s[k], ci = c0 * s[k] + s0 * c[k];
            const float re = x[k] * cr - y[k] * ci;
            y[k] = x[k] * ci + y[k] * cr;
            x[k] = re;
        }
    }
}

}  // namespace

ChannelFilter::ChannelFilter(double sample_rate) : halve_(sample_rate > 30e6) {
    const auto h = low_pass(kTaps, kHalfBandMhz * 1e6 / sample_rate, 3.5);
    std::copy(h.begin(), h.end(), taps_.begin());
    in_.resize(kKeep);
    cut();
}

void ChannelFilter::cut() {
    std::fill(in_.i.begin(), in_.i.end(), 0.f);
    std::fill(in_.q.begin(), in_.q.end(), 0.f);
}

void ChannelFilter::filter(const std::vector<float> &in, size_t count, std::vector<float> &out) {
    const size_t n = halve_ ? count / 2 : count;
    out.assign(n, 0.f);
    if (halve_) {
        const size_t half = (kKeep + count) / 2;
        even_.resize(half + 1), odd_.resize(half + 1);
        for (size_t m = 0; m < half; m++) even_[m] = in[2 * m], odd_[m] = in[2 * m + 1];
        for (size_t at = 0; at < n; at += kBlock) {
            const size_t part = std::min(kBlock, n - at);
            convolve(even_.data() + at, taps_.data(), kTaps / 2 + 1, 2, out.data() + at, part);
            convolve(odd_.data() + at, taps_.data() + 1, kTaps / 2, 2, out.data() + at, part);
        }
    } else {
        for (size_t at = 0; at < n; at += kBlock)
            convolve(in.data() + at, taps_.data(), kTaps, 1, out.data() + at, std::min(kBlock, n - at));
    }
}

void ChannelFilter::process(const uint64_t *words, size_t count, bool path_b, double turns, double turns_step, Iq &out) {
    in_.resize(kKeep + count);
    float *const i = in_.i.data() + kKeep, *const q = in_.q.data() + kKeep;
    if (path_b)
        for (size_t k = 0; k < count; k++) i[k] = component(words[k], 24), q[k] = component(words[k], 36);
    else
        for (size_t k = 0; k < count; k++) i[k] = component(words[k], 0), q[k] = component(words[k], 12);
    if (turns_step != 0) rotate(i, q, count, turns, turns_step);
    filter(in_.i, count, out.i);
    filter(in_.q, count, out.q);
    std::copy(in_.i.end() - kKeep, in_.i.end(), in_.i.begin());
    std::copy(in_.q.end() - kKeep, in_.q.end(), in_.q.begin());
}

void Combiner::process(Iq &a, const Iq &b) {
    constexpr size_t kStep = 512;       // 25.6 µs
    constexpr float kFollow = 0.2f;     // ~130 µs: fading on a moving drone is slower
    const size_t n = a.size();
    for (size_t at = 0; at < n; at += kStep) {
        const size_t part = std::min(kStep, n - at);
        float *const ai = a.i.data() + at, *const aq = a.q.data() + at;
        const float *const bi = b.i.data() + at, *const bq = b.q.data() + at;
        float pa = 0, pb = 0, re = 0, im = 0;
        for (size_t k = 0; k < part; k++) {
            pa += ai[k] * ai[k] + aq[k] * aq[k];
            pb += bi[k] * bi[k] + bq[k] * bq[k];
            re += ai[k] * bi[k] + aq[k] * bq[k];
            im += aq[k] * bi[k] - ai[k] * bq[k];
        }
        const float scale = 1.f / static_cast<float>(part), follow = known_ ? kFollow : 1;
        power_a_ += follow * (pa * scale - power_a_);
        power_b_ += follow * (pb * scale - power_b_);
        cross_ += follow * (C(re, im) * scale - cross_);

        // Principal eigenvector of the matrix [power_a, cross; cross*, power_b]
        const float half = (power_a_ - power_b_) / 2, root = std::sqrt(half * half + std::norm(cross_));
        C wa = half >= 0 ? C(half + root, 0) : cross_, wb = half >= 0 ? std::conj(cross_) : C(root - half, 0);
        const float length = std::sqrt(std::norm(wa) + std::norm(wb));
        if (length > 0) wa /= length, wb /= length;
        else wa = 1, wb = 0;
        // The common phase of the vector is arbitrary: take the one closest to the previous one, so the sum does not jump
        if (known_) {
            const C turn = wa * std::conj(weight_a_) + wb * std::conj(weight_b_);
            const float size = std::abs(turn);
            if (size > 1e-6f) wa *= std::conj(turn) / size, wb *= std::conj(turn) / size;
        } else {
            weight_a_ = wa, weight_b_ = wb;
        }
        const C da = (wa - weight_a_) * scale, db = (wb - weight_b_) * scale;
        const float ar = weight_a_.real(), ax = weight_a_.imag(), br = weight_b_.real(), bx = weight_b_.imag();
        const float dar = da.real(), dax = da.imag(), dbr = db.real(), dbx = db.imag();
        for (size_t k = 0; k < part; k++) {
            const auto t = static_cast<float>(static_cast<int32_t>(k));
            const float r1 = ar + dar * t, x1 = ax + dax * t, r2 = br + dbr * t, x2 = bx + dbx * t;
            const float i = r1 * ai[k] + x1 * aq[k] + r2 * bi[k] + x2 * bq[k];  // multiplication by the conjugate weight
            aq[k] = r1 * aq[k] - x1 * ai[k] + r2 * bq[k] - x2 * bi[k];
            ai[k] = i;
        }
        weight_a_ = wa, weight_b_ = wb;
        known_ = true;
    }
}

FrontEnd::FrontEnd(double sample_rate, double shift_hz)
    : sample_rate_(sample_rate), shift_mhz_(shift_hz * 1e-6), filter_a_(sample_rate),
      filter_b_(sample_rate) {}

void FrontEnd::cut() {
    filter_a_.cut();
    filter_b_.cut();
    combiner_.cut();
    follower_.cut();
}

void FrontEnd::process(const uint64_t *words, size_t count, const Mode &mode, const Hints &hints, std::vector<float> &out) {
    // Cheap transmitters deviate from the channel by 1–2 MHz. The middle of the video is moved to the middle of the filter gradually.
    centre_mhz_ += std::clamp(static_cast<double>(hints.centre_mhz) - centre_mhz_, -0.02, 0.02);
    const double step = -(shift_mhz_ + centre_mhz_) * 1e6 / sample_rate_;
    const bool both = mode.antenna == VRX_ANTENNA_COMBINED;
    filter_a_.process(words, count, mode.antenna == VRX_ANTENNA_B, turns_, step, z_);
    if (both) {
        filter_b_.process(words, count, true, turns_, step, other_);
        combiner_.process(z_, other_);
    }
    turns_ = std::fmod(turns_ + step * static_cast<double>(count), 1.0);
    measure();
    weak_ = mode.weak_signal && snr_db_ < (weak_ ? 13.f : 12.f);  // on a strong signal the narrow band would only wash out details
    gone_.resize(powers_.size());
    for (size_t part = 0; part < gone_.size(); part++) gone_[part] = powers_[part] < noise_ * (1 + (weak_ ? kGoneWeak : kGone));
    follower_.process(z_, {hints.line, hints.subcarrier_mhz, carrier_, noise_}, weak_, mode.sparkles, out);
    if (const auto centre = static_cast<float>(centre_mhz_); centre != 0)
        for (float &v : out) v += centre;
}

// Carrier and noise levels from the second and fourth moments: FM amplitude is constant, noise is not. In flight the
// carrier fades within milliseconds, so it is constant only in short parts. The receiver noise does not change meanwhile,
// so it is averaged longer.
void FrontEnd::measure() {
    constexpr float kFollow = 0.05f;  // ~4 ms
    const size_t parts = z_.size() / kPart;
    if (parts == 0) return;
    powers_.resize(parts);
    float power = 0, squared = 0;  // mean power and mean squared power of the carrier
    for (size_t part = 0; part < parts; part++) {
        const float *const i = z_.i.data() + part * kPart, *const q = z_.q.data() + part * kPart;
        float m2 = 0, m4 = 0;
        for (size_t k = 0; k < kPart; k++) {
            const float p = i[k] * i[k] + q[k] * q[k];
            m2 += p;
            m4 += p * p;
        }
        m2 /= kPart, m4 /= kPart;
        powers_[part] = m2;
        power += m2;
        squared += 2 * m2 * m2 - m4;
    }
    power /= static_cast<float>(parts), squared /= static_cast<float>(parts);
    const float steady = std::min(std::sqrt(std::max(0.f, squared)), power);
    noise_ = noise_ > 0 ? noise_ + kFollow * (power - steady - noise_) : power - steady;
    noise_ = std::max(noise_, power * 1e-4f + 1e-9f);
    carrier_ = std::max(power - noise_, power * 1e-3f);
    snr_db_ = 10 * std::log10(std::max(carrier_, 1e-9f) / noise_);
}

}  // namespace vrx::analog

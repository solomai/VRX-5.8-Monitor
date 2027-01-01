// SPDX-License-Identifier: GPL-2.0-only
#include "analog/front_end.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include "analog/math.h"
#include "analog/simd.h"
#include "analog/unpack.h"
#include "source/bank.h"

namespace vrx::analog {
using namespace simd;
namespace {

// Half of the channel band. Peak white (+4 MHz) together with the color subcarrier (4.43 MHz) still passes.
constexpr double kHalfBandMhz = 9;
// The weights of the receivers come from the last samples of every block, for which each receiver goes through the filter
// separately. That is enough: they are averaged over many blocks, and on a usable signal the loss is below 0.05 dB
constexpr size_t kListen = 64;
// Below this there is no picture anymore: carrier to noise. The narrow band of the weak signal mode sees deeper.
constexpr float kGone = 1.4f, kGoneWeak = 0.3f;
// The amplitude of an FM carrier is steady. Where it is less steady than this share of the usual, the carrier has a hole or is not
// alone. Below kSteadyDb noise alone makes it unsteady
constexpr float kSteady = 0.65f, kSteadyDb = 8;
// Noise alone looks like -9 dB and hardly ever like more than -7. There is nothing to pull out of it
constexpr float kNothingDb = -7;

}  // namespace

void Leak::listen(const uint64_t *words, size_t count) {
    if (heard_ >= kFirst && ++skipped_ % kEvery) return;
    struct Sums {
        V i{}, q{}, ii{}, qq{}, iq{}, power{}, ip{}, qp{};
        void add(V x, V y) {
            x *= kUnpacked, y *= kUnpacked;
            const V xx = x * x, yy = y * y, p = xx + yy;
            i += x, q += y, ii += xx, qq += yy, iq += x * y, power += p, ip += x * p, qp += y * p;
        }
    };
    std::array<Sums, 2> sums;
    count -= count % kLanes;
    if (count == 0) return;
    for (size_t k = 0; k < count; k += kLanes) {
        const Received r = unpack(words + k);
        sums[0].add(r.ai, r.aq), sums[1].add(r.bi, r.bq);
    }
    heard_ = std::min(heard_ + 1, kMost);
    for (size_t side = 0; side < 2; side++) {
        const auto mean = [&](V v) {
            double sum = 0;
            for (size_t k = 0; k < kLanes; k++) sum += static_cast<double>(v[k]);
            return sum / static_cast<double>(count);
        };
        const Sums &s = sums[side];
        const double i = mean(s.i), q = mean(s.q), p = mean(s.power);
        const std::array<double, 5> now = {mean(s.ii) - i * i, mean(s.qq) - q * q, mean(s.iq) - i * q, mean(s.ip) - i * p, mean(s.qp) - q * p};
        // Of every bank separately: when the carrier fades, its circle becomes smaller, but the center stays
        auto &[spread, centre] = sides_[side];
        for (size_t k = 0; k < now.size(); k++) spread[k] += (now[k] - spread[k]) / heard_;
        const auto &[ii, qq, iq, ip, qp] = spread;
        const double size = ii * qq - iq * iq;
        if (size <= 1e-3 * ii * qq) continue;  // not a circle but a short arc or nothing: the center is not visible
        centre = C(static_cast<float>((ip * qq - qp * iq) / (2 * size)), static_cast<float>((qp * ii - ip * iq) / (2 * size)));
    }
}

ChannelFilter::ChannelFilter(double sample_rate) : halve_(sample_rate > 30e6) {
    const auto h = low_pass(kTaps, kHalfBandMhz * 1e6 / sample_rate, 3.5);
    std::copy(h.begin(), h.end(), taps_.begin());
    cos_.fill(1), sin_.fill(0);
    cut();
}

void ChannelFilter::cut() {
    i_.fill(0), q_.fill(0);
    combiner_.cut();
}

void ChannelFilter::tune(double turns_step) {
    if (turns_step == step_) return;
    step_ = turns_step;
    next_ = rotations(step_, cos_, sin_);
}

// Whole groups of kLanes, so words, i and q need room up to a multiple of it. phase: of the reference oscillation, moves on
template <bool kBoth>
void ChannelFilter::mix(const uint64_t *words, size_t count, const Share &a, const Share &b, std::complex<double> &phase, float *i, float *q) const {
    for (size_t at = 0; at < count; at += kTurn, phase *= next_) {
        // The signal is multiplied by the conjugate of the weight and by the reference oscillation. The weights change in steps
        // of kTurn samples: in a block these are 16 steps or more
        const std::complex<float> p(phase);
        const auto weight = [&](const Share &s) { return std::conj(s.now + s.step * static_cast<float>(at)) * p; };
        const std::complex<float> wa = weight(a), wb = weight(b), leak = wa * leak_a_ + wb * leak_b_, fa = wa * kUnpacked, fb = wb * kUnpacked;
        const V ar = all(fa.real()), ax = all(fa.imag()), br = all(fb.real()), bx = all(fb.imag());
        const size_t end = std::min(kTurn, count - at);
        for (size_t k = 0; k < end; k += kLanes) {
            const Received r = unpack(words + at + k);
            V re = ar * r.ai - ax * r.aq - leak.real(), im = ar * r.aq + ax * r.ai - leak.imag();
            if constexpr (kBoth) re += br * r.bi - bx * r.bq, im += br * r.bq + bx * r.bi;
            const V c = load(&cos_[k]), s = load(&sin_[k]);
            store(i + at + k, re * c - im * s);
            store(q + at + k, re * s + im * c);
        }
    }
}

// in: kKeep previous samples, then the new ones
void ChannelFilter::filter(const float *in, float *out, size_t n) {
    if (!halve_) return convolve(in, taps_.data(), kTaps, 1, out, n);
    const size_t half = kKeep / 2 + n;
    for (size_t m = 0; m < half; m += kLanes) {
        const V a = load(in + 2 * m), b = load(in + 2 * m + kLanes);
        store(&even_[m], evens(a, b)), store(&odd_[m], odds(a, b));
    }
    convolve(even_.data(), taps_.data(), kTaps / 2 + 1, 2, out, n);
    convolve(odd_.data(), taps_.data() + 1, kTaps / 2, 2, out, n, true);
}

// words, n: the block. There is something before its last samples for the filter to start from
const Combiner::Weights &ChannelFilter::listen(const uint64_t *words, size_t n) {
    const size_t count = kListen * (halve_ ? 2 : 1) + kKeep;
    if (n < count) return combiner_.now();
    words += n - count;
    std::array<std::array<float, 2 * kListen + kKeep + kSpare>, 4> in;
    std::complex<double> phase = 1;
    for (size_t at = 0; at < count; at += kTurn, phase *= next_) {
        const V re = all(static_cast<float>(phase.real()) * kUnpacked), im = all(static_cast<float>(phase.imag()) * kUnpacked);
        for (size_t k = 0, end = std::min(kTurn, count - at); k < end; k += kLanes) {
            Received r = unpack(words + at + k);
            r.ai -= leak_a_.real() / kUnpacked, r.aq -= leak_a_.imag() / kUnpacked, r.bi -= leak_b_.real() / kUnpacked, r.bq -= leak_b_.imag() / kUnpacked;
            const V cos = load(&cos_[k]), sin = load(&sin_[k]), c = re * cos - im * sin, s = re * sin + im * cos;
            store(&in[0][at + k], r.ai * c - r.aq * s), store(&in[1][at + k], r.ai * s + r.aq * c);
            store(&in[2][at + k], r.bi * c - r.bq * s), store(&in[3][at + k], r.bi * s + r.bq * c);
        }
    }
    std::array<std::array<float, kListen>, 4> rails;
    for (size_t k = 0; k < in.size(); k++) filter(in[k].data(), rails[k].data(), kListen);
    return combiner_.listen(rails[0].data(), rails[1].data(), rails[2].data(), rails[3].data(), kListen);
}

void ChannelFilter::process(const uint64_t *words, size_t count, vrx_antenna antenna, double turns, double turns_step, Iq &out) {
    tune(turns_step);
    std::complex<double> phase = phasor(turns);
    const size_t ratio = halve_ ? 2 : 1;
    out.resize(count / ratio);
    for (size_t at = 0; at < count; at += kBlock * ratio) {
        const size_t n = std::min(kBlock * ratio, count - at);
        const uint64_t *w = words + at;
        std::array<uint64_t, 2 * kBlock + kLanes> padded;
        if (n % kLanes) std::copy_n(w, n, padded.begin()), w = padded.data();
        float *const i = i_.data() + kKeep, *const q = q_.data() + kKeep;
        if (antenna == VRX_ANTENNA_COMBINED) {
            const auto [a, b] = combiner_.now();
            const bool known = combiner_.known();
            const auto &to = listen(w, n);
            const float scale = 1.f / static_cast<float>(n);
            if (known) mix<true>(w, n, {a, (to.a - a) * scale}, {b, (to.b - b) * scale}, phase, i, q);
            else mix<true>(w, n, {to.a}, {to.b}, phase, i, q);
        } else if (antenna == VRX_ANTENNA_B) {
            mix<true>(w, n, {0}, {1}, phase, i, q);
        } else {
            mix<false>(w, n, {1}, {0}, phase, i, q);
        }
        filter(i_.data(), out.i.data() + at / ratio, n / ratio);
        filter(q_.data(), out.q.data() + at / ratio, n / ratio);
        std::copy_n(i_.begin() + n, kKeep, i_.begin());
        std::copy_n(q_.begin() + n, kKeep, q_.begin());
    }
}

const Combiner::Weights &Combiner::listen(const float *ai, const float *aq, const float *bi, const float *bq, size_t count) {
    constexpr float kFollow = 0.25f;  // ~100 µs: fading on a moving drone is slower
    float pa = 0, pb = 0, re = 0, im = 0;
    for (size_t k = 0; k < count; k++) {
        pa += ai[k] * ai[k] + aq[k] * aq[k];
        pb += bi[k] * bi[k] + bq[k] * bq[k];
        re += ai[k] * bi[k] + aq[k] * bq[k];
        im += aq[k] * bi[k] - ai[k] * bq[k];
    }
    const float scale = 1.f / static_cast<float>(count), follow = known_ ? kFollow : 1;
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
        const C turn = wa * std::conj(weights_.a) + wb * std::conj(weights_.b);
        const float size = std::abs(turn);
        if (size > 1e-6f) wa *= std::conj(turn) / size, wb *= std::conj(turn) / size;
    }
    weights_ = {wa, wb};
    known_ = true;
    return weights_;
}

FrontEnd::FrontEnd(double sample_rate, double shift_hz)
    : sample_rate_(sample_rate), shift_mhz_(shift_hz * 1e-6), filter_(sample_rate) {}

void FrontEnd::cut() {
    filter_.cut();
    coupling_.cut();
    follower_.cut();
}

void FrontEnd::process(const uint64_t *words, size_t count, const Mode &mode, const Hints &hints, std::vector<float> &out, Probe *probe) {
    // Cheap transmitters deviate from the channel by 1–2 MHz. The middle of the video is moved to the middle of the filter gradually.
    centre_mhz_ += std::clamp(static_cast<double>(hints.centre_mhz) - centre_mhz_, -0.02, 0.02);
    const double step = -(shift_mhz_ + centre_mhz_) * 1e6 / sample_rate_;
    std::optional<Timed> timed(std::in_place, probe, kChannelPart);
    leak_.listen(words, count);
    filter_.remove(leak_);
    filter_.process(words, count, mode.antenna, turns_, step, z_);
    coupling_.undo(z_, step * sample_rate_ / (kVideoMhz * 1e6));
    turns_ = std::fmod(turns_ + step * static_cast<double>(count), 1.0);
    measure();
    timed.reset();
    const bool here = snr_db_ > kNothingDb;  // in a deep fade the narrow band would show noise as a picture
    weak_ = mode.weak_signal && here && snr_db_ < (weak_ ? 13.f : 12.f);  // on a strong signal the narrow band would only wash out details
    gone_.resize(steady_.size());
    const bool strong = !weak_ && snr_db_ > kSteadyDb;
    const float share = carrier_ / (carrier_ + noise_), least_steady = kSteady * share * share;
    for (size_t piece = 0; piece < gone_.size(); piece++) {
        const bool low = powers_[piece * kPiece / kPart] < noise_ * (1 + (weak_ ? kGoneWeak : kGone));
        gone_[piece] = strong && steady_[piece] < least_steady ? kBroken : low ? kLow : kHere;
    }
    timed.emplace(probe, weak_ ? kWeakPart : kDemodulatorPart);
    follower_.process(z_, {hints.line, hints.subcarrier_mhz, carrier_, noise_}, weak_, mode.sparkles && here, out);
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
    powers_.resize(parts), steady_.resize(parts * kPart / kPiece);
    float power = 0, squared = 0;  // mean power and mean squared power of the carrier
    for (size_t part = 0; part < parts; part++) {
        const float *const i = z_.i.data() + part * kPart, *const q = z_.q.data() + part * kPart;
        float m2 = 0, m4 = 0;
        for (size_t at = 0; at < kPart; at += kPiece) {
            float once = 0, twice = 0;
            for (size_t k = at; k < at + kPiece; k++) {
                const float p = i[k] * i[k] + q[k] * q[k];
                once += p, twice += p * p;
            }
            steady_[(part * kPart + at) / kPiece] = 2 - twice * kPiece / std::max(once * once, 1e-9f);
            m2 += once, m4 += twice;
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

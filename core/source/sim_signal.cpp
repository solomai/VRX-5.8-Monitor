// SPDX-License-Identifier: GPL-2.0-only
#include "source/sim_signal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <random>
#include <thread>

#include "source/bank.h"

namespace vrx {
namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kDeviation = 8e6;  // from the sync tip to white, Hz
constexpr size_t kNoise = 1 << 18, kWave = 1 << 12;
constexpr double kBoxFrom = 0.80, kBoxWidth = 0.15, kBoxSeconds = 4;

struct Standard {
    double line_us;
    int lines;          // per frame
    int pulses;         // broad pulses, and as many equalizing ones before and after them
    int first_broad;    // the half-line of the frame with the first broad pulse: line 4 in NTSC, line 1 in PAL
    int first_picture;  // half-lines from it to the top line of the picture: line 22 in NTSC, 23 in PAL
    int rows;
    double equal_us, broad_gap_us, burst_from_us, burst_cycles, active_from_us, active_us;
    double subcarrier;
    double setup, sync, burst;  // IRE
    bool pal;
    int loop_frames;  // after this many frames the color phase and the sample count are whole
    int halves() const { return 2 * lines; }
    // Half-lines since the start of the last vertical sync. A field has an odd number of them, hence the interlace.
    int since_sync(int half) const { return (half - first_broad + halves()) % lines; }
    // The picture line that starts at this half-line; -1: none
    int row(int half) const {
        const int r = since_sync(half) - first_picture;
        return half % 2 == 0 && r >= 0 && r < rows && since_sync(half) < lines - pulses ? r : -1;
    }
};
// SMPTE 170M and ITU-R BT.470
constexpr Standard kNtsc{1e6 / (4.5e6 / 286), 525, 6, 6, 36, 484, 2.3, 4.7, 5.3, 9, 9.4, 52.6, 315e6 / 88, 7.5, -40, 20, false, 6};
constexpr Standard kPal{64.0, 625, 5, 0, 44, 576, 2.35, 4.7, 5.6, 10, 10.5, 52.0, 4433618.75, 0, -300 / 7.0, 150 / 7.0, true, 4};
constexpr double kSyncUs = 4.7;

struct Rgb {
    double r, g, b;
};

// x, y: 0…1. Bars with 75 % saturation and brightness, a black-to-white scale, a dark field for the rectangle
Rgb picture(double x, double y) {
    if (y >= kBoxFrom) return {.1, .1, .1};
    if (y >= 0.66) return {x, x, x};
    const int bar = std::min(6, static_cast<int>(x * 7));  // white, yellow, cyan, green, magenta, red, blue
    const double on = 0.75;
    return {(bar / 2) % 2 == 0 ? on : 0, bar < 4 ? on : 0, bar % 2 == 0 ? on : 0};
}

struct Colour {
    double u = 0, v = 0;
};

// The camera's encoder limits the color band to 1.3 MHz, so at the bar boundary it changes smoothly, not in a jump
Colour colour(double x, double y, double active_us) {
    constexpr double kEdgeUs = 0.45;
    if (y >= 0.66) return {};
    const auto of = [&](int bar) -> Colour {
        if (bar < 0 || bar > 6) return {};
        const Rgb c = picture((bar + 0.5) / 7, y);
        const double luma = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
        return {0.492 * (c.b - luma), 0.877 * (c.r - luma)};
    };
    const int edge = static_cast<int>(std::lround(x * 7));
    const double t = std::clamp((x - edge / 7.0) * active_us / kEdgeUs, -0.5, 0.5), part = 0.5 + 0.5 * std::sin(kPi * t);
    const Colour a = of(edge - 1), b = of(edge);
    return {a.u + part * (b.u - a.u), a.v + part * (b.v - a.v)};
}

// A pulse from 0 to width: 1 inside, cosine edges
double pulse(double us, double width) {
    constexpr double kEdge = 0.2;
    const auto rise = [](double t) { return t <= -kEdge / 2 ? 0 : t >= kEdge / 2 ? 1 : 0.5 + 0.5 * std::sin(kPi * t / kEdge); };
    return rise(us) - rise(us - width);
}

// Video at time t, IRE
double composite(const Standard &s, double t) {
    const double half_us = s.line_us / 2, halves = t * 1e6 / half_us;
    const auto whole = static_cast<int64_t>(std::floor(halves));
    const int half = static_cast<int>(whole % s.halves()), next = (half + 1) % s.halves();
    const double us = (halves - static_cast<double>(whole)) * half_us;

    // Which sync pulse starts the half-line, 0: none
    const auto width = [&](int h) {
        const int d = s.since_sync(h);
        if (d < s.pulses) return half_us - s.broad_gap_us;
        if (d < 2 * s.pulses || d >= s.lines - s.pulses) return s.equal_us;
        return h % 2 == 0 ? kSyncUs : 0;
    };
    double level = s.sync * (pulse(us, width(half)) * (width(half) > 0) + pulse(us - half_us, width(next)) * (width(next) > 0));

    // The line we are in: its start and number
    const int start = half - half % 2;
    const double line_us = us + (half % 2) * half_us;
    const int since = s.since_sync(start);
    if (since < 3 * s.pulses || since >= s.lines - s.pulses) return level;
    const double carrier = 2 * kPi * s.subcarrier * t;
    const bool v_plain = (whole - half % 2) / 2 % 2 == 0;  // PAL flips the sign of V every line, without a break between frames
    if (const double burst_us = s.burst_cycles / s.subcarrier * 1e6; line_us >= s.burst_from_us && line_us < s.burst_from_us + burst_us)
        level += s.burst * std::sin(carrier + (s.pal ? (v_plain ? 0.75 : 1.25) * kPi : kPi));
    const int row = s.row(start);
    const double x = (line_us - s.active_from_us) / s.active_us;
    if (row < 0 || x < 0 || x >= 1) return level;
    const double down = static_cast<double>(row) / s.rows;
    const Rgb c = picture(x, down);
    const double y = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
    const auto [u, v] = colour(x, down, s.active_us);
    return s.setup + (100 - s.setup) * (y + u * std::sin(carrier) + (s.pal && !v_plain ? -v : v) * std::cos(carrier));
}

int16_t step_of(const Standard &s, double ire) {
    const double hz = kDeviation * ((ire - s.sync) / (100 - s.sync) - 0.5);
    return static_cast<int16_t>(std::lround(hz / SimSignal::kSampleRate * 65536));
}

}  // namespace

SimNoise::SimNoise() : values_(kNoise) {
    std::mt19937 random(1);
    std::normal_distribution<float> normal;
    for (float &v : values_) v = normal(random);
}

void SimNoise::add(Rails &rails, size_t count, float rms) {
    random_ = random_ * 1664525u + 1013904223u;
    const float *const z = values_.data() + (random_ >> 12 & (kNoise / 2 - 1));  // enough room for all four shifts
    for (size_t i = 0; i < count; i++) {
        rails.ai[i] += rms * z[i];
        rails.aq[i] += rms * z[i + 20011];
        rails.bi[i] += rms * z[i + 40009];
        rails.bq[i] += rms * z[i + 60013];
    }
}

void Rails::pack(uint64_t *words, size_t count) const {
    const auto bits = [](float v) {  // the same as pack_word, but the compiler makes AVX2 out of this
        return static_cast<uint64_t>(static_cast<uint32_t>(static_cast<int32_t>(std::clamp(v, -2048.f, 2047.f) + 2048.5f) - 2048) & 0xFFF);
    };
    for (size_t i = 0; i < count; i++) words[i] = bits(ai[i]) | bits(aq[i]) << 12 | bits(bi[i]) << 24 | bits(bq[i]) << 36;
}

SimSignal::SimSignal(bool pal) : wave_(2 * kWave) {
    const Standard &s = pal ? kPal : kNtsc;
    const double half = s.line_us * 0.5e-6;
    steps_.resize(static_cast<size_t>(std::llround(half * s.halves() * s.loop_frames * kSampleRate)));

    const size_t parts = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    std::vector<std::thread> threads;
    for (size_t p = 0; p < parts; p++)
        threads.emplace_back([&, p] {
            for (size_t i = steps_.size() * p / parts; i < steps_.size() * (p + 1) / parts; i++)
                steps_[i] = step_of(s, composite(s, static_cast<double>(i) / kSampleRate));
        });
    for (auto &t : threads) t.join();

    white_ = step_of(s, 100);
    for (int h = 0; h < s.halves() * s.loop_frames; h += 2)
        if (s.row(h % s.halves()) >= s.rows * kBoxFrom)
            rows_.push_back({static_cast<size_t>((h * half + s.active_from_us * 1e-6) * kSampleRate),
                             static_cast<size_t>(s.active_us * 1e-6 * kSampleRate)});

    for (size_t i = 0; i < kWave; i++) {
        wave_[2 * i] = static_cast<float>(std::cos(2 * kPi * static_cast<double>(i) / kWave));
        wave_[2 * i + 1] = static_cast<float>(std::sin(2 * kPi * static_cast<double>(i) / kWave));
    }
}

void SimSignal::draw_box(int16_t *steps, size_t from, size_t count) const {
    const double turn = std::fmod(static_cast<double>(total_) / kSampleRate / kBoxSeconds, 1.0);
    const double left = (1 - kBoxWidth) * (turn < 0.5 ? 2 * turn : 2 - 2 * turn);
    auto row = std::lower_bound(rows_.begin(), rows_.end(), from,
                                [](const Row &r, size_t at) { return r.start + r.length < at; });
    for (; row != rows_.end() && row->start < from + count; ++row) {
        const auto length = static_cast<double>(row->length);
        const size_t a = std::max(from, row->start + static_cast<size_t>(left * length));
        const size_t b = std::min(from + count, row->start + static_cast<size_t>((left + kBoxWidth) * length));
        if (a < b) std::fill(steps + (a - from), steps + (b - from), white_);
    }
}

void SimSignal::skip(size_t count) {
    at_ = (at_ + count) % steps_.size();
    total_ += count;
}

void SimSignal::add(Rails &rails, size_t count, float level, double offset_hz) {
    const auto offset = static_cast<uint32_t>(std::llround(offset_hz / kSampleRate * 4294967296.0));
    const float *const w = wave_.data();
    for (size_t done = 0; done < count;) {
        const size_t n = std::min(count - done, steps_.size() - at_);
        std::array<int16_t, Rails::kMost> steps;
        std::array<uint32_t, Rails::kMost> phase;
        std::copy_n(steps_.data() + at_, n, steps.data());
        draw_box(steps.data(), at_, n);
        for (size_t i = 0; i < n; i++) {
            phase_ += (static_cast<uint32_t>(static_cast<int32_t>(steps[i])) << 16) + offset;
            phase[i] = phase_;
        }
        for (size_t i = 0; i < n; i++) {
            const uint32_t a = phase[i] >> 20, b = (phase[i] + 0x50000000u) >> 20;
            rails.ai[done + i] += level * w[2 * a];
            rails.aq[done + i] += level * w[2 * a + 1];
            rails.bi[done + i] += 0.8f * level * w[2 * b];
            rails.bq[done + i] += 0.8f * level * w[2 * b + 1];
        }
        done += n;
        skip(n);
    }
}

void SimSignal::next(uint64_t *words, size_t count, const vrx_sim &sim) {
    constexpr float kLevel = 1000;  // out of 2047
    const float ratio = static_cast<float>(std::pow(10, -sim.snr_db / 20));
    // a weak signal: the receiver gain holds the level, so the noise stays within the ADC range
    const float level = sim.muted ? 0 : kLevel / std::max(1.f, 1.5f * ratio);
    const float noise = sim.muted ? 150 : level * ratio / std::numbers::sqrt2_v<float>;
    Rails rails;
    for (; count > 0;) {
        const size_t n = std::min(count, Rails::kMost);
        rails.clear();
        add(rails, n, level, sim.offset_hz);
        noise_.add(rails, n, noise);
        rails.pack(words, n);
        words += n, count -= n;
    }
}

}  // namespace vrx

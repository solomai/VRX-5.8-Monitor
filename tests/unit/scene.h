// SPDX-License-Identifier: GPL-2.0-only
// Generated scenes with a known truth, and errors against it: 0 is ideal.
// - Only an upper limit: a better result never fails. A limit is a quality floor between the working code and the same
//   code broken on purpose (tests/mutants.py), it does not record what comes out today.
// - Errors are never compared with another output of the decoder: that one may improve too.
// - One thread, no clock, our own noise: every run on every system gives the same numbers.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <numbers>
#include <vector>

#include "analog/decoder.h"
#include "analog/front_end.h"
#include "check.h"
#include "source/bank.h"
#include "source/sim_signal.h"

namespace scene {

using namespace vrx;
using namespace vrx::analog;

constexpr double kTurns = 2 * std::numbers::pi;
constexpr double kLevels = 2.55;  // brightness levels of 255 per IRE

// Normal noise out of integers and additions: std::normal_distribution gives other numbers in another C++ library
class Noise {
public:
    explicit Noise(uint64_t seed) : state_(seed) {}
    float operator()() {
        double sum = 0;
        for (int k = 0; k < 6; k++) {
            const uint64_t v = next();
            sum += static_cast<double>(v >> 32) + static_cast<double>(v & 0xFFFFFFFF);
        }
        return static_cast<float>(sum / 4294967296.0 - 6);
    }

    uint64_t next() {  // SplitMix64
        uint64_t z = state_ += 0x9E3779B97F4A7C15u;
        z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9u;
        z = (z ^ z >> 27) * 0x94D049BB133111EBu;
        return z ^ z >> 31;
    }

private:
    uint64_t state_;
};

struct Error {  // root mean square
    double sum = 0, count = 0;
    void add(double off) { sum += off * off, count++; }
    double rms() const { return count > 0 ? std::sqrt(sum / count) : NAN; }
};

struct Ire {
    float y, u = 0, v = 0;
};
using Scene = std::function<Ire(int row, double x)>;  // x: frame pixels

struct Frame {
    std::vector<uint8_t> pixels = std::vector<uint8_t>(size_t{kWidth} * 576 * 4);
    std::vector<int> shown = std::vector<int>(576);  // how many times each line has come
    void show(const uint8_t *rows, int y0, int y1) {
        std::copy_n(rows, size_t(y1 - y0) * kWidth * 4, &pixels[size_t(y0) * kWidth * 4]);
        for (int y = y0; y < y1; y++) shown[size_t(y)]++;
    }
    int at(int row, int x, int channel = 1) const { return pixels[size_t(row * kWidth + x) * 4 + size_t(channel)]; }
    // Error of green, the main part of brightness, against the scene in the given rows, levels
    double error(const Scene &truth, int from, int to, int step = 1, int left = 24, int right = 696) const {
        Error e;
        for (int row = from; row < to; row += step)
            for (int x = left; x < right; x++) {
                const Ire p = truth(row, x);
                e.add(at(row, x) - kLevels * static_cast<double>(p.y - 0.39473f * p.u - 0.58081f * p.v));  // BT.470
            }
        return e.rms();
    }
};

// Where a field and half-lines since its vertical sync are named
using Where = std::function<bool(int field, int half)>;
struct Reception {
    Where faded = {};       // the carrier is gone
    Where jammed = {};      // another transmitter instead of ours
    Where hole = {};        // the carrier is gone for 6 µs of this half-line
    Where burst = {};       // for 6 µs of it a wide signal as strong as ours is there too, as from Wi-Fi
    double clock_ppm = 0;   // the camera's crystal
    double offset_mhz = 0;  // the transmitter is off its channel
    double hum_mhz = 0;     // its frequency sways this much 100 times a second, as from a noisy supply
    double charge = 0;      // the high-pass filter of the receiver: what part of the signal it takes in per µs
    size_t from = 0;        // the sample at which reception starts
    size_t lose = 0;        // every 13th time this many banks disappear, or fewer
    std::function<void(const Frame &, double ms)> watch = {};  // after every bank; ms of signal so far
};

// A PAL camera with a transmitter and the receiver's noise, 40 MS/s. A half-line is a whole number of samples.
class Camera {
public:
    static constexpr size_t kHalf = 1280, kHalves = 625;  // samples per half-line, half-lines per field
    // Color goes round in 8 fields: a scene that repeats needs that many, a black-and-white one needs 2
    Camera(int fields, bool colour, const std::function<Ire(int field, int row, double x)> &scene) : mhz_(size_t(fields) * kHalves * kHalf) {
        for (size_t half = 0; half < size_t(fields) * kHalves; half++) {
            const auto d = static_cast<int>(half % kHalves);  // half-lines since the vertical sync
            const bool starts = half % 2 == 0;
            const double sync_us = d < 5 ? 27.3 : d < 10 || d >= 620 ? 2.35 : starts ? kSyncUs : 0;
            float *const out = &mhz_[half * kHalf];
            for (size_t k = 0; k < kHalf; k++) {  // edges of 0.2 µs, the middle of the first one is sample 4
                const double fall = std::clamp(static_cast<double>(k) / 8, 0., 1.), rise = std::clamp((static_cast<double>(k) - sync_us * 40) / 8, 0., 1.);
                out[k] += sync_us > 0 ? -kPal.sync_ire * static_cast<float>(fall - rise) : 0;
            }
            if (!starts || d < 15 || d >= 620) continue;
            const int row = d - kPal.first_row;
            const float v_sign = half / 2 % 2 == 0 ? 1 : -1;
            for (size_t k = 0; k < 2 * kHalf; k++) {
                const double us = (static_cast<double>(k) - 4) / 40, x = us * kGridMhz - kPal.active;
                const bool burst = colour && us >= kPal.burst_us && us < kPal.burst_us + 10 / kPal.subcarrier_mhz;
                const bool visible = row >= 0 && row < kPal.height && us >= 10.5 && us < 62.5;
                if (!burst && !visible) continue;
                const double turns = kPal.subcarrier_mhz / 40 * static_cast<double>(half * kHalf + k);
                if (burst) out[k] += kPal.burst_ire * static_cast<float>(std::sin(kTurns * (std::fmod(turns, 1.0) + 0.5 - 0.125 * static_cast<double>(v_sign))));
                if (!visible) continue;
                const Ire p = scene(static_cast<int>(half / kHalves), row, x);
                out[k] += p.y;
                if (p.u != 0 || p.v != 0)
                    out[k] += p.u * static_cast<float>(std::sin(kTurns * std::fmod(turns, 1.0))) + v_sign * p.v * static_cast<float>(std::cos(kTurns * std::fmod(turns, 1.0)));
            }
        }
        for (float &v : mhz_) v = v * 0.056f - 1.6f;  // 8 MHz from the sync tip to white
    }

    // What the receiver shows after this many fields. snr_db: in the 40 MHz band
    Frame receive(const vrx_picture &p, int fields, double snr_db, const Reception &air = {}) const {
        Frame frame;
        Hints hints;
        const auto decoder = std::make_unique<Decoder>([&](const Decoder::Rows &r) { frame.show(r.data, r.y0, r.y1); }, hints);
        decoder->set_picture(p);
        FrontEnd front(40e6, 0);
        static const Tables tables;
        Noise pick(7), pick_noise(9);
        const float ratio = static_cast<float>(std::pow(10, -snr_db / 20)), level = 1000 / std::max(1.f, 1.5f * ratio), rms = level * ratio / std::numbers::sqrt2_v<float>;
        const auto rails = std::make_unique<Rails>();
        std::vector<uint64_t> words(kBankSamples);
        std::vector<float> video;
        uint32_t phase = 0;
        std::array<float, 2> charged{};
        const auto turn = [](float mhz) { return static_cast<uint32_t>(static_cast<int32_t>(mhz * static_cast<float>(4294967296. / 40))); };
        const size_t all = size_t(fields) * kHalves * kHalf;
        for (size_t at = 0, bank = 0; at + kBankSamples <= all; at += kBankSamples, bank++) {
            size_t lost = 0;
            if (air.lose && bank > 200 && bank % 13 == 0) {
                lost = 1 + pick.next() % air.lose;
                at += lost * kBankSamples;
                front.cut();
            }
            for (size_t done = 0; done < kBankSamples; done += kPart) {
                const double off = air.offset_mhz + air.hum_mhz * std::sin(kTurns * static_cast<double>(at + done) / 400e3);
                const float *const noise = &tables.noise[pick.next() % (tables.noise.size() - 2 * kPart)];
                const size_t half = (at + done) / kHalf;
                const auto now = [&](const Where &where) { return where && where(static_cast<int>(half / kHalves), static_cast<int>(half % kHalves)); };
                const float strength = now(air.faded) ? 0.f : level;
                const bool jammed = now(air.jammed);
                rails->clear();
                for (size_t k = 0; k < kPart; k++) {
                    const size_t sample = at + done + k + air.from;
                    phase += turn((jammed ? 1.5f * static_cast<float>(std::sin(static_cast<double>(sample) / 300)) : mhz(sample, air.clock_ppm)) + static_cast<float>(off));
                    rails->ai[k] = strength * tables.wave[(phase >> 20) + 1024] + rms * noise[k];
                    rails->aq[k] = strength * tables.wave[phase >> 20] + rms * noise[k + kPart];
                }
                const auto piece = [&](const Where &where, auto &&hit) {
                    for (size_t k = 0; where && k < kPart; k++) {
                        const size_t sample = at + done + k, line = sample / kHalf, in = sample % kHalf;
                        if (in >= 600 && in < 840 && where(static_cast<int>(line / kHalves), static_cast<int>(line % kHalves))) hit(k);
                    }
                };
                piece(air.hole, [&](size_t k) { rails->ai[k] = rms * noise[k], rails->aq[k] = rms * noise[k + kPart]; });
                piece(air.burst, [&](size_t k) { rails->ai[k] += 0.7f * level * pick_noise(), rails->aq[k] += 0.7f * level * pick_noise(); });
                for (size_t k = 0; air.charge > 0 && k < kPart; k++)
                    for (size_t r = 0; r < 2; r++) {
                        float &v = (r == 0 ? rails->ai : rails->aq)[k];
                        v -= charged[r], charged[r] += static_cast<float>(air.charge / 40) * v;
                    }
                rails->pack(&words[done], kPart);
            }
            front.process(words.data(), words.size(), {VRX_ANTENNA_A, p.weak_signal != 0, p.sparkles != 0}, hints, video);
            decoder->decode(video.data(), video.size(), front.gone(), lost * kBankSamples / 2, false);
            if (air.watch) air.watch(frame, static_cast<double>(at + kBankSamples) / 40e3);
        }
        return frame;
    }

    // The transmitter's frequency at this sample of ours
    float mhz(size_t sample, double clock_ppm = 0) const {
        if (clock_ppm == 0) return mhz_[sample % mhz_.size()];
        const double at = static_cast<double>(sample) * (1 + clock_ppm * 1e-6), whole = std::floor(at);
        const auto k = static_cast<size_t>(whole);
        const float a = mhz_[k % mhz_.size()], b = mhz_[(k + 1) % mhz_.size()];
        return a + (b - a) * static_cast<float>(at - whole);
    }

private:
    static constexpr size_t kPart = 512;
    struct Tables {
        std::vector<float> wave, noise;
        Tables() {
            for (int k = 0; k < 4096 + 1024; k++) wave.push_back(static_cast<float>(std::sin(kTurns * k / 4096)));
            Noise normal(8);
            for (int k = 0; k < 1 << 17; k++) noise.push_back(normal());
        }
    };
    std::vector<float> mhz_;
};

}  // namespace scene

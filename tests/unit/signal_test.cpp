// SPDX-License-Identifier: GPL-2.0-only
// The signal path before the picture: a known frequency goes in, the error of what comes out is measured, see scene.h.
#include <cstdlib>
#include <new>
#include <vector>

#include "analog/carrier.h"
#include "analog/sync.h"
#include "scan/spectrum.h"
#include "scene.h"

using namespace scene;

namespace {
size_t allocations = 0;
}
void *operator new(size_t size) {
    allocations++;
    if (void *const p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, size_t) noexcept { std::free(p); }

namespace {

using Wave = std::function<double(double us)>;

// The worst error of a demodulated wave, MHz. Its delay is the path's own business, so the best one is taken
double worst_error(const std::vector<float> &got, const Wave &sent, size_t settled = 4000) {
    const auto with = [&](double delay, size_t step, double enough) {
        double worst = 0;
        for (size_t k = settled; k < got.size() && worst < enough; k += step) worst = std::max(worst, std::fabs(static_cast<double>(got[k]) - sent((static_cast<double>(k) - delay) / kVideoMhz)));
        return worst;
    };
    double rough = 0, best = 1e9;
    for (double delay = 40; delay < 100; delay++)
        if (const double e = with(delay, 97, best); e < best) best = e, rough = delay;
    best = 1e9;
    for (double delay = rough - 1; delay < rough + 1; delay += 0.05) best = std::min(best, with(delay, 1, best));
    return best;
}

struct Receiver {
    double strength = 0, turns = 0;
};
// A carrier with this frequency through the whole front end. ears: how each of the two receivers hears it at this moment
struct Path {
    double rate = 40e6, shift_mhz = 0;
    vrx_antenna antenna = VRX_ANTENNA_A;
    double noise = 0;
    int banks = 40;
    float known_mhz = 0;  // how far from the channel the decoder says the transmitter is
    double beside = 0;    // strength of another transmitter, 18 MHz above. The receivers hear it in opposite phases
    std::array<double, 4> leak = {};  // what the receivers add themselves: I and Q of A, then of B
    std::function<double(double us)> charge = {};  // their high-pass filter: what part of the signal it takes in per µs
    std::function<std::array<Receiver, 2>(double us)> ears = [](double) { return std::array{Receiver{900, 0}, Receiver{700, 0.16}}; };

    std::vector<float> demodulate(const Wave &wave) const {
        FrontEnd front(rate, shift_mhz * 1e6);
        Hints hints;
        hints.centre_mhz = known_mhz;
        Noise random(3);
        std::vector<uint64_t> words(kBankSamples);
        std::vector<float> video, all;
        double phase = 0;
        std::array<double, 4> charged{};
        for (size_t n = 0, bank = 0; bank < static_cast<size_t>(banks); bank++) {
            for (uint64_t &word : words) {
                const double us = static_cast<double>(n++) / rate * 1e6;
                phase = std::fmod(phase + (wave(us) + shift_mhz) / (rate * 1e-6), 1.0);
                std::array<float, 4> v;
                const auto heard = ears(us);
                for (size_t r = 0; r < 2; r++) {
                    const double a = kTurns * (phase + heard[r].turns);
                    const double other = kTurns * (std::fmod((shift_mhz + 18) * us, 1.0) + heard[r].turns + 0.5 * static_cast<double>(r));
                    v[2 * r] = static_cast<float>(heard[r].strength * std::cos(a) + beside * std::cos(other));
                    v[2 * r + 1] = static_cast<float>(heard[r].strength * std::sin(a) + beside * std::sin(other));
                }
                for (size_t r = 0; charge && r < 4; r++) {
                    v[r] -= static_cast<float>(charged[r]);
                    charged[r] += charge(us) / (rate * 1e-6) * static_cast<double>(v[r]);
                }
                for (size_t r = 0; r < 4; r++) v[r] += static_cast<float>(leak[r] + (noise > 0 ? noise * static_cast<double>(random()) : 0));
                word = pack_word(v[0], v[1], v[2], v[3]);
            }
            front.process(words.data(), words.size(), {antenna, false, false}, hints, video);
            all.insert(all.end(), video.begin(), video.end());
        }
        return all;
    }
};

double video_wave(double us) { return 0.5 + 2.5 * std::sin(kTurns * 0.21 * us) + 0.5 * std::sin(kTurns * 1.3 * us); }

}  // namespace

TEST("the demodulator: the frequency comes out as it was sent") {
    const auto error = [](const Path &p, size_t settled = 4000) { return worst_error(p.demodulate(video_wave), video_wave, settled); };
    within("40 MS/s: worst error, MHz", error({}), 0.009);
    within("40 MS/s, 5.3 MHz from the center, receiver B", error({.shift_mhz = 5.3, .antenna = VRX_ANTENNA_B}), 0.010);
    within("20 MS/s", error({.rate = 20e6}), 0.009);
    within("20 MS/s, 0.7 MHz from the center", error({.rate = 20e6, .shift_mhz = 0.7}), 0.009);
    within("two receivers", error({.antenna = VRX_ANTENNA_COMBINED}), 0.009);
    // Ten times the power of ours. Were the receivers added to hear it best, ours would almost cancel out. Beside it the leak of
    // the receivers is known exactly only after 2 ms. In the center this wave has a constant part of its own, so it is not there
    const auto weaker = [](double) { return std::array{Receiver{300, 0}, Receiver{280, 0.16}}; };
    within("two receivers, a strong transmitter beside", error({.shift_mhz = 0.7, .antenna = VRX_ANTENNA_COMBINED, .beside = 900, .ears = weaker}, 10 * kBankSamples / 2), 0.02);

    // Color on white of a transmitter 3 MHz off the channel is at the very edge of the channel filter, unless that has moved too
    const Wave off = [](double us) { return 3 + 3.5 * std::sin(kTurns * 0.21 * us) + 0.5 * std::sin(kTurns * 4.43 * us); };
    within("a transmitter 3 MHz off the channel", worst_error(Path{.banks = 200, .known_mhz = 3}.demodulate(off), off, 170 * kBankSamples / 2), 0.16);
}

TEST("the leak of the receiver's own oscillator does not get into the video") {
    // As measured on a real adapter: the same at any gain, in A only 17 dB below the carrier
    const std::array<double, 4> leak = {23, 31, 20, 5};
    const auto weaker = [](double) { return std::array{Receiver{280, 0}, Receiver{400, 0.16}}; };
    const auto error = [&](const Path &p, const Wave &w) { return worst_error(p.demodulate(w), w); };
    within("receiver A, 2 MHz from the center: worst error, MHz", error({.shift_mhz = 2, .leak = leak, .ears = weaker}, video_wave), 0.06);
    within("two receivers", error({.rate = 20e6, .shift_mhz = 2, .antenna = VRX_ANTENNA_COMBINED, .leak = leak, .ears = weaker}, video_wave), 0.04);
    // Gray exactly in the middle of the band stands still there, just as the leak does. It must not be taken for it
    const Wave gray = [](double us) { const double off = (std::fmod(us, 64) - 4) / 1.5; return -1.85 * std::exp(-off * off); };
    within("gray in the middle of the band, no leak", error({}, gray), 0.02);
    within("gray in the middle of the band", error({.leak = leak, .ears = weaker}, gray), 0.06);
}

TEST("the high-pass filter of the receiver leaves no waves behind letters") {
    // Lines of gray with white letters in black outlines, MHz. As measured on a real adapter: 0.17, 0.21 or 0.27 per µs
    const Wave lines = [](double us) {
        const double at = std::fmod(us, 64), in = std::fmod(at, 8);
        const auto between = [](double x, double from, double to) { return 0.5 * (std::tanh((x - from) * 8) - std::tanh((x - to) * 8)); };
        return 0.5 - 3.2 * between(at, 1, 5.7) - 1.6 * between(at, 5.7, 10) + (at > 11 ? 3 * between(in, 5, 6) - 2 * between(in, 4, 5) - 2 * between(in, 6, 7) : 0);
    };
    const std::array<double, 4> leak = {23, 31, 20, 5};
    const auto error = [&](Path p) {  // of the last 20 ms
        p.leak = leak, p.banks = static_cast<int>(60e-3 * p.rate / kBankSamples);
        const auto got = p.demodulate(lines);
        const auto with = [&](double delay, size_t step) {
            Error e;
            for (size_t k = got.size() * 2 / 3; k < got.size(); k += step) e.add(static_cast<double>(got[k]) - lines((static_cast<double>(k) - delay) / kVideoMhz));
            return e.rms();
        };
        double best = 60;
        for (double delay = 60; delay < 80; delay += 0.25)
            if (with(delay, 101) < with(best, 101)) best = delay;
        return with(best, 1);
    };
    const auto share = [](double x) { return [x](double) { return x; }; };
    // Channels are 2 MHz from the center of the band at most. On R2 and R7 gray is right in it
    within("2 MHz above the center: error, MHz", error({.shift_mhz = 2, .charge = share(0.21)}), 0.04);
    within("2 MHz below it, 20 MS/s", error({.rate = 20e6, .shift_mhz = -2, .charge = share(0.27)}), 0.04);
    within("gray in the center, two receivers", error({.shift_mhz = -0.45, .antenna = VRX_ANTENNA_COMBINED, .charge = share(0.27)}), 0.04);
    within("another gain at the start of these 20 ms", error({.shift_mhz = 2, .charge = [](double us) { return us < 40000 ? 0.27 : 0.17; }}), 0.04);
}

TEST("two receivers in flight: each fades in turn, the phase between them changes") {
    const Wave slow = [](double us) { return 0.5 + 2 * std::sin(kTurns * 0.21 * us); };
    const auto ears = [](double turns_per_ms) {
        return [=](double us) {
            const double a = 0.5 + 0.4 * std::sin(kTurns * us / 4000);
            return std::array{Receiver{1000 * a, 0}, Receiver{1000 * (1 - a), 0.48 + turns_per_ms * us / 1000}};
        };
    };
    const Path clean{.antenna = VRX_ANTENNA_COMBINED, .banks = 80, .ears = ears(0)};
    within("clean, opposite phases: worst error, MHz", worst_error(clean.demodulate(slow), slow), 0.1);
    // 1 turn per ms: 50 m/s towards the transmitter
    const Path noisy{.antenna = VRX_ANTENNA_COMBINED, .noise = 220, .banks = 80, .ears = ears(1)};
    const auto got = noisy.demodulate(slow);
    double best = 1e9;
    for (double delay = 65; delay < 76; delay += 0.5) {
        Error e;
        for (size_t k = 4000; k < got.size(); k++) e.add(static_cast<double>(got[k]) - slow((static_cast<double>(k) - delay) / kVideoMhz));
        best = std::min(best, e.rms());
    }
    within("noisy: error, MHz", best, 1.1);
}

TEST("weak signal: the narrow filter follows the carrier, in blocks of any size") {
    for (const size_t block : {size_t{4096}, size_t{1000}}) {
        CarrierFollower follower;
        const Wave wave = [](double us) { return 0.5 + 2.5 * std::sin(kTurns * 0.05 * us); };
        std::vector<float> all, video;
        double phase = 0;
        for (size_t n = 0; n < 150000;) {
            Iq z;
            z.resize(block);
            for (size_t k = 0; k < block; k++) {
                phase = std::fmod(phase + wave(static_cast<double>(n++) / kVideoMhz) / kVideoMhz, 1.0);
                z.i[k] = static_cast<float>(1000 * std::cos(kTurns * phase)), z.q[k] = static_cast<float>(1000 * std::sin(kTurns * phase));
            }
            follower.process(z, {.carrier = 1e6f, .noise = 2e5f}, true, false, video);
            all.insert(all.end(), video.begin(), video.end());
        }
        within(block == 4096 ? "a bank at a time: worst error, MHz" : "1000 samples at a time", worst_error(all, wave), 0.1);
    }
}

TEST("the line search: lines are where they are, whatever pieces and gaps the signal comes in") {
    const Camera camera(2, false, [](int, int, double x) { return Ire{x < 360 ? 70.f : 30.f}; });
    double worst = 0;
    for (uint64_t round = 0; round < 12; round++) {
        LineSearch search;
        Noise pick(100 + round);
        const size_t start = 1000 + 311 * round;
        size_t at = start;  // 20 MS/s, the camera has 40
        for (int piece = 0; piece < 400; piece++) {
            std::vector<float> video(1 + pick.next() % 700);
            for (float &v : video) v = camera.mhz(2 * at++);
            search.push(video.data(), video.size());
            if (piece % 40 == 17) {
                const size_t gap = 1 + pick.next() % 2000;
                search.jump(static_cast<int64_t>(gap)), at += gap;
            }
        }
        const auto found = search.find();
        worst = std::max(worst, found ? std::fabs(std::remainder(found->at + static_cast<double>(start) - 2, 1280)) : 1280);
    }
    within("worst place of a line, samples of 1280", worst, 28);
}

TEST("the spectrum of a step: a constant offset of the receiver is not a signal") {
    Noise noise(5);
    std::vector<uint64_t> words(4 * kBankSamples);
    for (uint64_t &w : words) w = pack_word(40 + 30 * noise(), -25 + 30 * noise(), 0, 0);
    scan::Spectrogram gram;
    std::array<float, 2> floor{};
    gram.measure(words.data(), words.size(), 1, floor);
    double worst = 0;
    for (size_t c = scan::kCells / 2 - 4; c <= scan::kCells / 2 + 4; c++) worst = std::max(worst, static_cast<double>(gram.steady[c]));
    within("the middle of the band, 1 is noise", worst, 1.6);
}

TEST("once reception runs, decoding takes no memory from the system") {
    for (const double snr : {30., 0.}) {
        SimSignal signal(true);
        Hints hints;
        FrontEnd front(40e6, 0);
        const auto decoder = std::make_unique<Decoder>([](const Decoder::Rows &) {}, hints);
        const vrx_picture all{VRX_ANTENNA_COMBINED, 1, 1, 1, 1, 1, 1, 1};
        decoder->set_picture(all);
        std::vector<uint64_t> words(kBankSamples);
        std::vector<float> video;
        size_t taken = 0;
        constexpr int kBanks = 900, kSettled = 400;
        for (int bank = 0; bank < kBanks; bank++) {
            signal.next(words.data(), words.size(), {.pal = 1, .snr_db = snr});
            const size_t before = allocations;
            front.process(words.data(), words.size(), {VRX_ANTENNA_COMBINED, true, true}, hints, video);
            decoder->decode(video.data(), video.size(), front.gone(), 0, false);
            if (bank >= kSettled) taken += allocations - before;
        }
        within(snr > 10 ? "allocations per bank" : "weak signal: allocations per bank", static_cast<double>(taken) / (kBanks - kSettled), 0.01);
    }
}

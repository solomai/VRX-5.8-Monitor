// SPDX-License-Identifier: GPL-2.0-only
// The demodulator and the decoder directly, without threads and queues.
#include <array>
#include <cmath>
#include <complex>
#include <functional>
#include <memory>
#include <numbers>
#include <random>
#include <thread>
#include <vector>

#include "analog/colour.h"
#include "analog/decoder.h"
#include "analog/front_end.h"
#include "check.h"
#include "source/bank.h"
#include "source/sim_signal.h"

using namespace vrx;
using namespace vrx::analog;

namespace {

constexpr vrx_picture kAll{.antenna = VRX_ANTENNA_A, .comb = 1, .smooth_lines = 1, .hold_torn = 1, .auto_levels = 1, .noise_filter = 1, .weak_signal = 1, .sparkles = 1};

struct Screen {
    int width = 0, height = 0;
    std::vector<uint8_t> pixels;
    std::vector<int> written;  // how many times each line was shown
    void show(const Decoder::Rows &r) {
        if (r.height != height) width = r.width, height = r.height, pixels.assign(size_t(width) * size_t(height) * 4, 0), written.assign(size_t(height), 0);
        std::copy_n(r.data, size_t(r.y1 - r.y0) * size_t(width) * 4, &pixels[size_t(r.y0) * size_t(width) * 4]);
        for (int y = r.y0; y < r.y1; y++) written[size_t(y)]++;
    }
    std::array<int, 3> at(double x, double y) const {  // a 9×9 average
        std::array<int, 3> sum{};
        for (int j = -4; j <= 4; j++)
            for (int i = -4; i <= 4; i++)
                for (size_t c = 0; c < 3; c++) sum[c] += pixels[(size_t(y * height + j) * size_t(width) + size_t(x * width + i)) * 4 + c];
        for (int &v : sum) v /= 81;
        return sum;
    }
};

struct Chain {
    Screen screen;
    Hints hints;
    std::unique_ptr<Decoder> decoder = std::make_unique<Decoder>([this](const Decoder::Rows &r) { screen.show(r); }, hints);
    FrontEnd front;
    std::vector<uint64_t> words = std::vector<uint64_t>(kBankSamples);
    std::vector<float> video;
    vrx_picture picture;

    explicit Chain(const vrx_picture &p, double rate = 40e6, double shift = 0) : front(rate, shift), picture(p) { decoder->set_picture(p); }
    void feed(uint64_t lost = 0) {
        if (lost) front.cut();
        front.process(words.data(), words.size(), {static_cast<vrx_antenna>(picture.antenna), picture.weak_signal != 0, picture.sparkles != 0}, hints, video);
        decoder->decode(video.data(), video.size(), front.gone(), lost, false);
    }
    void run(SimSignal &signal, const vrx_sim &sim, double seconds) {
        for (int bank = 0; bank < static_cast<int>(seconds * 40e6 / kBankSamples); bank++) signal.next(words.data(), words.size(), sim), feed();
    }
};

bool bars(const Screen &s, int by) {
    constexpr int kOn = 191;
    if (s.pixels.empty()) return false;
    bool ok = true;
    for (int bar = 0; bar < 7; bar++) {
        const std::array<int, 3> want{(bar / 2) % 2 == 0 ? kOn : 0, bar < 4 ? kOn : 0, bar % 2 == 0 ? kOn : 0}, got = s.at((bar + 0.55) / 7.15, 0.3);
        int worst = 0;
        for (size_t c = 0; c < 3; c++) worst = std::max(worst, std::abs(want[c] - got[c]));
        if (worst > by) std::printf("  bar %d: %d %d %d\n", bar, got[0], got[1], got[2]), ok = false;
    }
    return ok;
}

// A transmitter in flight: the level changes over time, the receiver noise is constant
struct Flight {
    SimSignal signal{true};
    SimNoise noise;
    double at = 0;  // s
    // level: level over time, a fraction of 1000; snr_db: in the 40 MHz band at level 1
    void next(std::vector<uint64_t> &words, double snr_db, const std::function<double(double)> &level) {
        for (size_t done = 0; done < words.size(); done += 256, at += 256 / 40e6) {
            Rails rails;
            rails.clear();
            signal.add(rails, 256, static_cast<float>(1000 * level(at)), 0);
            noise.add(rails, 256, static_cast<float>(1000 * std::pow(10, -snr_db / 20) / std::numbers::sqrt2));
            rails.pack(words.data() + done, 256);
        }
    }
};

// Points that differ from the clean picture by more than by
int apart(const Screen &a, const Screen &b, int by) {
    int count = 0;
    for (size_t k = 1; k < std::min(a.pixels.size(), b.pixels.size()); k += 4) count += std::abs(a.pixels[k] - b.pixels[k]) > by;
    return count;
}

// Mean error of the bars against what the transmitter sent, levels. The edges between them are left out
double bars_error(const Screen &s) {
    long sum = 0, count = 0;
    for (int y = s.height / 20; y < s.height * 3 / 5; y++)
        for (int bar = 0; bar < 7; bar++)
            for (int x = 24 + bar * 100; x < 96 + bar * 100; x++, count++) sum += std::abs(s.pixels[size_t(y * s.width + x) * 4 + 1] - (bar < 4 ? 191 : 0));
    return static_cast<double>(sum) / static_cast<double>(count);
}

// A simple camera: black and white, progressive, 312 PAL lines. Frequency right away, without the radio part.
std::vector<float> plain_camera(int fields) {
    std::vector<float> out;
    constexpr double kLine = 1280;
    for (int64_t k = 0; k < static_cast<int64_t>(kLine * 312 * fields); k++) {
        const auto line = static_cast<int>(static_cast<double>(k) / kLine) % 312;
        const double us = std::fmod(static_cast<double>(k), kLine) / 20, half_us = std::fmod(us, 32);
        float ire = 0;
        if (line < 2 || (line == 2 && us < 32)) ire = half_us < 27.3 ? -43 : 0;
        else if (line < 5) ire = half_us < 2.35 ? -43 : 0;
        else if (us < 4.7) ire = -43;
        else if (line >= 22 && line < 310 && us > 10.5 && us < 62.5) ire = us < 36.5 ? 80 : 20;
        out.push_back(ire * 0.056f - 1.6f);
    }
    return out;
}

}  // namespace

TEST("PAL and NTSC bars: colors within 6 units of 255") {
    for (const bool pal : {false, true}) {
        SimSignal signal(pal);
        Chain chain({.comb = 1});
        chain.run(signal, {.snr_db = 30}, 0.2);
        CHECK(chain.decoder->stats().standard == (pal ? &kPal : &kNtsc));
        CHECK(chain.decoder->stats().colour);
        CHECK(bars(chain.screen, 6));
    }
}

TEST("the picture is there 60 ms after the signal appears") {
    for (const bool pal : {false, true}) {
        SimSignal signal(pal);
        Chain chain(kAll);
        chain.run(signal, {.muted = 1}, 0.05);
        CHECK(chain.decoder->stats().standard == nullptr && chain.screen.pixels.empty());
        chain.run(signal, {.snr_db = 20}, 0.06);
        CHECK(!chain.screen.pixels.empty());
        int rows = 0;
        for (const int n : chain.screen.written) rows += n > 0;
        CHECK(rows > chain.screen.height * 9 / 10);
    }
}

TEST("the transmitter is gone: the last frame stays on screen, not noise") {
    for (const bool pal : {false, true}) {
        SimSignal signal(pal);
        Chain chain(kAll);
        chain.run(signal, {.snr_db = 30}, 0.3);
        const std::vector<uint8_t> last = chain.screen.pixels;
        chain.run(signal, {.muted = 1}, 0.06);
        const size_t stride = size_t(chain.screen.width) * 4;
        const int still = chain.screen.height * 3 / 5;  // the rectangle moves below this
        int noisy = 0;
        for (int y = 0; y < still; y++) {
            long change = 0;
            for (size_t x = size_t(y) * stride; x < size_t(y + 1) * stride; x++) change += std::abs(int(last[x]) - int(chain.screen.pixels[x]));
            noisy += change > static_cast<long>(stride) * 9;
        }
        CHECK(noisy * 100 < still * 15);
    }
}

TEST("NTSC to PAL and back without a pause: up to 100 ms, on a strong and a weak signal") {
    for (const double snr : {30.0, 0.0}) {
        SimSignal ntsc(false), pal(true);
        Chain chain(kAll);
        chain.run(ntsc, {.snr_db = snr}, 0.2);
        CHECK(chain.decoder->stats().standard == &kNtsc);
        chain.run(pal, {.snr_db = snr}, 0.1);
        CHECK(chain.decoder->stats().standard == &kPal);
        chain.run(pal, {.snr_db = snr}, 0.1);
        CHECK(bars(chain.screen, snr > 10 ? 14 : 40));
        chain.run(ntsc, {.snr_db = snr}, 0.1);
        CHECK(chain.decoder->stats().standard == &kNtsc);
    }
}

TEST("the transmitter drifted 2 MHz off the channel") {
    for (const double offset : {-2e6, 2e6}) {
        SimSignal signal(false);
        Chain chain(kAll);
        chain.run(signal, {.snr_db = 15, .offset_hz = offset}, 0.3);
        CHECK(std::fabs(chain.hints.centre_mhz - offset * 1e-6) < 0.3);
        CHECK(bars(chain.screen, 14));
    }
}

TEST("a 20 MS/s stream") {
    SimSignal signal(true);
    Chain chain(kAll, 20e6);
    std::vector<uint64_t> fast(2 * kBankSamples);
    // Every second sample without a filter: on a strong signal of a 20 MHz channel this is enough
    for (int bank = 0; bank < 500; bank++) {
        signal.next(fast.data(), fast.size(), {.pal = 1, .snr_db = 40});
        for (size_t k = 0; k < kBankSamples; k++) chain.words[k] = fast[2 * k];
        chain.feed();
    }
    CHECK(chain.decoder->stats().standard == &kPal);
    CHECK(bars(chain.screen, 12));
}

TEST("the channel filter and the line search do not depend on how the stream is divided") {
    std::mt19937_64 random(7);
    std::vector<uint64_t> words(3 * kBankSamples);
    for (uint64_t &w : words) w = random();
    for (const double rate : {40e6, 20e6}) {
        const double step = 0.0137;
        ChannelFilter whole(rate), split(rate);
        Iq all, part;
        whole.process(words.data(), words.size(), VRX_ANTENNA_B, 0.3, step, all);
        std::vector<float> i, q;
        for (size_t at = 0, n = 2; at < words.size(); at += n, n = std::min(words.size() - at, (n * 3 % 5000 + 2) & ~size_t{1})) {
            split.process(words.data() + at, n, VRX_ANTENNA_B, 0.3 + step * static_cast<double>(at), step, part);
            i.insert(i.end(), part.i.begin(), part.i.end()), q.insert(q.end(), part.q.begin(), part.q.end());
        }
        CHECK(all.size() == words.size() / (rate > 30e6 ? 2 : 1) && i.size() == all.size() && q.size() == all.size());
        float worst = 0;
        for (size_t k = 0; k < std::min(i.size(), all.size()); k++) worst = std::max({worst, std::fabs(i[k] - all.i[k]), std::fabs(q[k] - all.q[k])});
        CHECK(worst < 0.01f);  // out of 2048
    }

    const std::vector<float> video = plain_camera(2);
    LineSearch whole, split;
    whole.push(video.data(), video.size());
    for (size_t at = 0, n = 1; at < video.size(); at += n, n = std::min(video.size() - at, n * 3 % 5000 + 1)) split.push(video.data() + at, n);
    const auto a = whole.find(), b = split.find();
    CHECK(a && b && a->standard == b->standard && std::fabs(a->at - b->at) < 0.01 && std::fabs(a->sureness - b->sureness) < 0.01f * a->sureness);
}

TEST("a line corrected right after a gap: the decoder does not read outside the buffer") {
    const std::vector<float> video = plain_camera(1);
    constexpr double kReads = kPad * 1280.0 / 864 + 7;  // before the line, and as much after it
    int outside = 0, lost = 0;
    for (const int skipped : {0, 100})  // after a gap the position is uncertain, and one line may move it far
        for (int lead = 41; lead < 90; lead += 3)
            for (int tail = 41; tail < 90; tail += 3)
                for (int off = -24; off <= 24; off += 4) {
                    Samples samples;  // the line is expected at lead, but starts off samples later
                    samples.push(video.data() + 30 * 1280 - lead - off, static_cast<size_t>(lead + 1280 + tail));
                    LineTracker tracker;
                    tracker.start({&kPal, lead - 1280.0 * skipped, -43 * 0.056f - 1.6f, -1.6f, 100});
                    for (int k = 0; k < skipped; k++) tracker.next();
                    if (tracker.measure(samples, true)) outside += !samples.has(tracker.at() - kReads, tracker.at() + tracker.period() + kReads);
                    else lost += std::abs(off) <= 4;
                }
    CHECK(outside == 0);
    CHECK(lost == 0);  // an ordinary correction does not cost a line
}

TEST("the line rate drifts away from the standard: the decoder does not follow it without end") {
    // The checks of the buffer count on lines of about the usual length: when they got a quarter shorter, it was read past the end
    std::array<double, 2> followed{};  // how far, %
    std::array<bool, 2> found{};
    const auto drift = [&](size_t n) {
        Hints hints;
        const auto decoder = std::make_unique<Decoder>([](const Decoder::Rows &) {}, hints);
        std::vector<float> video(4096);
        double length = 1280, at = 0;
        while (std::fabs(length - 1280) < 64) {  // 5 %
            for (float &v : video) {
                v = at < 94 ? -4.f : -1.6f;
                if (++at >= length) at -= length, length += n ? 0.0002 : -0.0002;  // faster than this it is lost by itself
            }
            decoder->decode(video.data(), video.size(), {}, 0, false);
            const auto s = decoder->stats();
            if (!s.standard) continue;
            found[n] = found[n] || (s.standard == &kPal && s.sync_snr > 20);
            followed[n] = std::max(followed[n], 100 * std::fabs(s.line_us / s.standard->line_us - 1));
        }
    };
    std::thread longer(drift, 1);
    drift(0);
    longer.join();
    CHECK(found[0] && found[1]);
    within("lines get shorter: followed this far, %", followed[0], 4);
    within("lines get longer: followed this far, %", followed[1], 4);
}

TEST("losses: lines stay in place, the picture is whole") {
    SimSignal signal(true);
    Chain chain(kAll);
    chain.run(signal, {.snr_db = 25}, 0.2);
    std::mt19937 random(3);
    for (int n = 0; n < 1000; n++) {
        const auto banks = static_cast<uint64_t>(n % 97 == 0 ? 60 : n % 13 == 0 ? 1 + random() % 4 : 0);  // sometimes 12 ms disappear
        signal.skip(banks * kBankSamples);
        signal.next(chain.words.data(), kBankSamples, {.pal = 1, .snr_db = 25});
        chain.feed(banks * kBankSamples / 2);
    }
    std::printf("  sync_snr %.1f\n", chain.decoder->stats().sync_snr);
    CHECK(chain.decoder->stats().standard == &kPal && chain.decoder->stats().sync_snr > 20);
    CHECK(bars(chain.screen, 14));
}

TEST("color holds when half of the data is lost") {
    for (const bool pal : {false, true}) {
        SimSignal signal(pal);
        Chain chain(kAll);
        chain.run(signal, {.snr_db = 30}, 0.1);
        std::mt19937 random(5);
        int wrong = 0;
        for (int n = 0; n < 40; n++) {
            for (int k = 0; k < 40; k++) {  // gaps from 0.2 to 8 ms
                const uint64_t banks = random() % 10 == 0 ? 1 + random() % 40 : random() % 2;
                signal.skip(banks * kBankSamples);
                signal.next(chain.words.data(), kBankSamples, {.snr_db = 30});
                chain.feed(banks * kBankSamples / 2);
            }
            wrong += !bars(chain.screen, 30);
        }
        CHECK(wrong == 0);
    }
}

TEST("color phase: a camera with an imprecise crystal, noise and skipped lines") {
    for (const Standard *s : {&kNtsc, &kPal})
        for (const double drift : {0.0, 0.01, -0.02}) {  // turns per line: 0.01 is 45 ppm for NTSC
            Colour colour;
            colour.start(*s);
            std::mt19937 random(7);
            std::normal_distribution<float> noise(0, 2);
            const double cycle = s->subcarrier_mhz / kGridMhz;
            GridLine line;
            double worst = 0, phase = 0.3;
            int missing = 0;
            for (int n = 0; n < 6000; n++, phase = std::fmod(phase + cycle * s->samples + drift, 1.0)) {
                if (n > 1500 && missing == 0 && random() % 50 == 0) missing = 1 + static_cast<int>(random() % 150);
                line.number = n;
                line.missing = line.torn = missing > 0;
                const double swing = !s->pal ? 0.5 : n % 2 == 0 ? 0.375 : 0.625;
                for (size_t k = 0; k < line.x.size(); k++) {
                    const double us = (static_cast<double>(k) - kPad) / kGridMhz, turns = phase + cycle * (static_cast<double>(k) - kPad) + swing;
                    line.x[k] = noise(random) + (us > s->burst_us && us < s->burst_us + 2.4 ? s->burst_ire * static_cast<float>(std::sin(2 * std::numbers::pi * turns)) : 0);
                }
                colour.add(line, missing == 0);
                if (n > 1500 && missing == 0)
                    worst = std::max(worst, std::fabs(std::arg(std::complex<double>(line.phase) * std::polar(1.0, -2 * std::numbers::pi * phase))));
                missing = std::max(0, missing - 1);
            }
            std::printf("  %s, drift %.2f: error up to %.1f°\n", s->pal ? "PAL" : "NTSC", drift, worst * 180 / std::numbers::pi);
            CHECK(colour.on() && worst < 12 * std::numbers::pi / 180);
        }
}

TEST("two receivers: the joint SNR equals the sum of the separate ones, it cannot be better") {
    const auto snr = [](vrx_antenna antenna) {
        SimSignal signal(false);
        vrx_picture p{};
        p.antenna = antenna;
        Chain chain(p);
        double sum = 0;
        for (int n = 0; n < 40; n++) {
            chain.run(signal, {.snr_db = 8}, 0.005);
            if (n >= 10) sum += std::pow(10, chain.front.snr_db() / 10) / 30;
        }
        return sum;
    };
    const double a = snr(VRX_ANTENNA_A), b = snr(VRX_ANTENNA_B), both = snr(VRX_ANTENNA_COMBINED);
    std::printf("  A %.1f, B %.1f, both %.1f\n", a, b, both);
    CHECK(both > 0.95 * (a + b));
}

TEST("a black-and-white camera without interlacing: gray without color, no empty lines") {
    for (const uint32_t smooth : {0u, 1u}) {
        Screen screen;
        Hints hints;
        const auto decoder = std::make_unique<Decoder>([&](const Decoder::Rows &r) { screen.show(r); }, hints);
        decoder->set_picture({.comb = 1, .smooth_lines = smooth});
        const auto video = plain_camera(12);
        for (size_t k = 0; k + 4096 <= video.size(); k += 4096) decoder->decode(&video[k], 4096, {}, 0, false);
        CHECK(decoder->stats().standard == &kPal && !decoder->stats().colour);
        CHECK(!screen.pixels.empty());
        if (screen.pixels.empty()) return;
        const auto light = screen.at(0.3, 0.5), dark = screen.at(0.8, 0.5);
        CHECK(std::abs(light[0] - 204) < 8 && light[0] == light[1] && light[1] == light[2]);
        CHECK(std::abs(dark[0] - 51) < 8 && dark[0] == dark[2]);
        int empty = 0;
        for (int y = 2; y < 570; y++) empty += screen.pixels[size_t((y * 720 + 200) * 4)] < 150;
        CHECK(empty == 0);
    }
}

TEST("noise never becomes a picture") {
    SimSignal signal(false);
    for (const uint32_t weak : {0u, 1u}) {
        Chain chain({.comb = 1, .weak_signal = weak});
        float most = 0;
        for (int n = 0; n < 20; n++) {
            chain.run(signal, {.muted = 1}, 0.05);
            most = std::max(most, chain.decoder->stats().sync_snr);
        }
        CHECK(most < 1.5f);
    }
}

TEST("V10: half as many specks, the filter does not spoil a clean picture") {
    const auto run = [](double snr_db, uint32_t sparkles) {
        SimSignal signal(true);
        Chain chain({.sparkles = sparkles});
        chain.run(signal, {.snr_db = snr_db}, 0.3);
        return chain.screen;
    };
    const Screen clean = run(30, 0), same = run(30, 1), off = run(1, 0), on = run(1, 1);
    std::printf("  error of a clean picture: %.3f, with cleanup %.3f\n", bars_error(clean), bars_error(same));
    CHECK(bars_error(same) < bars_error(clean) + 0.1);
    const int before = apart(off, clean, 110), after = apart(on, clean, 110);
    std::printf("  stray points: %d, with cleanup %d\n", before, after);
    CHECK(before > 1000 && 2 * after < before);
}

TEST("fading: SNR measures noise, not level swings") {
    const auto level = [](double t) { return std::fabs(std::cos(2 * std::numbers::pi * 60 * t)); };  // to zero 120 times a second
    Flight flight;
    Chain chain(kAll);
    double got = 0, want = 0;
    int n = 0;
    for (int bank = 0; bank < 2000; bank++) {
        const double at = flight.at + 0.1e-3;
        flight.next(chain.words, 20, level);
        chain.feed();
        if (bank > 400) got += chain.front.snr_db(), want += std::max(-10.0, 20 * std::log10(level(at)) + 23.5), n++;
    }
    std::printf("  SNR %.1f dB, actually %.1f dB, sync_snr %.0f\n", got / n, want / n, chain.decoder->stats().sync_snr);
    CHECK(std::fabs(got - want) / n < 2);
    CHECK(chain.decoder->stats().fields >= 17 && chain.decoder->stats().sync_snr > 50);
}

TEST("a short fade is covered by the previous frame, a long one is visible") {
    const auto noisy = [](uint32_t hold) {
        const auto level = [](double t) { return t > 0.15 && std::fmod(t, 0.0173) < 0.0008 ? 0.02 : 1; };  // 0.8 ms, each time in a different place
        Flight flight, still;
        Chain chain({.hold_torn = hold}), clean({.hold_torn = hold});
        int worst = 0;
        for (int bank = 0; bank < 1500; bank++) {
            flight.next(chain.words, 25, level), chain.feed();
            still.next(clean.words, 25, [](double) { return 1; }), clean.feed();
            if (bank > 1000 && bank % 40 == 0) worst = std::max(worst, apart(chain.screen, clean.screen, 110));
        }
        return worst;
    };
    const int shown = noisy(0), held = noisy(1);
    std::printf("  stray points: %d, with 'Hide glitches' %d\n", shown, held);
    CHECK(shown > 1000 && 4 * held < shown);

    // The signal is on the edge all the time: the picture must move, even if it is bad
    SimSignal signal(true);
    Chain chain({.hold_torn = 1, .sparkles = 1});
    chain.run(signal, {.snr_db = 25}, 0.1);
    chain.run(signal, {.snr_db = -2.5}, 0.1);
    const auto before = chain.screen.written;
    chain.run(signal, {.snr_db = -2.5}, 0.2);
    int stuck = 0;
    for (size_t y = 0; y < before.size(); y++) stuck += chain.screen.written[y] - before[y] < 3;
    std::printf("  frozen lines: %d\n", stuck);
    CHECK(stuck < 30);
}

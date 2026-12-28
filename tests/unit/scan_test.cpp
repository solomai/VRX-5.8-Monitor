// SPDX-License-Identifier: GPL-2.0-only
// Scanning: what is heard in a step, how the map and the graph are built from the steps, when a signal disappears.
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <random>
#include <thread>

#include "check.h"
#include "scan/air.h"
#include "scan/scanner.h"
#include "scan/spectrum.h"
#include "source/sim_air.h"
#include "source/tour.h"

using namespace std::chrono_literals;
using namespace vrx;
using namespace vrx::scan;

namespace {

constexpr float kNoise = 9.6f;

struct Transmitter {
    double mhz;
    float snr_db;
    bool pal = false;
};

// A step with middle centre in which these transmitters work. The rest: only noise.
StepBanks record(double centre, const std::vector<Transmitter> &all, const std::function<void(Rails &, size_t, uint64_t)> &more = {}) {
    static thread_local SimNoise noise;  // each thread has its own: the noise is the same in every run
    StepBanks out;
    out.mhz = centre;
    std::vector<std::pair<SimSignal, Transmitter>> on;
    for (const Transmitter &t : all)
        if (std::fabs(t.mhz - centre) < 19) on.emplace_back(SimSignal(t.pal), t), on.back().first.skip(123'456 * (step_of(centre) + 1));
    out.words.resize(kStepBanks * kBankSamples), out.lost.assign(kStepBanks, 0);
    Rails rails;
    for (size_t at = 0; at < out.words.size(); at += Rails::kMost) {
        rails.clear();
        for (auto &[signal, t] : on)
            signal.add(rails, Rails::kMost, kNoise * std::sqrt(2.f) * std::pow(10.f, t.snr_db / 20), (t.mhz - centre) * 1e6);
        if (more) more(rails, Rails::kMost, at);
        noise.add(rails, Rails::kMost, kNoise);
        rails.pack(&out.words[at], Rails::kMost);
    }
    return out;
}

struct Band {
    Finder finder;
    Air air;
    Time now = Clock::now();
    explicit Band(int favourite = -1) { air.clear(favourite); }
    // A pass only through the steps where there is something; the other steps are quiet
    void pass(const std::vector<Transmitter> &all, const std::function<void(Rails &, size_t, uint64_t, size_t)> &more = {}) {
        for (size_t s = 0; s < kSteps; s++, now += 34ms) {
            const bool near = std::any_of(all.begin(), all.end(), [&](const Transmitter &t) { return std::fabs(t.mhz - step_mhz(s)) < 19; });
            if (near || more) {
                air.add(finder.analyse(record(step_mhz(s), all, more ? std::function<void(Rails &, size_t, uint64_t)>([&](Rails &r, size_t n, uint64_t at) { more(r, n, at, s); }) : nullptr)), now);
            } else {
                StepResult quiet;
                quiet.mhz = step_mhz(s), quiet.steady.fill(1), quiet.low.fill(0.7f);
                air.add(quiet, now);
            }
        }
        air.end_pass(now);
    }
    size_t count(vrx_channel_state kind) const {
        return static_cast<size_t>(std::count_if(air.signals().begin(), air.signals().end(), [&](const SignalView &s) { return s.kind == kind; }));
    }
    size_t marked(vrx_channel_state state) const {
        const auto all = air.channels();
        return static_cast<size_t>(std::count_if(all.begin(), all.end(), [&](const ChannelView &c) { return c.state == state; }));
    }
};

int channel(const char *name) {
    for (size_t c = 0; c < kChannels; c++)
        if (channels()[c].name() == name) return static_cast<int>(c);
    return -1;
}
double mhz(const char *name) { return channels_mhz(channel(name)); }

}  // namespace

TEST("the spectrum: every frequency lands in its own bin, the power is the same as in time") {
    PowerSpectrum transform;
    std::vector<uint64_t> words(kSlice);
    std::array<PowerSpectrum::Power, 2> both{};
    for (size_t bin = 0; bin < kFft; bin++) {
        for (size_t k = 0; k < kSlice; k++) {
            const double a = 2 * std::numbers::pi * (static_cast<double>(bin) - kFft / 2) * static_cast<double>(k % kFft) / kFft;
            const auto re = static_cast<float>(2000 * std::cos(a)), im = static_cast<float>(2000 * std::sin(a));
            words[k] = bin % 2 ? pack_word(re, im, 0, 0) : pack_word(0, 0, re, im);
        }
        transform.measure(words.data(), {}, 2, both);
        const auto &power = both[bin % 2 ? 0 : 1];
        double sum = 0, far = 0;
        for (size_t k = 0; k < kFft; k++) {
            sum += power[k];
            const size_t away = std::min((k - bin) % kFft, (bin - k) % kFft);
            if (away > 8) far = std::max<double>(far, power[k]);
        }
        CHECK(static_cast<size_t>(std::max_element(power.begin(), power.end()) - power.begin()) == bin);
        CHECK(std::fabs(sum * 2048 * 2048 / (2000 * 2000) - 1) < 0.001 && far < sum * 1e-5);
    }
}

TEST("the spectrum: a carrier is at its frequency on the graph") {
    std::vector<uint64_t> words(2 * kBankSamples);
    std::mt19937 random(1);
    std::normal_distribution<float> noise(0, 10);
    for (const double mhz : {-17.0, -6.4, 0.7, 9.0, 16.2}) {
        for (size_t k = 0; k < words.size(); k++) {
            const double a = 2 * std::numbers::pi * std::fmod(mhz / 40 * static_cast<double>(k), 1.0);
            words[k] = pack_word(300 * static_cast<float>(std::cos(a)) + noise(random), 300 * static_cast<float>(std::sin(a)) + noise(random), 0, 0);
        }
        Spectrogram gram;
        std::array<float, 2> floor{};
        gram.measure(words.data(), words.size(), 1, floor);
        const auto top = std::max_element(gram.steady.begin(), gram.steady.end()) - gram.steady.begin();
        CHECK(std::fabs(cell_mhz(static_cast<double>(top)) - mhz) <= kGridMhz);
    }
}

TEST("steps cover all channels with a margin and sit on a 5 MHz grid") {
    CHECK(kSteps == 31);
    for (size_t s = 0; s < kSteps; s++) CHECK(std::fmod(step_mhz(s), 5) == 0);
    for (const Channel &c : channels()) CHECK(std::fabs(c.mhz - step_mhz(step_of(c.mhz))) <= kStepMhz / 2);
    CHECK(step_of(0) == 0 && step_of(9000) == kSteps - 1);
}

TEST("each of 48 channels: one VTX is seen once and exactly on its channel") {
    std::array<std::thread, 4> threads;  // 12 channels each
    std::array<int, kChannels> wrong{};
    for (size_t t = 0; t < threads.size(); t++)
        threads[t] = std::thread([&, t] {
            for (size_t c = t; c < kChannels; c += threads.size()) {
                Band band(static_cast<int>(c));
                band.pass({{channels()[c].mhz + (c % 3) - 1., 25, c % 2 == 0}});  // cheap VTXs deviate
                const auto all = band.air.channels();
                wrong[c] = band.count(VRX_CHANNEL_VIDEO) != 1 || band.marked(VRX_CHANNEL_VIDEO) != 1 || all[c].state != VRX_CHANNEL_VIDEO || band.air.signals().size() != 1;
            }
        });
    for (std::thread &t : threads) t.join();
    for (size_t c = 0; c < kChannels; c++) {
        if (wrong[c]) std::printf("  %s\n", channels()[c].name().c_str());
        CHECK(!wrong[c]);
    }
}

TEST("level: a weak VTX is found, noise without a transmitter gives nothing") {
    for (const float snr : {8.f, 20.f, 38.f}) {
        Band band;
        band.pass({{mhz("R4"), snr}});
        CHECK(band.count(VRX_CHANNEL_VIDEO) == 1);
        if (band.count(VRX_CHANNEL_VIDEO) != 1) continue;
        const SignalView &s = band.air.signals()[0];
        CHECK(std::fabs(s.mhz - mhz("R4")) < 1.5);
        CHECK(std::fabs(s.level_db - snr) < 6);  // an 18 MHz band out of 40 and two receivers: 6 dB more
    }
    Band band;
    band.pass({}, [](Rails &, size_t, uint64_t, size_t) {});
    CHECK(band.air.signals().empty() && band.marked(VRX_CHANNEL_QUIET) == kChannels);
}

TEST("a channel out of two possible: the one the receiver is on, and it does not jump after that") {
    for (const char *name : {"F8", "R7"}) {  // both are 5880
        Band band(channel(name));
        band.pass({{5880, 25}});
        CHECK(band.air.channels()[static_cast<size_t>(channel(name))].state == VRX_CHANNEL_VIDEO);
        CHECK(band.marked(VRX_CHANNEL_VIDEO) == 1);
        const auto all = band.air.channels();
        for (size_t c = 0; c < kChannels; c++) {  // channel band 18 MHz
            const double away = std::fabs(channels()[c].mhz - 5880.);
            CHECK(static_cast<int>(c) == channel(name) || away == 9 || (all[c].state == VRX_CHANNEL_NEAR) == (away < 9));
        }
    }
    Band band;  // between A6 5765, R4 5769 and B3 5771
    int first = -1;
    for (const double away : {0., .8, -.6, .5}) {
        band.pass({{5768 + away, 25}});
        const int now = band.air.signals().empty() ? -2 : band.air.signals()[0].channel;
        if (first < 0) first = now;
        CHECK(now == first);
    }
}

TEST("two VTX: a move only to one at least 6 dB stronger") {
    const auto choice = [](float ours, float other) {
        Band band;
        band.pass({{mhz("R2"), ours}, {mhz("R6"), other}});
        CHECK(band.count(VRX_CHANNEL_VIDEO) == 2);
        CHECK(!band.air.signals().empty() && band.air.signals()[0].channel == channel(other > ours ? "R6" : "R2"));
        return band.air.strongest(channel("R2"));
    };
    CHECK(!choice(20, 24));
    CHECK(!choice(24, 20));
    CHECK(choice(20, 29) == channel("R6"));
    Band band;
    CHECK(!band.air.strongest(channel("R2")));
    band.pass({{mhz("R6"), 12}});
    CHECK(band.air.strongest(-1) == channel("R6") && band.air.strongest(channel("R2")) == channel("R6"));
    CHECK(!band.air.strongest(channel("R6")) && !band.air.strongest(channel("F6")));  // F6 is 3 MHz away: the same transmitter
}

TEST("two VTX 37 MHz apart, one 25 dB stronger: both are seen") {
    Band band;
    band.pass({{mhz("R3"), 38}, {mhz("R4"), 13}});
    CHECK(band.count(VRX_CHANNEL_VIDEO) == 2);
}

TEST("the trace of a very strong neighbor and its overlap 40 MHz away are not a second VTX") {
    const auto run = [](double away, float below, bool strong_first) {
        Air air;
        StepResult strong, weak;
        const double base = 5790;
        strong.mhz = step_mhz(step_of(base)), strong.videos = {{VRX_CHANNEL_VIDEO, base, 7, 45}};
        weak.mhz = step_mhz(step_of(base + away)), weak.videos = {{VRX_CHANNEL_VIDEO, base + away, 4, 45 - below}};
        air.add(strong_first ? strong : weak, Clock::now());
        air.add(strong_first ? weak : strong, Clock::now());
        return air.signals().size();
    };
    for (const bool order : {true, false}) {
        CHECK(run(21.7, 38, order) == 1);
        CHECK(run(40.5, 20, order) == 1);
        CHECK(run(-39.5, 20, order) == 1);
        CHECK(run(40, 10, order) == 2);
        CHECK(run(37, 25, order) == 2);
        CHECK(run(120, 38, order) == 2);
    }
}

TEST("the VTX was turned off: disappears after two passes, not at once") {
    Band band;
    band.pass({{mhz("R8"), 25}});
    band.pass({});
    CHECK(band.count(VRX_CHANNEL_VIDEO) == 1);
    band.pass({});
    CHECK(band.air.signals().empty() && band.marked(VRX_CHANNEL_QUIET) == kChannels);
}

TEST("moved to a neighboring channel: the old place does not stay next to the new one") {
    Band band;
    band.pass({{mhz("A8"), 25}});
    band.pass({{mhz("A7"), 25}}), band.pass({{mhz("A7"), 25}});
    CHECK(band.air.signals().size() == 1 && band.air.signals()[0].channel == channel("A7"));
}

TEST("Wi-Fi network: its own band on the map, not video; a wide interference is not a network") {
    SimBlock flat(17), wide(39);
    const auto network = [&](Rails &r, size_t n, uint64_t at, size_t s) {
        const double from = step_mhz(s);
        if (at % 40'000 < 12'000)
            for (const double c : {5500., 5520.})
                if (std::fabs(c - from) < 28) flat.add(r, n, kNoise * 6, (c - from) * 1e6, at + static_cast<uint64_t>(c) * 50);
    };
    Band band;
    band.pass({}, network);
    CHECK(band.air.signals().size() == 1);
    if (!band.air.signals().empty()) {
        const SignalView &s = band.air.signals()[0];
        CHECK(s.kind == VRX_CHANNEL_WIFI && s.mhz == 5510 && s.half_mhz == 20 && s.channel == -1);
        CHECK(band.air.channels()[static_cast<size_t>(channel("L5"))].state == VRX_CHANNEL_WIFI);
        CHECK(band.marked(VRX_CHANNEL_WIFI) == 1);
        // On the graph the network has no dip at the step boundary and does not go beyond its 40 MHz
        const auto db = band.air.spectrum();
        const auto at = [&](double f) { return db[static_cast<size_t>((f - kLowMhz) / kGridMhz)]; };
        for (const double f : {5494., 5503., 5515., 5525.}) CHECK(at(f) > 8);
        CHECK(at(5480) < 3 && at(5540) < 3);
        band.air.add({.mhz = step_mhz(0)}, band.now + Air::kWifiHold - 1s);
        CHECK(band.air.signals().size() == 1);
        band.air.add({.mhz = step_mhz(0)}, band.now + Air::kWifiHold + 1s);
        CHECK(band.air.signals().empty());  // it went silent
    }
    Band across;  // channel 5745 lies on both sides of the 5740 step boundary
    across.pass({}, [&](Rails &r, size_t n, uint64_t at, size_t s) {
        if (const double off = 5745 - step_mhz(s); at % 40'000 < 12'000 && std::fabs(off) < 28) flat.add(r, n, kNoise * 6, off * 1e6, at);
    });
    CHECK(across.air.signals().size() == 1 && across.air.signals()[0].mhz == 5745);
    for (const double f : {5738., 5742., 5752.}) CHECK(across.air.spectrum()[static_cast<size_t>((f - kLowMhz) / kGridMhz)] > 8);
    Band other;
    other.pass({}, [&](Rails &r, size_t n, uint64_t at, size_t) {
        if (at % 40'000 < 8'000) wide.add(r, n, kNoise * 1.6f, 0, at);
    });
    CHECK(other.air.signals().empty());
}

TEST("digital video: an even steady block without lines") {
    SimBlock block(27);
    Band band;
    band.pass({}, [&](Rails &r, size_t n, uint64_t at, size_t s) {
        if (const double off = mhz("R2") - step_mhz(s); std::fabs(off) < 28) block.add(r, n, kNoise * 7, off * 1e6, at);
    });
    CHECK(band.air.signals().size() == 1 && band.count(VRX_CHANNEL_DIGITAL) == 1);
    CHECK(band.air.channels()[static_cast<size_t>(channel("R2"))].state == VRX_CHANNEL_DIGITAL);
    CHECK(band.marked(VRX_CHANNEL_DIGITAL_NEAR) == 2);  // E1, E2
    CHECK(!band.air.strongest(-1));                     // auto search does not pick it
}

TEST("the graph has no gaps, and is empty before the first pass") {
    Band band;
    const auto gaps = [&] {
        const auto db = band.air.spectrum();
        return std::count_if(db.begin(), db.end(), [](float v) { return !std::isfinite(v); });
    };
    CHECK(gaps() == static_cast<long>(kPoints) && band.air.checked() == 0);
    StepResult one;
    one.mhz = step_mhz(5), one.steady.fill(1);
    band.air.add(one, band.now);
    CHECK(gaps() < static_cast<long>(kPoints) && gaps() > static_cast<long>(kPoints) / 2);
    CHECK(band.air.checked() < 48);
    band.pass({{mhz("R8"), 25}});
    CHECK(gaps() == 0 && band.air.checked() == 48);
}

TEST("a lost step: does not count as checked until the next pass adds it") {
    Band band;
    StepResult quiet;
    quiet.steady.fill(1), quiet.low.fill(0.7f);
    const size_t lost = step_of(mhz("R8"));
    for (size_t s = 0; s < kSteps; s++)
        if (quiet.mhz = step_mhz(s); s != lost) band.air.add(quiet, band.now);
    band.air.end_pass(band.now);
    CHECK(band.air.passes() == 1 && band.air.checked() < 48);
    const auto at = [&](const char *name) { return band.air.channels()[static_cast<size_t>(channel(name))].state; };
    CHECK(at("R8") == VRX_CHANNEL_UNCHECKED && at("R1") == VRX_CHANNEL_QUIET);
    band.pass({{mhz("R8"), 25}});
    CHECK(band.air.checked() == 48 && at("R8") == VRX_CHANNEL_VIDEO);
}

TEST("gain: quieter only around a near transmitter, and back") {
    Gains gains;
    const double home = step_mhz(step_of(mhz("R8")));
    const auto pass = [&](float input) {  // input: the input level, when there is one
        bool loud = false;
        for (size_t s = 0; s < kSteps; s++) {
            const float gain = gains.at(step_mhz(s));
            loud |= gains.heard(step_mhz(s), gain, step_mhz(s) == home ? std::min(gain + input, 0.f) : gain - 70);
        }
        return loud;
    };
    CHECK(!pass(-50) && gains.at(home) == Gains::kMost);
    CHECK(pass(-32));  // right next to it
    for (int k = 0; k < 4; k++) pass(-32);
    const float quiet = gains.at(home);
    CHECK(quiet - 32 < -6 && quiet - 32 > -22);
    CHECK(!pass(-32) && gains.at(home) == quiet);                               // stands still
    CHECK(gains.at(home - 60) == quiet && gains.at(home + 20) == quiet);        // traces of the strong transmitter
    CHECK(gains.at(home - 80) == Gains::kMost && gains.at(5745) == Gains::kMost);  // the rest is heard as without it
    CHECK(!gains.heard(home, -1, 0) && gains.at(home) == quiet);                // the gain is unknown
    for (int k = 0; k < 4; k++) pass(-90);
    CHECK(gains.at(home) == Gains::kMost);
}

TEST("a gain change between steps does not make noise a signal") {
    // After quiet steps near the transmitter at 5917 MHz the pass starts at 30 dB again
    const auto noise = [](double centre, float gain) {
        StepBanks step = record(centre, {});
        const float scale = std::pow(10.f, (gain + lost_sensitivity_db(gain) - 30) / 20);
        for (uint64_t &word : step.words) {
            uint64_t scaled = 0;
            for (int shift = 0; shift < 48; shift += 12) {
                const auto v = static_cast<float>(static_cast<int32_t>(static_cast<uint32_t>(word >> shift) << 20) >> 20);
                scaled |= (static_cast<uint64_t>(std::lround(v * scale)) & 0xFFF) << shift;
            }
            word = scaled;
        }
        step.gain_db = gain;
        return step;
    };
    Finder finder;
    Air air;
    for (int pass = 0; pass < 2; pass++) {
        for (const double centre : {5350., 5370., 5390., 5410., 5870., 5890., 5910.}) {
            const StepResult step = finder.analyse(noise(centre, centre > 5800 ? 13.3f : 30));
            CHECK(*std::max_element(step.steady.begin() + 40, step.steady.end() - 40) < 2);  // the middle 20 MHz: the map takes them
            air.add(step, Clock::now());
        }
        air.end_pass(Clock::now());
    }
    CHECK(air.signals().empty());
}

TEST("the level does not depend on the step gain: sensitivity is brought to 30 dB") {
    CHECK(lost_sensitivity_db(30) == 0 && lost_sensitivity_db(45) == 0 && lost_sensitivity_db(-1) == 0);
    CHECK(lost_sensitivity_db(3) == 12 && lost_sensitivity_db(5) == 12);
    for (float gain = 5; gain < 30; gain++) CHECK(lost_sensitivity_db(gain) > lost_sensitivity_db(gain + 1) && lost_sensitivity_db(gain) < 12.1f);
    Finder finder;
    StepBanks one = record(step_mhz(step_of(mhz("R4"))), {{mhz("R4"), 20}});
    const float known = finder.analyse(one).videos.at(0).level_db;
    one.gain_db = 15;
    CHECK(std::fabs(finder.analyse(one).videos.at(0).level_db - known - 6.4f) < 0.1f);
}

namespace {
// An access point beacon: 0.4 ms once every 102.4 ms on one 20 MHz channel. at: samples from the start of the part
auto beacon(double channel_mhz, double centre, float rms, uint64_t first) {
    static const SimBlock flat(17);
    return [=](Rails &r, size_t n, uint64_t at) {
        if (const double off = channel_mhz - centre; at >= first && at < first + 16'000 && std::fabs(off) < 28) flat.add(r, n, kNoise * rms, off * 1e6, at);
    };
}
}  // namespace

TEST("Wi-Fi beacon: one frame in one step is enough, whichever side it is on") {
    // Both places in a pair, regular video pass steps and a part at whose boundary the frame is cut
    const struct { double channel, centre; bool wifi; uint64_t first; } cases[] = {
        {5500, 5510, true, 100'000}, {5520, 5510, true, 100'000}, {5745, 5755, true, 300'000}, {5765, 5755, true, 300'000},
        {5745, 5750, false, 200'000}, {5500, 5490, false, 200'000}, {5885, 5875, true, kStepBanks * kBankSamples - 10'000}};
    for (const auto &c : cases) {
        Finder finder;
        Air air;
        StepBanks step = record(c.centre, {}, beacon(c.channel, c.centre, 5, c.first));
        step.wifi = c.wifi;
        air.add(finder.analyse(step), Clock::now());
        const auto &all = air.signals();
        CHECK(all.size() == 1 && all[0].kind == VRX_CHANNEL_WIFI && all[0].mhz == c.channel && all[0].half_mhz == 10);
        CHECK(air.networks() == static_cast<int>(all.size()));
    }
}

TEST("Wi-Fi beacon: a weak one is not lost, an even weaker one only confirms an already known network") {
    const auto run = [](Finder &finder, Air &air, float over_db, Time at) {  // over_db: excess over noise in the channel
        const float rms = std::sqrt(std::pow(10.f, over_db / 10) * 17 / 40);
        StepBanks step = record(5755, {}, beacon(5745, 5755, rms, 200'000));
        step.wifi = true;
        air.add(finder.analyse(step), at);
        return air.networks();
    };
    const Time start = Clock::now();
    for (int k = 0; k < 5; k++) {
        Finder finder;
        Air air;
        CHECK(run(finder, air, 2, start) == 1 && air.signals()[0].mhz == 5745);
        // On the graph too. Because of noise a single point wanders from 1.9 to 6.4 dB, the channel average from 4.6 to 5.2
        const auto graph = air.spectrum();
        const auto middle = graph.begin() + static_cast<ptrdiff_t>((5745 - kLowMhz) / kGridMhz);
        CHECK(std::accumulate(middle - 28, middle + 29, 0.f) / 57 > 4);
        CHECK(run(finder, air, -1.5f, start + Air::kWifiHold - 10s) == 1);
        CHECK(run(finder, air, -20, start + Air::kWifiHold + 40s) == 1);  // already holds a weak one
        Air empty;
        CHECK(run(finder, empty, -1.5f, start) == 0);
    }
}

TEST("Wi-Fi beacon: a wide interference, half a channel and strong neighboring frames do not become a network") {
    const SimBlock wide(39), half(8);
    const auto run = [](double centre, const std::function<void(Rails &, size_t, uint64_t)> &more) {
        Finder finder;
        Air air;
        StepBanks step = record(centre, {}, more);
        step.wifi = true;
        air.add(finder.analyse(step), Clock::now());
        return air.signals().size();
    };
    CHECK(run(5755, [&](Rails &r, size_t n, uint64_t at) { if (at % 40'000 < 8'000) wide.add(r, n, kNoise * 4, 0, at); }) == 0);
    CHECK(run(5755, [&](Rails &r, size_t n, uint64_t at) { if (at % 40'000 < 8'000) half.add(r, n, kNoise * 6, -10e6, at); }) == 0);
    CHECK(run(5755, beacon(5785, 5755, 20, 100'000)) == 0);  // its channel does not fit into this step
    // A very strong signal outside the range leaves a trace in the middle of the step, wherever it is. A narrow steady line nearby
    const SimBlock narrow(8), middle(16), broad(26), line(0.6);
    CHECK(run(5870, [&](Rails &r, size_t n, uint64_t at) {
              line.add(r, n, kNoise * 2, 8.5e6, at);
              if (at < 100'000 || at >= 118'000) return;
              for (const SimBlock *part : {&narrow, &middle, &broad}) part->add(r, n, kNoise * 0.9f, 0, at);
          }) == 0);
}

TEST("Wi-Fi beacon: a very strong network does not mark the neighboring channel, and a real weaker one next to it is seen") {
    // A network at 42 dB and a step next to it: level above noise every 2.5 MHz. Measured on a T3U Plus, the router 30 MHz from the middle
    constexpr std::array<float, 16> kSkirt{35, 35, 34, 32, 31, 30, 28, 26, 23, 19, 17, 15, 14, 13, 15, 30};
    // A spectrum of 16 bands from -20 MHz. As in the chip, the signal passes the same filter as the noise: it falls off toward the edges
    const auto shaped = [](const std::array<float, 16> &over_db) -> std::function<void(Rails &, size_t, uint64_t)> {
        constexpr float kFilter[] = {-5.6f, -3.5f, -2, -1, -0.4f, 0, 0, 0.5f};
        const auto block = std::make_shared<SimBlock>(2.5);
        return [=](Rails &r, size_t n, uint64_t at) {
            if (at < 200'000 || at >= 216'000) return;
            for (int k = 0; k < 16; k++)
                if (const float db = over_db[static_cast<size_t>(k)]; db > 0)
                    block->add(r, n, kNoise * std::pow(10.f, (db + kFilter[std::min(k, 15 - k)]) / 20) / 4, (-18.75 + 2.5 * k) * 1e6, at);
        };
    };
    const auto step = [&](double centre, const std::array<float, 16> &over_db) {
        Finder finder;
        StepBanks banks = record(centre, {}, shaped(over_db));
        banks.wifi = true;
        return finder.analyse(banks);
    };
    // Network 5805 in its own step, its trace in the adjacent one: like a frame at 5825
    const StepResult strong = step(5795, {0, 0, 0, 0, 0, 0, 0, 0, 0, 42, 42, 44, 43, 43, 41, 0}), trace = step(5835, kSkirt),
                     weak = step(5835, {0, 28, 28, 28, 28, 28, 28});
    CHECK(strong.frames.size() == 1 && trace.frames.size() == 1 && weak.frames.size() == 1);
    if (strong.frames.empty() || trace.frames.empty() || weak.frames.empty()) return;
    CHECK(trace.frames[0].channel == 4 && trace.frames[0].lean_db < -5);
    CHECK(std::fabs(strong.frames[0].lean_db) < 2 && std::fabs(weak.frames[0].lean_db) < 2);

    const Time now = Clock::now();
    const auto marked = [](const Air &air, double mhz) {
        return std::ranges::any_of(air.signals(), [&](const SignalView &s) { return std::fabs(s.mhz - mhz) < s.half_mhz; });
    };
    for (const bool first : {true, false}) {
        Air air;
        air.add(first ? strong : trace, now), air.add(first ? trace : strong, now + 1s);
        CHECK(marked(air, 5805) && !marked(air, 5825));
        air.add(trace, now + 20s);
        CHECK(marked(air, 5805) && !marked(air, 5825));
    }
    Air both;
    both.add(strong, now), both.add(weak, now + 1s);
    CHECK(marked(both, 5805) && marked(both, 5825));

    // The same on both sides: the trace slopes toward the strong network, another slope or a small level difference does not give it away
    const auto networks = [&](int channel, float power, float lean) {
        Air air;
        air.add({.mhz = 5795, .wifi = true, .frames = {{1, 3, 10000, 0}}}, now);
        air.add({.mhz = 5795, .wifi = true, .frames = {{1, channel, power, lean}}}, now + 1s);
        return air.networks();
    };
    CHECK(networks(4, 1000, -8) == 1 && networks(2, 1000, 8) == 1);
    CHECK(networks(4, 1000, 8) == 2 && networks(2, 1000, -8) == 2);
    CHECK(networks(4, 1000, -2) == 2 && networks(2, 1000, 2) == 2);
    CHECK(networks(4, 5000, -8) == 2 && networks(5, 1000, -8) == 2);
    // A real flat beacon on a channel where there was a trace before stays a network even after a new trace
    Air later;
    later.add({.mhz = 5795, .wifi = true, .frames = {{1, 4, 1000, -8}}}, now);
    later.add({.mhz = 5795, .wifi = true, .frames = {{1, 4, 800, 0}}}, now + 1s);
    later.add({.mhz = 5795, .wifi = true, .frames = {{1, 3, 10000, 0}, {1, 4, 1000, -8}}}, now + 2s);
    CHECK(later.networks() == 2);
}

// What the map knows about the networks at 5735-5895 MHz. A channel here: the k-th 20 MHz from 5735
struct Networks {
    Air air;
    Time start = Clock::now();
    void load(double at_s, int from, int end, float power = 100) {  // edges and bursts from different steps
        const Time at = when(at_s);
        air.add({.mhz = 5735. + 20 * from, .edges = {{1, from, true, power}}}, at);
        for (int k = from; k < end; k++) air.add({.mhz = 5745. + 20 * k, .bursts = {{1, k, power}}}, at);
        air.add({.mhz = 5735. + 20 * end, .edges = {{1, end, false, power}}}, at);
    }
    void beacon(double at_s, int k, float power = 100, float lean_db = 0) { air.add({.mhz = 5755, .wifi = true, .frames = {{1, k, power, lean_db}}}, when(at_s)); }
    void quiet(double at_s) { air.add({.mhz = step_mhz(0)}, when(at_s)); }
    Time when(double s) const { return start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(s)); }
    // Every network from the lowest: a letter per 20 MHz, '#' heard lately, '.' silent. "0##.. 4#": 80 MHz from 5735 and 20 from 5815
    std::string map() const {
        std::vector<std::pair<int, std::string>> all;
        for (const SignalView &s : air.signals()) {
            std::string one;
            for (int k = 0; k < std::lround(s.half_mhz / 10); k++) one += s.idle >> k & 1 ? '.' : '#';
            all.emplace_back(static_cast<int>(std::lround((s.mhz - static_cast<double>(s.half_mhz) - 5735) / 20)), one);
        }
        std::sort(all.begin(), all.end());
        std::string text;
        for (const auto &[from, one] : all) text += (text.empty() ? "" : " ") + std::to_string(from) + one;
        return text;
    }
    ChannelView at(const char *name) const { return air.channels()[static_cast<size_t>(channel(name))]; }
};

TEST("Wi-Fi network: without load everything but the beacon dims, then leaves; a new scan keeps the rest") {
    Networks all;
    for (size_t k = 0; k < kSteps; k++) all.air.add({.mhz = step_mhz(k)}, all.start);
    all.load(0, 0, 4);
    CHECK(all.map() == "0####");
    for (double t = 15; t <= 165; t += 15) {
        all.beacon(t, 1);
        CHECK(all.map() == (t <= 45 ? "0####" : "0.#.."));
    }
    // F2 is where the beacon is, F1 is next to it, B1 is outside
    CHECK(all.at("F2").state == VRX_CHANNEL_WIFI && !all.at("F2").idle);
    CHECK(all.at("F1").state == VRX_CHANNEL_WIFI && all.at("F1").idle);
    CHECK(all.at("B1").state == VRX_CHANNEL_QUIET && !all.at("B1").idle);
    all.air.clear();
    all.quiet(166);
    CHECK(all.map() == "0.#.." && all.air.steps() == 1 && all.air.checked() == 0);
    all.quiet(181);
    CHECK(all.map() == "1#");
    all.load(200, 0, 4);
    CHECK(all.map() == "0####");  // the load is back
    all.quiet(381);
    CHECK(all.map().empty());
    Networks one;  // an edge alone tells that its side is alive
    one.load(0, 0, 4);
    one.air.add({.mhz = 5730, .edges = {{1, 0, true, 100}}}, one.when(60));
    CHECK(one.map() == "0#...");
    one.air.add({.mhz = 5810, .edges = {{1, 4, false, 100}}}, one.when(120));
    CHECK(one.map() == "0...#");
}

TEST("Wi-Fi network: neighbors do not grow into one, only the widths of the standard exist") {
    const auto map = [](std::initializer_list<std::pair<int, int>> loads, double apart = 0.5) {
        Networks all;
        double at = 0;
        for (const auto &[from, end] : loads) all.load(at, from, end), at += apart;
        return all.map();
    };
    CHECK(map({{0, 1}}) == "0#" && map({{4, 6}}) == "4##" && map({{4, 8}}) == "4####" && map({{0, 8}}) == "0########");
    // Side by side at the same time, in either order
    CHECK(map({{0, 4}, {4, 6}}) == "0#### 4##" && map({{4, 6}, {0, 4}}) == "0#### 4##");
    CHECK(map({{0, 1}, {1, 2}}) == "0# 1#" && map({{0, 2}, {2, 4}}) == "0## 2##" && map({{0, 4}, {4, 8}}) == "0#### 4####");
    // 60 MHz is a network of 80 whose last part has not been heard; 40 in the wrong place are two of 20
    CHECK(map({{0, 3}}) == "0###." && map({{1, 4}}) == "0.###" && map({{1, 3}}) == "1# 2#");
    // Seen live: a beacon, then a stretch of 60 MHz, then of 100 over the end of it. It used to stay as one network of 140
    Networks all;
    all.beacon(3, 0, 10), all.load(100, 0, 3, 8000), all.load(200, 2, 7, 16000);
    CHECK(all.map() == "0..## 4###.");
    for (double t = 215; t < 400; t += 15) all.beacon(t, 0, 10);
    CHECK(all.map() == "0#");
}

TEST("Wi-Fi network: a trace of a strong neighbor does not keep a silent one") {
    for (const bool strong : {false, true}) {
        Networks all;
        all.beacon(0, 4, 1000);
        for (double t = 15; t <= 165; t += 15) {
            if (strong) all.air.add({.mhz = 5795, .wifi = true, .bursts = {{1, 3, 10000}}}, all.when(t));
            all.beacon(t, 4, 1000, -8);
        }
        CHECK(all.map() == (strong ? "4." : "4#"));
    }
}

TEST("interference over the whole step is not digital video, even if the neighboring steps are quiet") {
    const SimBlock wide(39);
    for (const size_t noisy : {size_t{0}, size_t{12}, kSteps - 1}) {
        Band band;
        for (int pass = 0; pass < 2; pass++)
            band.pass({}, [&](Rails &r, size_t n, uint64_t at, size_t s) { if (s == noisy) wide.add(r, n, kNoise * 4, 0, at); });
        CHECK(band.air.signals().empty());
    }
}

TEST("disappearance and digital video are seen right after their step, not at the end of the pass") {
    SimBlock block(27);
    const auto digital = [&](Rails &r, size_t n, uint64_t at, size_t s) {
        if (const double off = mhz("R2") - step_mhz(s); std::fabs(off) < 28) block.add(r, n, kNoise * 7, off * 1e6, at);
    };
    Band band;
    band.pass({{mhz("R4"), 25}});
    Finder finder;
    const auto step = [&](size_t s, bool on) {
        band.air.add(finder.analyse(record(step_mhz(s), {}, on ? std::function<void(Rails &, size_t, uint64_t)>([&](Rails &r, size_t n, uint64_t at) { digital(r, n, at, s); }) : nullptr)), band.now);
    };
    for (size_t s = 0; s <= step_of(5740); s++) step(s, true);
    CHECK(band.count(VRX_CHANNEL_DIGITAL) == 1 && band.count(VRX_CHANNEL_VIDEO) == 1);
    for (size_t s = step_of(5740) + 1; s < kSteps; s++) step(s, true);
    band.air.end_pass(band.now);
    for (size_t s = 0; s <= step_of(mhz("R4")) + 1; s++) step(s, true);  // the second pass without R4 is still running
    CHECK(band.count(VRX_CHANNEL_VIDEO) == 0 && band.count(VRX_CHANNEL_DIGITAL) == 1);
}

TEST("a lost step does not prove the transmitter is gone") {
    Band band;
    band.pass({{mhz("R4"), 25}});
    StepResult quiet;
    quiet.steady.fill(1), quiet.low.fill(0.7f);
    for (int pass = 0; pass < 4; pass++) {
        for (size_t s = 0; s < kSteps; s++)
            if (quiet.mhz = step_mhz(s); s != step_of(mhz("R4"))) band.air.add(quiet, band.now);
        band.air.end_pass(band.now);
    }
    CHECK(band.count(VRX_CHANNEL_VIDEO) == 1);
}

namespace {
struct Rig {
    std::atomic<int> changes{0};
    Scanner scanner{[this] { changes++; }};
    uint32_t run = 0;
    // Banks of one step of the current round
    void play(size_t step, const StepBanks &from, size_t first, size_t last, uint32_t pass = 0, bool anew = true, int plan = -1) {
        run += anew;
        const Plan now = scanner.plan();
        for (size_t b = first; b < last; b++)
            scanner.push(&from.words[b % kStepBanks * kBankSamples], kBankSamples,
                         {.sample_rate = 40e6, .centre_hz = now.steps[step].freq_hz, .run = run, .paths = 2, .gain_db = now.steps[step].gain_db, .step = static_cast<int>(step), .pass = pass,
                          .plan = plan < 0 ? now.id : static_cast<uint32_t>(plan)});
    }
    bool wait(int until) {
        for (int k = 0; k < 400 && changes < until; k++) std::this_thread::sleep_for(5ms);
        return changes == until;
    }
    // A whole pass of the current round. A step waits for the analysis of the previous one
    void pass(const StepBanks &from, uint32_t number) {
        const Plan now = scanner.plan();
        for (size_t s = 0; s < now.steps.size(); s++)
            for (int part = 0; part < now.parts(); part++) {
                const int before = changes;
                play(s, from, static_cast<size_t>(part) * kStepBanks, static_cast<size_t>(part + 1) * kStepBanks, number, part == 0);
                CHECK(wait(before + 1));
            }
    }
};
}  // namespace

TEST("scanner: gathers steps from banks, after a new scan starts it ignores the old one") {
    Rig rig;
    rig.scanner.begin(-1, false);
    const size_t home = step_of(mhz("R8"));
    const StepBanks video = record(step_mhz(home), {{mhz("R8"), 25}});
    rig.play(home, video, 0, kStepBanks + 5);  // extra banks add nothing
    CHECK(rig.wait(1));
    CHECK(rig.scanner.signals().size() == 1 && rig.scanner.progress().steps == 1 && rig.scanner.progress().checked > 0);
    CHECK(rig.scanner.progress().mhz == step_mhz(home) + 10);
    rig.play(home, video, 0, 10);  // a cut-off step
    rig.play(home, video, 0, kStepBanks);
    CHECK(rig.wait(2));
    const auto old = static_cast<int>(rig.scanner.plan().id);
    rig.play(home, video, 0, 40);
    rig.scanner.begin(-1, false);
    CHECK(rig.scanner.signals().empty() && rig.scanner.progress().steps == 0 && static_cast<int>(rig.scanner.plan().id) != old);
    rig.play(home, video, 40, kStepBanks, 0, false, old);
    rig.play(home, video, 0, kStepBanks, 0, true, old);
    std::this_thread::sleep_for(50ms);
    CHECK(rig.changes == 2);
}

TEST("scanner: after the first pass listens to Wi-Fi, then video again; auto search only video") {
    const StepBanks noise = record(5350, {});
    Rig map;
    map.scanner.begin(-1, true);
    CHECK(!map.scanner.plan().wifi && map.scanner.plan().steps.size() == kSteps);
    map.pass(noise, 0);
    CHECK(map.scanner.progress().passes == 1 && map.scanner.progress().done == 1 && map.scanner.progress().checked == 48);
    const Plan wifi = map.scanner.plan();
    CHECK(wifi.wifi && wifi.steps.size() == kWifiCentres.size() && wifi.step_s > 0.1024);
    map.pass(noise, 0);
    CHECK(map.scanner.progress().passes == 1 && map.scanner.progress().done == 1);
    const Plan video = map.scanner.plan();
    CHECK(!video.wifi && video.id != wifi.id);
    map.pass(noise, 0), map.pass(noise, 1);
    CHECK(map.scanner.plan().id == video.id && map.scanner.progress().passes == 3);  // the round is the same: the source goes on without a pause
    Rig search;
    search.scanner.begin(-1, false);
    const uint32_t id = search.scanner.plan().id;
    search.pass(noise, 0), search.pass(noise, 1);
    CHECK(search.scanner.plan().id == id);
}

TEST("sweep for wifi-sdr: groups with the same gain, a shared step number") {
    RadioSettings s;
    s.plan = 7, s.step_s = 3 * 204.8e-6;
    for (const float gain : {30.f, 30.f, 18.f, 30.f}) s.steps.push_back({5350e6 + 20e6 * static_cast<double>(s.steps.size()), gain});
    Tour tour(s);
    CHECK(!tour.empty() && tour.plan() == 7 && tour.group().hz.size() == 2 && tour.group().gain_db == 30);
    uint32_t run = 0;
    std::vector<int> steps;
    std::vector<uint32_t> passes;
    int groups = 0;
    const auto play = [&] {  // like wifi-sdr: lap after lap until it gets another list
        const Tour::Group group = tour.group();
        for (uint32_t pass = 0;; pass++)
            for (size_t k = 0; k < group.hz.size(); k++) {
                run++;
                for (int bank = 0; bank < 3; bank++) {
                    const auto place = tour.bank(run, static_cast<int>(k), pass, group.hz[k], group.gain_db + 0.4, 204.8e-6);
                    if (bank == 0) steps.push_back(place.step), passes.push_back(place.pass);
                    if (place.next) return void(groups++);
                }
            }
    };
    for (int k = 0; k < 6; k++) play();
    CHECK((steps == std::vector<int>{0, 1, 2, 3, 0, 1, 2, 3}) && (passes == std::vector<uint32_t>{0, 0, 0, 0, 1, 1, 1, 1}) && groups == 6);
    CHECK(tour.bank(99, 0, 0, 5900e6, 30, 204.8e-6).step == -1);  // a bank of the previous round
    CHECK(tour.bank(99, 0, 0, 5350e6, 18, 204.8e-6).step == -1);
    const auto missed = tour.bank(100, 0, 1, 5350e6, 30, 204.8e-6);  // the group went to the second lap
    CHECK(missed.step == -1 && missed.next && tour.group().first == 2);

    s.steps.assign(3, {5350e6, 30});
    Tour same(s);  // one group: wifi-sdr counts the laps itself
    const auto place = same.bank(1, 2, 5, 5350e6, 30.4, 204.8e-6);
    CHECK(place.step == 2 && place.pass == 5 && !place.next);
    CHECK(Tour().empty() && Tour().bank(1, 0, 0, 0, 0, 1).step == -1);
}

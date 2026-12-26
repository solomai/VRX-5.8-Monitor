// SPDX-License-Identifier: GPL-2.0-only
#include "source/sim_source.h"

#include <cmath>
#include <memory>
#include <random>
#include <vector>

#include "platform/threads.h"
#include "source/sim_air.h"
#include "source/sim_signal.h"

namespace vrx {

namespace {
constexpr double kBankSeconds = kBankSamples / SimSignal::kSampleRate;
}

SimSource::SimSource(const vrx_sim &sim, Faults faults, std::optional<RadioSettings> radio) : sim_(sim), radio_(std::move(radio)), faults_(faults) {}

void SimSource::set(const vrx_sim &sim) {
    std::lock_guard lock(mutex_);
    sim_ = sim;
}

vrx_sim SimSource::settings() const {
    std::lock_guard lock(mutex_);
    return sim_;
}

void SimSource::tune(const RadioSettings &settings) {
    std::lock_guard lock(mutex_);
    if (radio_) radio_ = settings;
}

RadioSettings SimSource::radio() const {
    std::lock_guard lock(mutex_);
    return *radio_;
}

void SimSource::run() {
    radio_ ? play_air() : play_one();  // tune() does not turn the air on, so it can be checked without the lock
    if (!stopping()) set_status(VRX_LINK_ENDED);
}

// Retuning takes as long as on the adapter; the band center sits on a 5 MHz grid
void SimSource::play_air() {
    constexpr double kRetune = 0.02;
    SimAir air;
    std::vector<uint64_t> words(kBankSamples);
    std::optional<Pacer> pacer;
    RadioSettings now;
    BankInfo info{.sample_rate = SimSignal::kSampleRate, .paths = 2};
    size_t step = 0, step_banks = 0, banks = 0;
    double delivered_s = 0;
    set_status(VRX_LINK_RUNNING);
    while (more(delivered_s)) {
        const RadioSettings wanted = radio();
        const bool stepping = !wanted.steps.empty();
        const bool changed = !pacer || wanted.freq_hz != now.freq_hz || wanted.plan != now.plan || stepping == now.steps.empty();
        if (changed || (stepping && banks == step_banks)) {
            if (changed) step = 0, info.pass = 0;
            else if (++step == wanted.steps.size()) step = 0, info.pass++;
            now = wanted;
            const double freq = stepping ? now.steps[step].freq_hz : now.freq_hz;
            info.centre_hz = std::round(freq / 5e6) * 5e6, info.shift_hz = freq - info.centre_hz;
            info.step = stepping ? static_cast<int>(step) : -1, info.plan = now.plan;
            info.run++, info.lost = 0;
            step_banks = static_cast<size_t>(std::ceil(now.step_s / kBankSeconds)), banks = 0;
            if (pacer && faults_.paced) platform::sleep_until(Clock::now() + seconds(kRetune));
            air.skip(static_cast<size_t>(kRetune * SimSignal::kSampleRate));
            delivered_s += kRetune;
            pacer.emplace(kBankSeconds, faults_.paced);
        }
        uint32_t skipped;
        info.captured = pacer->next(skipped);
        air.skip(size_t{skipped} * kBankSamples);
        info.lost += skipped;
        delivered_s += kBankSeconds * (skipped + 1);
        air.next(words.data(), words.size(), info.centre_hz, settings());
        deliver(words.data(), words.size(), info);
        info.lost = 0, banks++;
    }
}

void SimSource::play_one() {
    std::unique_ptr<SimSignal> signal;
    std::vector<uint64_t> words(kBankSamples);
    std::mt19937 random(7);
    std::uniform_real_distribution<double> chance;
    std::unique_ptr<Pacer> pacer;
    bool pal = false;
    double delivered_s = 0, stall_at = faults_.stall_every_s;
    BankInfo info{.sample_rate = SimSignal::kSampleRate, .centre_hz = 5800e6, .paths = 2};

    while (more(delivered_s)) {
        const vrx_sim sim = settings();
        if (!signal || pal != (sim.pal != 0)) {  // a new standard is a new transmitter: the stream starts over
            pal = sim.pal != 0;
            signal = std::make_unique<SimSignal>(pal);
            pacer = std::make_unique<Pacer>(kBankSeconds, faults_.paced);
            info.run++;
            info.lost = 0;
            set_status(VRX_LINK_RUNNING);
        }
        uint32_t skipped;
        info.captured = pacer->next(skipped);
        signal->skip(size_t{skipped} * kBankSamples);
        info.lost += skipped;
        delivered_s += kBankSeconds * (skipped + 1);
        if (stall_at > 0 && delivered_s >= stall_at) {
            stall_at += faults_.stall_every_s;
            platform::sleep_until(Clock::now() + seconds(faults_.stall_ms / 1000));
        }
        if (faults_.lose > 0 && chance(random) < faults_.lose) {
            signal->skip(kBankSamples);
            info.lost++;
            continue;
        }
        info.shift_hz = sim.offset_hz;
        signal->next(words.data(), words.size(), sim);
        deliver(words.data(), words.size(), info);
        info.lost = 0;
    }
}

}  // namespace vrx

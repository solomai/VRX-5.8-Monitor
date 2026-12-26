// SPDX-License-Identifier: GPL-2.0-only
#include "scan/scanner.h"

#include <algorithm>
#include <utility>

#include "platform/threads.h"

namespace vrx::scan {

Scanner::Scanner(std::function<void()> changed) : changed_(std::move(changed)) {
    choose(false, true);
    thread_ = std::thread([this] { run(); });
}

Scanner::~Scanner() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_one();
    thread_.join();
}

void Scanner::begin(int favourite, bool networks) {
    std::lock_guard lock(mutex_);
    waiting_ = false;
    air_.clear(favourite);
    gains_ = {}, progress_ = {};
    networks_ = networks, since_wifi_ = kWifiEvery, loud_ = 0;
    choose(false, true);
}

Plan Scanner::plan() const {
    std::lock_guard lock(mutex_);
    return plan_;
}

void Scanner::choose(bool wifi, bool anew) {
    Plan next{.id = plan_.id, .wifi = wifi, .steps = {}, .step_s = wifi ? kWifiSeconds : kStepSeconds};
    const auto add = [&](double mhz) { next.steps.push_back({mhz * 1e6, gains_.at(mhz)}); };
    if (wifi)
        for (const int mhz : kWifiCentres) add(mhz);
    else
        for (size_t s = 0; s < kSteps; s++) add(step_mhz(s));
    if (!anew && next.wifi == plan_.wifi && next.steps == plan_.steps) return;  // the same round: the source goes on without a pause
    next.id++;
    plan_ = std::move(next);
}

void Scanner::push(const uint64_t *words, size_t count, const BankInfo &info) {
    if (count != kBankSamples) return;
    if (info.run != filling_run_) {
        // A few banks may have been lost, most of them are enough for analysis
        if (filling_.part < filling_parts_ && filling_.lost.size() >= kStepBanks * 3 / 4) hand_over();
        filling_run_ = info.run;
        {
            std::lock_guard lock(mutex_);
            filling_parts_ = info.plan == plan_.id ? plan_.parts() : 0;
            filling_.wifi = plan_.wifi;
        }
        start_part(info, 0);
    }
    if (filling_.part >= filling_parts_) return;
    filling_.words.insert(filling_.words.end(), words, words + count);
    filling_.lost.push_back(info.lost);
    if (filling_.lost.size() < kStepBanks) return;
    const int part = filling_.part;
    const bool wifi = filling_.wifi;
    hand_over();
    filling_.wifi = wifi;
    start_part(info, part + 1);
}

void Scanner::start_part(const BankInfo &info, int part) {
    filling_.mhz = (info.centre_hz + info.shift_hz) / 1e6;
    filling_.plan = info.plan, filling_.pass = info.pass, filling_.step = static_cast<size_t>(info.step), filling_.part = part;
    filling_.paths = info.paths, filling_.gain_db = info.gain_db;
    filling_.words.clear(), filling_.lost.clear();
}

void Scanner::hand_over() {
    {
        std::lock_guard lock(mutex_);
        progress_.late += waiting_;
        std::swap(filling_, ready_);
        waiting_ = true;
    }
    wake_.notify_one();
}

void Scanner::end_pass(Time now) {
    pass_.ended = true;
    if (plan_.wifi) {
        since_wifi_ = 0;
        return choose(false, false);
    }
    // A pass that lost many steps does not prove there are no transmitters
    if (pass_.steps >= plan_.steps.size() * 9 / 10) air_.end_pass(now);
    progress_.loud = pass_.loud;
    loud_ = pass_.loud ? loud_ + 1 : 0, since_wifi_++;
    // Until the gain is guessed, there are false signals next to a strong transmitter: one more video pass first
    choose(networks_ && since_wifi_ > kWifiEvery && (loud_ == 0 || loud_ > 1), false);
}

void Scanner::run() {
    platform::name_thread("vrx-scan", platform::Priority::High);
    Finder finder;
    StepBanks step;
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || waiting_; });
            if (stop_) return;
            std::swap(step, ready_);
            waiting_ = false;
            if (step.plan != plan_.id) continue;
        }
        const StepResult result = finder.analyse(step);
        {
            std::lock_guard lock(mutex_);
            if (step.plan != plan_.id || step.step >= plan_.steps.size()) continue;
            const Time now = Clock::now();
            if (pass_.plan != step.plan || pass_.number != step.pass) {
                if (pass_.plan == step.plan && !pass_.ended) end_pass(now);  // its last step was lost
                pass_ = {.plan = step.plan, .number = step.pass, .steps = 0, .loud = false, .ended = false};
            }
            const size_t steps = plan_.steps.size();
            const int parts = plan_.parts();
            if (step.plan == plan_.id) {  // otherwise this step is from a round that will not happen
                if (!result.wifi) pass_.loud |= gains_.heard(step.mhz, step.gain_db, result.loudest_db);
                pass_.steps++;
                air_.add(result, now);
                progress_.gain_db = step.gain_db;
                progress_.done = (static_cast<float>(step.step) + static_cast<float>(step.part + 1) / static_cast<float>(parts)) / static_cast<float>(steps);
                progress_.mhz = step.mhz + (result.wifi ? kStepMhz : kStepMhz / 2);
                if (step.step + 1 == steps && step.part + 1 == parts) end_pass(now);
            }
            progress_.steps = air_.steps(), progress_.passes = air_.passes(), progress_.checked = air_.checked();
            progress_.videos = air_.videos(), progress_.networks = air_.networks();
        }
        if (changed_) changed_();
    }
}

Scanner::Progress Scanner::progress() const {
    std::lock_guard lock(mutex_);
    return progress_;
}
std::array<ChannelView, kChannels> Scanner::channels() const {
    std::lock_guard lock(mutex_);
    return air_.channels();
}
std::vector<SignalView> Scanner::signals() const {
    std::lock_guard lock(mutex_);
    return air_.signals();
}
std::array<float, kPoints> Scanner::spectrum() const {
    std::lock_guard lock(mutex_);
    return air_.spectrum();
}
std::optional<int> Scanner::strongest(int current) const {
    std::lock_guard lock(mutex_);
    return air_.strongest(current);
}

}  // namespace vrx::scan

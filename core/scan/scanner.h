// SPDX-License-Identifier: GPL-2.0-only
// Collects the banks of a step in the source thread, analyzes them in its own, keeps the picture of the air and decides where to listen next.
#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

#include "scan/air.h"
#include "source/bank.h"

namespace vrx::scan {

// Step gains. Sensitivity is best at 30 dB, while a nearby transmitter overloads the receiver. It gets quieter only around
// that transmitter: otherwise the rest of the range would be heard 5–12 dB worse.
class Gains {
public:
    static constexpr float kMost = 30, kLeast = 5;  // dB
    static constexpr double kReach = 60;            // MHz: within this range a strong transmitter leaves traces inside the receiver itself

    Gains() { wanted_.fill(kMost); }
    // A video pass step. loudest: level relative to the ADC full scale. true: overloaded, it will be quieter next time
    bool heard(double mhz, float gain, float loudest) {
        if (gain < 0) return false;
        float &wanted = wanted_[step_of(mhz)];
        if (loudest > kLoud || loudest < kQuiet) wanted = std::clamp(gain + kTarget - loudest, kLeast, kMost);
        return wanted < gain - 1;
    }
    float at(double mhz) const {
        float least = kMost;
        for (size_t s = 0; s < kSteps; s++)
            if (std::fabs(step_mhz(s) - mhz) <= kReach) least = std::min(least, wanted_[s]);
        return least;
    }

private:
    static constexpr float kLoud = -6, kTarget = -14, kQuiet = -22;
    std::array<float, kSteps> wanted_{};
};

class Scanner {
public:
    // changed: a step was analyzed, plan() may have changed too. Called by the scanner thread.
    explicit Scanner(std::function<void()> changed);
    ~Scanner();
    Scanner(const Scanner &) = delete;
    Scanner &operator=(const Scanner &) = delete;

    void begin(int favourite, bool networks);  // start with a clean picture. networks: Wi-Fi passes too
    Plan plan() const;                         // what the source should go through
    void push(const uint64_t *words, size_t count, const BankInfo &info);  // source thread: only copies

    struct Progress {
        uint32_t steps = 0, passes = 0;
        int checked = 0;     // channels already measured
        uint32_t late = 0;   // steps the analysis did not manage to take
        float gain_db = -1;  // at the last step
        float done = 0;      // progress of the current pass, also for Wi-Fi
        double mhz = 0;      // below this frequency the current pass has already updated the picture
        bool loud = false;   // the last pass overloaded the receiver, the next one is quieter
        int videos = 0;      // analog video transmitters
        int networks = 0;    // Wi-Fi networks
    };
    Progress progress() const;
    std::array<ChannelView, kChannels> channels() const;
    std::vector<SignalView> signals() const;
    std::array<float, kPoints> spectrum() const;
    std::optional<int> strongest(int current) const;

private:
    static constexpr int kWifiEvery = 12;  // video passes between Wi-Fi passes, ~14 s

    void run();
    void start_part(const BankInfo &info, int part);
    void hand_over();
    // Under mutex_
    void end_pass(Time now);
    void choose(bool wifi, bool anew);  // the next round

    const std::function<void()> changed_;

    StepBanks filling_;  // source thread only
    uint32_t filling_run_ = 0;
    int filling_parts_ = 0;  // this many parts the step has, 0: the banks are not from the current round

    mutable std::mutex mutex_;  // the rest
    std::condition_variable wake_;
    StepBanks ready_;
    bool waiting_ = false, stop_ = false;
    Air air_;
    Gains gains_;
    Plan plan_;
    Progress progress_;
    bool networks_ = false;
    int since_wifi_ = 0;  // video passes after a Wi-Fi pass
    int loud_ = 0;        // video passes in a row that overloaded the receiver
    // The pass being analyzed now. Changed only by the scanner thread
    struct Pass {
        uint32_t plan = 0, number = 0;
        size_t steps = 0;
        bool loud = false, ended = true;
    } pass_;

    std::thread thread_;
};

}  // namespace vrx::scan

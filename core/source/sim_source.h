// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <mutex>
#include <optional>

#include "source/threaded_source.h"

namespace vrx {

// A simulator at the pace of a real adapter at 40 MS/s. Without receiver settings: one transmitter always on the receiver's
// frequency. With them: an air of several transmitters (SimAir) that can be tuned around and scanned.
class SimSource final : public ThreadedSource {
public:
    struct Faults {
        double lose = 0;           // fraction of lost banks
        double stall_every_s = 0;  // host pause: banks during this time arrive together
        double stall_ms = 0;
        bool paced = true;  // false: no waiting, for tests
        double limit_s = 0; // 0: endless
    };
    SimSource(const vrx_sim &sim, Faults faults, std::optional<RadioSettings> radio = {});
    explicit SimSource(const vrx_sim &sim, std::optional<RadioSettings> radio = {}) : SimSource(sim, Faults{}, std::move(radio)) {}
    ~SimSource() override { stop(); }
    void set(const vrx_sim &sim);
    void tune(const RadioSettings &settings) override;

private:
    void run() override;
    void play_one();
    void play_air();
    vrx_sim settings() const;
    RadioSettings radio() const;
    bool more(double delivered_s) const { return !stopping() && (faults_.limit_s <= 0 || delivered_s < faults_.limit_s); }

    mutable std::mutex mutex_;
    vrx_sim sim_;
    std::optional<RadioSettings> radio_;
    const Faults faults_;
};

}  // namespace vrx

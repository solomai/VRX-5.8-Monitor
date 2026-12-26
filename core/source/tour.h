// SPDX-License-Identifier: GPL-2.0-only
// A round of scan steps for wifi-sdr. It goes around by itself, but with one gain for the whole lap. So the steps are split
// into groups with the same gain: when a group is passed, the receiver gets the next one.
#pragma once
#include <cmath>
#include <vector>

#include "source/bank_source.h"

namespace vrx {

class Tour {
public:
    struct Group {
        size_t first = 0;  // number of its first step in the round
        float gain_db = 0;
        std::vector<double> hz;
    };

    Tour() = default;
    explicit Tour(const RadioSettings &s) : plan_(s.plan), step_s_(s.step_s) {
        for (size_t k = 0; k < s.steps.size(); k++) {
            if (groups_.empty() || groups_.back().gain_db != s.steps[k].gain_db) groups_.push_back({k, s.steps[k].gain_db, {}});
            groups_.back().hz.push_back(s.steps[k].freq_hz);
        }
    }
    bool empty() const { return groups_.empty(); }
    uint32_t plan() const { return plan_; }
    double step_s() const { return step_s_; }
    const Group &group() const { return groups_[at_]; }

    struct Place {
        int step = -1;      // step number in the round, < 0: the bank is left over from the previous one
        uint32_t pass = 0;
        bool next = false;  // this is the last bank of the group: the receiver needs group()
    };
    // Every bank, damaged ones too. run, step, pass: as wifi-sdr counts them
    Place bank(uint32_t run, int step, uint32_t pass, double freq_hz, double gain_db, double bank_s) {
        if (empty() || step < 0) return {};
        const Group &g = group();
        const auto k = static_cast<size_t>(step);
        if (k >= g.hz.size() || std::fabs(g.hz[k] - freq_hz) > 1 || (gain_db >= 0 && std::fabs(gain_db - static_cast<double>(g.gain_db)) > 1)) return {};
        if (groups_.size() == 1) return {step, pass, false};
        if (run != run_) run_ = run, banks_ = 0;
        const bool last = k + 1 == g.hz.size() && static_cast<double>(++banks_) >= std::ceil(step_s_ / bank_s);
        const Place place{pass > 0 ? -1 : static_cast<int>(g.first + k), pass_, last || pass > 0};  // pass > 0: the end of the group was missed
        if (place.next && ++at_ == groups_.size()) at_ = 0, pass_++;
        return place;
    }

private:
    uint32_t plan_ = 0;
    double step_s_ = 0;
    std::vector<Group> groups_;
    size_t at_ = 0;
    uint32_t pass_ = 0, run_ = 0;
    size_t banks_ = 0;
};

}  // namespace vrx

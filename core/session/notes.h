// SPDX-License-Identifier: GPL-2.0-only
// What the session writes to the log and when. Time is passed in here, so the minutes are tested without a clock
#pragma once
#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "clock.h"

namespace vrx {

// Metrics: once a minute of viewing, the first ones 5 s after the picture appears, because they need to settle.
// watching: there is a picture and no scan is running, otherwise the numbers say nothing
class FactsClock {
public:
    static constexpr std::chrono::seconds kEvery{60}, kFirst{5};
    bool due(Time now, bool watching) {
        if (watching && !was_) last_ = std::max(last_, now - kEvery + kFirst);
        was_ = watching;
        if (!watching || now - last_ < kEvery) return false;
        last_ = now;
        return true;
    }

private:
    Time last_{};
    bool was_ = false;
};

// Settings. The first line has all of them, the next ones only the changed: "comb off, saturation 0.40". A slider sends
// dozens of values a second, so the line appears when the changes calm down, with the last value
class SettingsNote {
public:
    static constexpr std::chrono::milliseconds kQuiet{1000};

    void put(const std::string &name, std::string value, Time now) {
        const auto same = std::find_if(all_.begin(), all_.end(), [&](const One &one) { return one.name == name; });
        One &one = same != all_.end() ? *same : all_.emplace_back(One{name, {}, {}});
        if (one.value != value) one.value = std::move(value), changed_ = now;
    }
    void toggle(const std::string &name, bool on, Time now) { put(name, std::string(on ? "on" : "off"), now); }

    bool waiting() const {
        return std::any_of(all_.begin(), all_.end(), [](const One &one) { return one.value != one.told; });
    }
    // Empty: no changes, or they are still going on. at_once: do not wait
    std::string tell(Time now, bool at_once = false) {
        std::string text;
        if (!at_once && now - changed_ < kQuiet) return text;
        for (One &one : all_) {
            if (one.value == one.told) continue;
            text += (text.empty() ? "" : ", ") + one.name + " " + one.value;
            one.told = one.value;
        }
        return text;
    }

private:
    struct One {
        std::string name, value, told;
    };
    std::vector<One> all_;
    Time changed_{};
};

}  // namespace vrx

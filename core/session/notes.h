// SPDX-License-Identifier: GPL-2.0-only
// What the session writes to the log and when. Time is passed in here, so the minutes are tested without a clock
#pragma once
#include <algorithm>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "clock.h"

namespace vrx {

// Settings. The first line has all of them, the next ones only what changed: "comb on -> off". A switch is told at once: if
// it brings the program down, the log already has it. A slider sends dozens of values a second, so its line appears when
// it calms down, with the value before and the last one
class SettingsNote {
public:
    static constexpr std::chrono::milliseconds kQuiet{1000};

    void put(const std::string &name, std::string value, Time now) { set(name, std::move(value), now).slides = false; }
    void slide(const std::string &name, std::string value, Time now) { set(name, std::move(value), now).slides = true; }
    // group: switches that the app can also turn all at once. Its members are put one after another
    void toggle(const std::string &name, bool on, Time now, const char *group = "") {
        One &one = set(name, on ? kOn : kOff, now);
        one.slides = false, one.group = group;
    }

    bool waiting() const {
        return std::any_of(all_.begin(), all_.end(), [](const One &one) { return one.value != one.told; });
    }
    // Empty: no changes, or it is too early for them. Nothing was told yet: everything waits for the silence, since settings
    // come in several commands. at_once: do not wait
    std::string tell(Time now, bool at_once = false) {
        const bool calm = at_once || now - changed_ >= kQuiet;
        if (!told_ && !calm) return {};
        const auto due = [&](const One &one) { return one.value != one.told && (calm || !one.slides); };
        std::string text;
        for (size_t from = 0, to; from < all_.size(); from = to) {  // one group or one setting
            for (to = from + 1; to < all_.size() && !all_[from].group.empty() && all_[to].group == all_[from].group;) to++;
            const std::span<One> part(&all_[from], to - from);
            const auto count = [&](auto &&fits) { return std::count_if(part.begin(), part.end(), fits); };
            const bool none = count([](const One &one) { return one.value == kOn; }) == 0;
            const bool known = count([](const One &one) { return one.told.empty(); }) == 0;  // otherwise it is not a change yet
            const bool all_at_once = known && count(due) > 1 && (none || count([](const One &one) { return one.told == kOn; }) == 0);
            if (all_at_once) add(text, part[0].group + (none ? " off" : " on") + listed(part, due));
            for (One &one : part) {
                if (!due(one)) continue;
                if (!all_at_once) add(text, one.name + " " + (told_ && !one.told.empty() ? one.told + " -> " : "") + one.value);
                one.told = one.value;
            }
        }
        told_ |= !text.empty();
        return text;
    }
    // All of them now, groups in short: "receivers both, filters on (comb, sparkles), enhancements off"
    std::string all() const {
        std::string text;
        for (size_t from = 0, to; from < all_.size(); from = to) {
            const One &first = all_[from];
            for (to = from + 1; to < all_.size() && !first.group.empty() && all_[to].group == first.group;) to++;
            const auto on = [](const One &one) { return one.value == kOn; };
            const std::span<const One> part(&first, to - from);
            if (first.group.empty()) add(text, first.name + " " + first.value);
            else if (std::none_of(part.begin(), part.end(), on)) add(text, first.group + " off");
            else add(text, first.group + " on" + listed(part, on));
        }
        return text;
    }

private:
    static constexpr const char *kOn = "on", *kOff = "off";
    struct One {
        std::string name, value{}, told{}, group{};
        bool slides = false;
    };

    One &set(const std::string &name, std::string value, Time now) {
        const auto same = std::find_if(all_.begin(), all_.end(), [&](const One &one) { return one.name == name; });
        One &one = same != all_.end() ? *same : all_.emplace_back(One{.name = name});
        if (one.value != value) one.value = std::move(value), changed_ = now;
        return one;
    }
    static void add(std::string &text, const std::string &more) { text += (text.empty() ? "" : ", ") + more; }
    template <class Fits>
    static std::string listed(std::span<const One> part, Fits &&fits) {
        std::string names;
        for (const One &one : part)
            if (fits(one)) add(names, one.name);
        return " (" + names + ")";
    }

    std::vector<One> all_;
    Time changed_{};
    bool told_ = false;
};

}  // namespace vrx

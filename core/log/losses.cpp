// SPDX-License-Identifier: GPL-2.0-only
#include "log/losses.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace vrx::log {

// The line says how many were lost since the start of the run, so lines the driver skipped are counted too
void Losses::reach(uint32_t in_run) {
    if (in_run <= run_) return;
    banks_ += in_run - run_, run_ = in_run, runs_ = std::max(runs_, 1u);
}

bool Losses::take(const std::string &line) {
    unsigned bank = 0, count = 0, some = 0;
    int why = 0;
    if (std::sscanf(line.c_str(), "stream: bank %u dropped (%u this run): %n", &bank, &count, &why) == 2 && why) {
        if (count == 1) run_ = 0, runs_++;  // first loss of a new run
        reach(count);
        (line.compare(why, 7, "skipped") == 0 ? skipped_ : line.compare(why, 8, "deadline") == 0 ? late_ : broken_)++;
        return true;
    }
    // The same banks once more, but after a large gap the count here is complete, while there is no line for each
    if (std::sscanf(line.c_str(), "stream: the chip skipped %u bank(s) before bank %u, too late for them (%u this run)", &some, &bank, &count) == 3) {
        reach(count);
        return true;
    }
    if (std::sscanf(line.c_str(), "stream: bank %u: the chip pulsed its RX DMA to free a stalled packet (%u this run", &bank, &count) == 2) {
        pulses_ += count - (count > pulse_run_ ? pulse_run_ : 0), pulse_run_ = count;  // not more than before: another run
        return true;
    }
    if (line.starts_with("stream: stray bank ")) return strays_++, true;
    return false;
}

std::string Losses::tell() {
    std::string text = "stream";
    if (banks_) text += ": lost " + std::to_string(banks_) + (banks_ == 1 ? " bank in " : " banks in ") + std::to_string(runs_) + (runs_ == 1 ? " run" : " runs");
    const char *before = ": ";
    for (const auto &[name, n] : {std::pair("skipped ", skipped_), std::pair("late ", late_), std::pair("broken ", broken_), std::pair("stray packets ", strays_), std::pair("RX DMA pulses ", pulses_)})
        if (n) text += before + (name + std::to_string(n)), before = ", ";
    banks_ = runs_ = strays_ = pulses_ = skipped_ = late_ = broken_ = 0;
    return text;
}

}  // namespace vrx::log

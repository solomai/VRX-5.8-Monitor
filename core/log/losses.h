// SPDX-License-Identifier: GPL-2.0-only
// Losses the driver reports. It prints the first four per stream run and then every hundredth, and scanning starts
// the stream at every step, so there are hundreds of lines a minute. Here they add up to one summary.
#pragma once
#include <cstdint>
#include <string>

namespace vrx::log {

class Losses {
public:
    bool take(const std::string &line);  // false: the line is not about losses
    bool empty() const { return !banks_ && !strays_; }
    // "stream: lost 62 banks in 5 runs: skipped 14, late 1, stray packets 3" and the count starts over. All banks the
    // driver mentioned are counted, while reasons only for the printed ones: skipped were dropped by the chip itself,
    // late came late, broken arrived incomplete
    std::string tell();

private:
    void reach(uint32_t in_run);

    uint32_t run_ = 0;  // how many banks of this run are already counted
    uint32_t banks_ = 0, runs_ = 0, strays_ = 0;
    uint32_t skipped_ = 0, late_ = 0, broken_ = 0;  // reasons of the printed ones
};

}  // namespace vrx::log

// SPDX-License-Identifier: GPL-2.0-only
// An IQ bank: what the RTL8812BU logic analyzer hands out at a time. The same for the adapter, a file and the simulator.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>

#include "clock.h"

namespace vrx {

constexpr size_t kBankSamples = 8192;  // 0.2 ms at 40 MS/s

// The receivers are sample-aligned: measured on a T3U Plus, 40 and 20 MS/s. There is no 146 ns offset that wifi-sdr mentions.
// Word: receiver A in bits [11:0] (I) and [23:12] (Q), receiver B in bits [35:24] and [47:36], signed numbers
inline uint64_t pack_word(float ai, float aq, float bi, float bq) {
    const auto bits = [](float v) {
        return static_cast<uint64_t>(static_cast<int32_t>(std::lrintf(std::clamp(v, -2048.f, 2047.f)))) & 0xFFF;
    };
    return bits(ai) | bits(aq) << 12 | bits(bi) << 24 | bits(bq) << 36;
}

struct BankInfo {
    double sample_rate = 0;
    double centre_hz = 0;  // band center
    double shift_hz = 0;   // transmitter relative to the center
    uint32_t run = 0;      // changes when the stream started over
    uint32_t lost = 0;     // banks lost right before this one
    int paths = 1;         // how many receivers are in the words
    Time captured{};       // when the last sample was captured
    float gain_db = -1;    // receiver gain in this bank; < 0: unknown or changing right now
    int step = -1;         // scanning: which step of the round, < 0: regular reception
    uint32_t pass = 0;     // which lap of this round
    uint32_t plan = 0;     // which round: RadioSettings::plan
};

// A scan step: where to listen and with what gain
struct ScanStep {
    double freq_hz = 0;
    float gain_db = 30;
    bool operator==(const ScanStep &) const = default;
};

// Called from the source thread: only copies and never waits (exception: Pipeline::Options::lossless)
using BankSink = std::function<void(const uint64_t *words, size_t count, const BankInfo &)>;

}  // namespace vrx

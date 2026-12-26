// SPDX-License-Identifier: GPL-2.0-only
// A synthetic analog transmitter: color bars, a gray scale and a moving rectangle in PAL or NTSC,
// frequency modulation, noise. Signal shape per SMPTE 170M and ITU-R BT.470.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "source/bank.h"
#include "vrx/core.h"

namespace vrx {

// Samples of the two receivers before the ADC
struct Rails {
    static constexpr size_t kMost = 2048;
    alignas(32) std::array<float, kMost> ai, aq, bi, bq;
    void clear() { ai.fill(0), aq.fill(0), bi.fill(0), bq.fill(0); }
    void pack(uint64_t *words, size_t count) const;
};

class SimNoise {
public:
    SimNoise();
    void add(Rails &rails, size_t count, float rms);  // rms: of each component

private:
    std::vector<float> values_;
    uint32_t random_ = 1;
};

class SimSignal {
public:
    static constexpr double kSampleRate = 40e6;
    explicit SimSignal(bool pal);

    // The next count samples of both receivers. Receiver B hears the same weaker, with another phase and its own noise.
    void next(uint64_t *words, size_t count, const vrx_sim &sim);
    // Only the signal, added to what is already there. count up to Rails::kMost.
    void add(Rails &rails, size_t count, float level, double offset_hz);
    // Skip count samples: a lost bank
    void skip(size_t count);

private:
    struct Row {  // the active part of the line the rectangle moves in
        size_t start, length;
    };
    void draw_box(int16_t *steps, size_t from, size_t count) const;

    std::vector<int16_t> steps_;  // phase increment per sample, 1/65536 of a turn: a whole cycle of frames and color
    std::vector<Row> rows_;
    int16_t white_ = 0;
    std::vector<float> wave_;
    SimNoise noise_;
    size_t at_ = 0;
    uint64_t total_ = 0;
    uint32_t phase_ = 0;
};

}  // namespace vrx

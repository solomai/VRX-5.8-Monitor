// SPDX-License-Identifier: GPL-2.0-only
// Ordinary demodulation and speck removal. When noise briefly covers the carrier, the demodulator gives a short white or black spike, and sometimes
// the phase also makes a spurious turn. The spike alone is not enough: OSD letters look the same. So we look for the
// place where the signal passes near zero.
//
// The gap is restored from the adjacent samples: what video looks like, that is luma and the color subcarrier, is known
// in advance. The area under the gap is known too: it is the phase change minus the spurious turn, if there was one.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace vrx::analog {

class Sparkles {
public:
    static constexpr size_t kLongest = 12, kSide = 10;  // samples: the longest gap and the neighbors on each side
    // Margin on both sides. A speck at a bank boundary fits in it whole, so it looks the same in both banks.
    static constexpr size_t kEdge = kLongest + kSide + 2;
    Sparkles() { tune(4.43f); }
    void tune(float subcarrier_mhz);
    // f[k]: frequency between samples k - 1 and k, MHz; i, q: the signal, i[-1] exists too. n: 8 or more.
    // carrier: its power, 0: leave the specks
    void demodulate(const float *i, const float *q, size_t n, float carrier, float *f);
    uint32_t repaired() const { return repaired_; }  // specks in the samples of the last call

private:
    static constexpr size_t kKnown = 2 * kSide + 1;  // neighbors on both sides and the area
    struct Gap {
        std::array<float, 2 * kSide> area{};                      // what area to expect when only the neighbors are known
        std::array<std::array<float, kKnown>, kLongest> video{};  // samples of the gap
    };
    float subcarrier_ = 0;
    std::array<Gap, kLongest + 1> gaps_;  // by length
    static constexpr size_t kPart = 64;
    void repair(size_t n, float *f);
    std::vector<uint8_t> near_;           // the signal passes near zero between samples k - 1 and k
    std::vector<uint8_t> seen_;           // ... somewhere in this part of kPart samples
    uint32_t repaired_ = 0;
};

}  // namespace vrx::analog

// SPDX-License-Identifier: GPL-2.0-only
// What the parts of the work cost. This folder knows nothing about time, so whoever wants to know brings a clock and gets the
// time spent in each part. Nobody asks: one comparison per part
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace vrx::analog {

enum Part : size_t {
    kChannelPart,      // the channel filter, two receivers, the levels of the carrier and the noise
    kWeakPart,         // demodulation in the weak signal mode
    kDemodulatorPart,  // the ordinary one with the specks
    kSyncPart,         // the place of the line and its samples on the grid
    kColourPart,       // luma and color, also the comb
    kNoisePart,        // noise reduction
    kLinesPart,        // lines drawn between others
    kOutputPart,       // levels, RGBX and handing the lines over
    kParts
};

struct Probe {
    int64_t (*now)() = nullptr;
    std::array<int64_t, kParts> spent{};  // in the units of now()
};

// From here to the end of the block. probe: nullptr: nobody asks
class Timed {
public:
    Timed(Probe *probe, Part part) : probe_(probe), part_(part), from_(probe ? probe->now() : 0) {}
    ~Timed() {
        if (probe_) probe_->spent[part_] += probe_->now() - from_;
    }
    Timed(const Timed &) = delete;
    Timed &operator=(const Timed &) = delete;

private:
    Probe *const probe_;
    const Part part_;
    const int64_t from_;
};

}  // namespace vrx::analog

// SPDX-License-Identifier: GPL-2.0-only
// From instantaneous frequency to frame lines. A line comes out as soon as the next one is there (NTSC) or the one
// after it (PAL): 64–128 µs of latency, no frames buffered.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "analog/colour.h"
#include "analog/front_end.h"
#include "analog/picture.h"
#include "analog/sync.h"
#include "vrx/core.h"

namespace vrx::analog {

class Decoder {
public:
    struct Rows {
        const uint8_t *data;  // RGBX
        int width, height, y0, y1;
    };
    struct Stats {
        const Standard *standard = nullptr;  // nullptr: no sync
        float sync_snr = 0;
        double line_us = 0;
        bool colour = false;
        uint64_t fields = 0;
        uint64_t lines = 0, broken = 0;  // lines of the picture that were due, and those of them that came damaged or not at all
    };
    Decoder(std::function<void(const Rows &)> sink, Hints &hints);

    void set_picture(const vrx_picture &options);
    // gone: FrontEnd::gone() for these samples. lost: this many samples were lost before them. restart: the stream started over
    void decode(const float *mhz, size_t count, const std::vector<uint8_t> &gone, uint64_t lost, bool restart, Probe *probe = nullptr);
    Stats stats() const;

private:
    void search();
    void line();
    void grid(GridLine &line);
    void show(int64_t number);
    bool faded();
    void start(const LineSearch::Found &found);

    static constexpr size_t kPhases = 128, kTaps = 16;
    static constexpr size_t kLines = 8;

    const std::function<void(const Rows &)> sink_;
    Hints &hints_;
    vrx_picture options_{};
    struct alignas(64) Taps {
        std::array<float, kTaps> h;
    };
    std::vector<Taps> kernel_;  // for each of kPhases
    Samples samples_;
    LineSearch search_;
    int64_t searched_ = 0;
    uint32_t searches_ = 0;
    const Standard *standard_ = nullptr;
    LineTracker tracker_;
    FieldTracker field_;
    Colour colour_;
    Picture picture_;
    std::array<GridLine, kLines> lines_;
    Yuv yuv_{};
    float noise_ = 0;
    int poor_ = 0;  // lines in a row without reliable sync
    struct Hole {
        int64_t at;
        bool broken;
    };
    std::vector<Hole> holes_;    // pieces without a good carrier
    int faded_ = 0;              // spent from the reserve on hidden lines
    int dark_ = 0;               // lines in a row without a good carrier
    bool in_field_ = false;
    int64_t settled_ = 0;  // the line from which sync is accurate
    uint64_t fields_ = 0, lines_due_ = 0, broken_ = 0;
    Probe *probe_ = nullptr;
};

}  // namespace vrx::analog

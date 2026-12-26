// SPDX-License-Identifier: GPL-2.0-only
// The latest frame for drawing. decode writes lines as soon as they are ready, render copies the ones it has not seen.
// Nobody waits for anybody: every line has a write number that tells whether it is new and whether it is intact.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "clock.h"
#include "vrx/core.h"

namespace vrx {

class VideoFeed {
public:
    static constexpr uint32_t kMaxWidth = 1920, kMaxHeight = 1088;
    VideoFeed();

    // decode thread only. rows: line y0 of the frame, RGBX without gaps between lines.
    void write(const uint8_t *rows, uint32_t width, uint32_t height, uint32_t y0, uint32_t y1, Time captured);
    // Any one thread per seen. captured: when each of the lines read was captured
    vrx_rows_result read(uint64_t &seen, uint8_t *dst, uint32_t stride, vrx_rows &rows, std::vector<Time> *captured = nullptr) const;

private:
    static constexpr size_t kWords = kMaxWidth / 2;  // per line, two pixels each

    std::unique_ptr<std::atomic<uint64_t>[]> pixels_;
    std::unique_ptr<std::atomic<uint64_t>[]> rows_;  // 2n: the line was written by write n, 2n - 1: being written right now
    std::atomic<uint64_t> written_{0};
    std::atomic<uint64_t> size_{0};  // width << 32 | height
    std::unique_ptr<std::atomic<Clock::rep>[]> captured_;  // for each line; 0: an empty line after a resize
};

}  // namespace vrx

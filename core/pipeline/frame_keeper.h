// SPDX-License-Identifier: GPL-2.0-only
// Builds full frames for recording and screenshots from the lines going to the screen: one per field.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "clock.h"

namespace vrx {

struct Frame {
    uint32_t width = 0, height = 0;
    bool pal = false;
    double freq_hz = 0;  // where it was received, 0: unknown
    Time captured{};     // last line of the field
    std::vector<uint8_t> pixels;  // RGBX without gaps between lines
};
using FramePtr = std::shared_ptr<const Frame>;

// decode thread only
class FrameKeeper {
public:
    void rows(const uint8_t *data, uint32_t width, uint32_t height, uint32_t y0, uint32_t y1) {
        if (width != width_ || height != height_) {
            width_ = width, height_ = height;
            canvas_.assign(size_t{width} * height * 4, 0);
        }
        std::memcpy(canvas_.data() + size_t{y0} * width * 4, data, size_t{y1 - y0} * width * 4);
        any_ = true;
    }
    // The field has ended. nullptr: it had no new lines, or all buffers are still taken
    FramePtr field(bool pal, double freq_hz, Time captured) {
        if (!any_) return nullptr;
        any_ = false;
        const auto free = std::find_if(frames_.begin(), frames_.end(), [](const auto &f) { return f.use_count() == 1; });
        if (free == frames_.end() && frames_.size() >= kFrames) return nullptr;
        const std::shared_ptr<Frame> frame = free == frames_.end() ? frames_.emplace_back(std::make_shared<Frame>()) : *free;
        std::atomic_thread_fence(std::memory_order_acquire);  // the last reader of the frame is already done with it
        frame->width = width_, frame->height = height_, frame->pal = pal, frame->freq_hz = freq_hz, frame->captured = captured;
        frame->pixels = canvas_;  // same size: no memory is allocated
        return frame;
    }

private:
    static constexpr size_t kFrames = 48;  // more than wait for an encoder that is just opening
    uint32_t width_ = 0, height_ = 0;
    bool any_ = false;
    std::vector<uint8_t> canvas_;
    std::vector<std::shared_ptr<Frame>> frames_;
};

}  // namespace vrx

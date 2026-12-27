// SPDX-License-Identifier: GPL-2.0-only
// Builds full frames for recording and screenshots from the lines going to the screen: one per field.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>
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

// One thread at a time, the one that decodes. Lines go straight into the next frame
class FrameKeeper {
public:
    void rows(const uint8_t *data, uint32_t width, uint32_t height, uint32_t y0, uint32_t y1) {
        if (!next_ || width != next_->width || height != next_->height) {
            if (!next_ && !(next_ = blank())) return;
            next_->width = width, next_->height = height;
            next_->pixels.assign(size_t{width} * height * 4, 0);
            last_.reset(), have_.assign(height, true);  // the lines not received yet are black
        }
        std::memcpy(line(*next_, y0), data, size_t{y1 - y0} * width * 4);
        std::fill(have_.begin() + y0, have_.begin() + y1, true);
        any_ = true;
    }
    // The field has ended. nullptr: it had no new lines, or all buffers are still taken
    FramePtr field(bool pal, double freq_hz, Time captured) {
        if (!any_) return nullptr;
        any_ = false;
        std::shared_ptr<Frame> following = blank();
        if (!following) return nullptr;
        for (uint32_t y = 0; y < next_->height; y++)  // this field did not have them
            if (!have_[y]) std::memcpy(line(*next_, y), line(*last_, y), size_t{next_->width} * 4);
        next_->pal = pal, next_->freq_hz = freq_hz, next_->captured = captured;
        last_ = std::exchange(next_, std::move(following));
        next_->width = last_->width, next_->height = last_->height;
        next_->pixels.resize(last_->pixels.size());  // same size: no memory is allocated
        std::fill(have_.begin(), have_.end(), false);
        return last_;
    }

private:
    static constexpr size_t kFrames = 49;  // more than wait for an encoder that is just opening
    static uint8_t *line(Frame &f, uint32_t y) { return f.pixels.data() + size_t{y} * f.width * 4; }
    std::shared_ptr<Frame> blank() {
        const auto free = std::find_if(frames_.begin(), frames_.end(), [](const auto &f) { return f.use_count() == 1; });
        if (free == frames_.end()) return frames_.size() < kFrames ? frames_.emplace_back(std::make_shared<Frame>()) : nullptr;
        std::atomic_thread_fence(std::memory_order_acquire);  // the last reader of the frame is already done with it
        return *free;
    }

    std::vector<std::shared_ptr<Frame>> frames_;
    std::shared_ptr<Frame> next_, last_;  // being filled, the previous one
    std::vector<char> have_;              // lines of next_ that are already right
    bool any_ = false;
};

}  // namespace vrx

// SPDX-License-Identifier: GPL-2.0-only
#include "pipeline/video_feed.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace vrx {

using std::memory_order_acquire, std::memory_order_relaxed, std::memory_order_release;

VideoFeed::VideoFeed()
    : pixels_(new std::atomic<uint64_t>[kWords * kMaxHeight]()), rows_(new std::atomic<uint64_t>[kMaxHeight]()),
      captured_(new std::atomic<Clock::rep>[kMaxHeight]()) {}

void VideoFeed::write(const uint8_t *rows, uint32_t width, uint32_t height, uint32_t y0, uint32_t y1, Time captured) {
    if (width > kMaxWidth || height > kMaxHeight || y0 >= y1 || y1 > height) return;
    const uint64_t n = written_.load(memory_order_relaxed) + 1;
    const uint64_t size = uint64_t{width} << 32 | height;
    const bool resized = size_.load(memory_order_relaxed) != size;
    const auto put = [&](uint32_t y, const uint8_t *from) {
        rows_[y].store(2 * n - 1, memory_order_relaxed);
        std::atomic_thread_fence(memory_order_release);
        std::atomic<uint64_t> *to = &pixels_[y * kWords];
        for (uint32_t x = 0; x < width / 2; x++) {
            uint64_t two = 0;
            if (from) std::memcpy(&two, from + 8 * x, 8);
            to[x].store(two, memory_order_relaxed);
        }
        captured_[y].store(from ? captured.time_since_epoch().count() : 0, memory_order_relaxed);
        rows_[y].store(2 * n, memory_order_release);
    };
    if (resized) {  // the other lines are from a frame of another size
        size_.store(size, memory_order_release);
        for (uint32_t y = 0; y < height; y++)
            if (y < y0 || y >= y1) put(y, nullptr);
    }
    for (uint32_t y = y0; y < y1; y++) put(y, rows + size_t{y - y0} * width * 4);
    written_.store(n, memory_order_release);
}

vrx_rows_result VideoFeed::read(uint64_t &seen, uint8_t *dst, uint32_t stride, vrx_rows &rows, std::vector<Time> *captured) const {
    const uint64_t newest = written_.load(memory_order_acquire);
    if (newest == 0) return VRX_ROWS_NONE;
    const uint64_t size = size_.load(memory_order_acquire);
    const auto width = static_cast<uint32_t>(size >> 32), height = static_cast<uint32_t>(size);
    if (rows.width != width || rows.height != height) {
        rows.width = width, rows.height = height;
        seen = 0;
        return VRX_ROWS_RESIZED;
    }
    if (newest <= seen) return VRX_ROWS_NONE;
    rows.y0 = height, rows.y1 = 0, rows.old0 = rows.old1 = 0;
    if (captured) captured->clear();
    Clock::rep latest = 0;
    std::array<uint64_t, kWords> line;
    for (uint32_t y = 0; y < height; y++) {
        const uint64_t before = rows_[y].load(memory_order_acquire);
        if (before <= 2 * seen || before % 2) continue;
        const std::atomic<uint64_t> *from = &pixels_[y * kWords];
        for (uint32_t x = 0; x < width / 2; x++) line[x] = from[x].load(memory_order_relaxed);
        const Clock::rep time = captured_[y].load(memory_order_relaxed);
        std::atomic_thread_fence(memory_order_acquire);
        // The line is being rewritten right now: dst keeps the previous one. The new one's number is greater than newest, so we take it later
        if (rows_[y].load(memory_order_relaxed) != before) continue;
        std::memcpy(dst + size_t{y} * stride, line.data(), size_t{width} * 4);
        rows.y0 = std::min(rows.y0, y);
        if (rows.y1 && y - rows.y1 > rows.old1 - rows.old0) rows.old0 = rows.y1, rows.old1 = y;
        rows.y1 = y + 1;
        latest = std::max(latest, time);
        if (captured && time) captured->push_back(Time(Clock::duration(time)));
    }
    seen = newest;
    if (rows.y0 >= rows.y1) return VRX_ROWS_NONE;
    rows.age_ms = milliseconds(Clock::now().time_since_epoch() - Clock::duration(latest));
    return VRX_ROWS_NEW;
}

}  // namespace vrx

// SPDX-License-Identifier: GPL-2.0-only
// Lines from any threads to one reader without a lock: a thread that stops halfway does not hold up the others that write.
// The size is fixed: whoever finds the queue full does not wait, and the line is lost.
#pragma once
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>

#include "log/arguments.h"

namespace vrx::log {

class Queue {
public:
    static constexpr size_t kSlots = 1024;
    static constexpr size_t kRoom = 456;  // a longer line lies in memory of its own

    struct alignas(64) Slot {
        std::atomic<uint64_t> turn;  // the number of the line it waits for; plus one: the line is ready
        std::chrono::system_clock::time_point time;
        const char *format;  // nullptr: the data is ready text
        raw::Print print;
        char *more;          // nullptr: the data is inside
        size_t size;
        bool driver;         // not ours: may be about losses or a detail
        char room[kRoom];

        char *data() { return more ? more : room; }
    };
    static_assert(sizeof(Slot) == 512);

    Queue() {
        for (size_t k = 0; k < kSlots; k++) slots_[k].turn = k, slots_[k].more = nullptr;
    }

    // From any thread. nullptr: full, or there is no memory for a long line
    Slot *take(size_t size, uint64_t &at) {
        char *const more = size > kRoom ? static_cast<char *>(std::malloc(size)) : nullptr;
        if (size > kRoom && !more) return nullptr;
        at = last_.load(std::memory_order_relaxed);
        for (;;) {
            Slot &slot = slots_[at % kSlots];
            const uint64_t turn = slot.turn.load(std::memory_order_acquire);
            if (turn == at) {
                // seq_cst: together with ticks_until in log.cpp, see tick()
                if (!last_.compare_exchange_weak(at, at + 1, std::memory_order_seq_cst, std::memory_order_relaxed)) continue;
                slot.more = more, slot.size = size;
                return &slot;
            }
            if (turn < at) return std::free(more), nullptr;
            at = last_.load(std::memory_order_relaxed);
        }
    }
    // seq_cst together with the reader's: either it sees the line before it falls asleep, or we see that it sleeps
    void give(Slot &slot, uint64_t at) { slot.turn.store(at + 1, std::memory_order_seq_cst); }
    bool half(uint64_t at) const { return at - first_.load(std::memory_order_relaxed) == kSlots / 2; }

    uint64_t first() const { return first_.load(std::memory_order_acquire); }  // everything before it is already written
    uint64_t last() const { return last_.load(std::memory_order_seq_cst); }

    // The rest only for the reader, one at a time. Is there anything to take?
    bool ready() const {
        const uint64_t next = first();
        return slots_[next % kSlots].turn.load(std::memory_order_seq_cst) == next + 1;
    }
    // nullptr: the thread that took this place has not finished yet
    Slot *look(uint64_t at) {
        Slot &slot = slots_[at % kSlots];
        return slot.turn.load(std::memory_order_acquire) == at + 1 ? &slot : nullptr;
    }
    // Only when the lines are in the file: until then they stay here, and flush() waits for them
    void free(uint64_t to) {
        for (uint64_t at = first_.load(std::memory_order_relaxed); at < to; at++) {
            Slot &slot = slots_[at % kSlots];
            std::free(slot.more), slot.more = nullptr;
            slot.turn.store(at + kSlots, std::memory_order_release);
        }
        first_.store(to, std::memory_order_release);
    }

private:
    const std::unique_ptr<Slot[]> slots_{new Slot[kSlots]};
    alignas(64) std::atomic<uint64_t> last_{0};
    alignas(64) std::atomic<uint64_t> first_{0};
};

}  // namespace vrx::log

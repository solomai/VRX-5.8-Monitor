// SPDX-License-Identifier: GPL-2.0-only
// A queue between threads that limits the age of data, not its amount. Age is counted from the capture of the bank.
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

#include "clock.h"

namespace vrx {

// Age limit. The queue survives a short lag (a host pause, a busy CPU). But if the reader constantly falls behind,
// a full queue only delays the picture, so the limit shrinks.
class AgeLimit {
public:
    AgeLimit(Clock::duration normal, Clock::duration standing) : normal_(normal), standing_limit_(standing) {}

    // age: age of the block the reader is taking right now
    Clock::duration now(Time now, Clock::duration age) {
        if (last_ == Time{} || now - last_ > kStands) short_ = steady_ = now;  // a scan or a new open: start counting over
        last_ = now;
        if (age < standing_limit_ / 2) short_ = now;     // there is almost no queue
        const bool stands = now - short_ > kStands;      // it has been standing longer than kStands
        if (standing_) {
            if (stands) steady_ = now;
            if (now - steady_ > kRecovered) standing_ = false, steady_ = now;
        } else {
            if (!stands) steady_ = now;
            if (now - steady_ > kTooLong) standing_ = true, steady_ = now;
        }
        return limit();
    }
    Clock::duration limit() const { return standing_ ? standing_limit_ : normal_; }
    bool standing() const { return standing_; }

private:
    static constexpr std::chrono::milliseconds kStands{100}, kTooLong{1000}, kRecovered{500};
    const Clock::duration normal_, standing_limit_;
    bool standing_ = false;
    Time last_{}, short_{}, steady_{};
};

// A weak signal takes twice as long to process. If the CPU cannot keep up, a plain picture is better than one with holes.
class SpareCpu {
public:
    static constexpr std::chrono::seconds kRest{60};  // after this we try again

    // behind: the reader constantly falls behind
    bool enough(Time now, bool behind) {
        if (behind) again_ = now + kRest;
        return now >= again_;
    }

private:
    Time again_{};
};

// Block has a captured field and a follow(lost) method: "lost blocks were dropped before me".
template <class Block>
class AgedQueue {
public:
    AgedQueue(Clock::duration normal, Clock::duration standing) : limit_(normal, standing) {}

    // An empty block with buffers of one already processed
    Block blank() {
        std::lock_guard lock(mutex_);
        if (free_.empty()) return Block{};
        Block b = std::move(free_.back());
        free_.pop_back();
        return b;
    }
    void recycle(Block &&b) {
        std::lock_guard lock(mutex_);
        keep(std::move(b));
    }

    // Never waits. Stale blocks are dropped, the newest always stays.
    void push(Block &&b) {
        {
            std::lock_guard lock(mutex_);
            const Time now = Clock::now();
            if (queue_.empty()) since_ = now;
            queue_.push_back(std::move(b));
            drop_old(now, limit_.limit());
        }
        ready_.notify_one();
    }
    // For files and tests without pacing: waits for room and drops nothing
    void push_waiting(Block &&b, size_t most, const std::atomic<bool> &stop) {
        {
            std::unique_lock lock(mutex_);
            room_.wait(lock, [&] { return queue_.size() < most || stop; });
            if (queue_.empty()) since_ = Clock::now();
            queue_.push_back(std::move(b));
        }
        ready_.notify_one();
    }
    // false: nothing arrived within wait, or stop
    bool pop(Block &out, Clock::duration wait, bool lossless, const std::atomic<bool> &stop) {
        {
            std::unique_lock lock(mutex_);
            ready_.wait_for(lock, wait, [&] { return !queue_.empty() || stop; });
            if (queue_.empty() || stop) return false;
            if (!lossless) {
                const Time now = Clock::now();
                drop_old(now, limit_.now(now, now - queue_.front().captured));
                behind_ = limit_.standing();
            }
            out = std::move(queue_.front());
            queue_.pop_front();
            offered_ = since_;
        }
        room_.notify_one();
        return true;
    }
    void wake() {
        { std::lock_guard lock(mutex_); }
        ready_.notify_all();
        room_.notify_all();
    }
    size_t size() const {
        std::lock_guard lock(mutex_);
        return queue_.size();
    }
    uint64_t lost() const { return lost_; }
    bool behind() const { return behind_; }  // the reader constantly falls behind
    Time offered() const { return offered_; }  // for the reader: since when it could have taken what it has just taken, or what was dropped before it

private:
    static constexpr size_t kKept = 128;

    void keep(Block &&b) {
        if (free_.size() < kKept) free_.push_back(std::move(b));
    }
    void drop_old(Time now, Clock::duration limit) {
        while (queue_.size() > 1 && now - queue_.front().captured > limit) {
            Block gone = std::move(queue_.front());
            queue_.pop_front();
            queue_.front().follow(gone);
            keep(std::move(gone));
            lost_++;
        }
    }

    mutable std::mutex mutex_;
    std::condition_variable ready_, room_;
    std::deque<Block> queue_;
    Time since_{}, offered_{};  // the queue has not been empty since then
    std::vector<Block> free_;
    AgeLimit limit_;
    std::atomic<uint64_t> lost_{0};
    std::atomic<bool> behind_{false};
};

}  // namespace vrx

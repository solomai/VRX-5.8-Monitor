// SPDX-License-Identifier: GPL-2.0-only
// What reception and processing cost and where they fell behind: numbers in memory. Every number has one writer at a time, which
// only loads and stores it, so counting takes less than 0.1 µs per bank and nobody waits. Nothing starts over here: whoever reads
// subtracts what it saw before. What the numbers mean: session/journal.h
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <utility>

#include "analog/probe.h"
#include "clock.h"
#include "platform/threads.h"
#include "source/bank.h"

namespace vrx {

inline uint64_t ns(Clock::duration d) { return static_cast<uint64_t>(std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::nanoseconds>(d).count())); }

class Count {
public:
    void add(uint64_t more) { value_.store(value_.load(std::memory_order_relaxed) + more, std::memory_order_relaxed); }
    uint64_t get() const { return value_.load(std::memory_order_relaxed); }

private:
    std::atomic<uint64_t> value_{0};
};

// The largest one since the only reader took it
class Peak {
public:
    void see(uint64_t value) {
        if (value > value_.load(std::memory_order_relaxed)) value_.store(value, std::memory_order_relaxed);
    }
    uint64_t take() { return value_.exchange(0, std::memory_order_relaxed); }

private:
    std::atomic<uint64_t> value_{0};
};

// Something took too long. This is rare, so every case is kept with its time
struct Trouble {
    enum Kind : int64_t {
        kLate,   // a bank came long after it was captured, or no banks came for a while
        kLost,   // banks did not come at all
        kSlow,   // one step of work
        kWoken,  // there was work, but the system did not let the thread run
        kBlind,  // there was something to decode, and no line of the picture came out of it
    };
    Kind kind = kLate;
    Time from{};
    Clock::duration took{};
    Clock::duration part{};  // kSlow, kWoken: how long the thread stood without a core, < 0: unknown. kBlind: without a carrier
};

// The last kKept of them. One writer, readers do not hold it up
class Troubles {
public:
    void add(const Trouble &t) {
        const uint64_t n = written_.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        auto &to = kept_[n % kKept];
        to[0].store(t.kind, std::memory_order_relaxed), to[1].store(t.from.time_since_epoch().count(), std::memory_order_relaxed);
        to[2].store(t.took.count(), std::memory_order_relaxed), to[3].store(t.part.count(), std::memory_order_relaxed);
        written_.store(n + 1, std::memory_order_release);
    }
    // f for each one after `seen`, the oldest first; `seen` moves on. Those already written over are skipped
    template <class F>
    void read(uint64_t &seen, F &&f) const {
        const uint64_t end = written_.load(std::memory_order_acquire);
        for (seen = std::max(seen, end - std::min<uint64_t>(end, kKept)); seen < end; seen++) {
            const auto &from = kept_[seen % kKept];
            const auto at = [&](size_t k) { return from[k].load(std::memory_order_relaxed); };
            const Trouble t{static_cast<Trouble::Kind>(at(0)), Time(Clock::duration(at(1))), Clock::duration(at(2)), Clock::duration(at(3))};
            std::atomic_thread_fence(std::memory_order_acquire);
            if (written_.load(std::memory_order_relaxed) - seen < kKept) f(t);
        }
    }

private:
    static constexpr size_t kKept = 64;
    std::array<std::array<std::atomic<int64_t>, 4>, kKept> kept_{};
    std::atomic<uint64_t> written_{0};
};

// A thread that processes banks: how long it really ran. The answer costs a system call, so it is asked for once in kEvery steps
// and right after a slow one
class Worker {
public:
    // One step of work is over. How long the thread stood in it without a core; < 0: unknown
    Clock::duration step(Clock::duration took, bool slow) {
        constexpr Clock::duration kUnknown{-1};
        spent_ += took;
        if (++steps_ % kEvery && !slow) return kUnknown;
        const Clock::duration ran = platform::thread_time(), before = std::exchange(ran_, ran), spent = std::exchange(spent_, {});
        if (ran < Clock::duration::zero() || before < Clock::duration::zero()) return kUnknown;
        const Clock::duration stood = spent - (ran - before);
        stood_.store(stood_.load(std::memory_order_relaxed) + stood.count(), std::memory_order_relaxed);
        if (took < 2 * platform::kThreadTimeStep) return kUnknown;
        return std::clamp(stood, Clock::duration::zero(), took);
    }
    // All of it since the start, in units of Clock. Where the system counts coarsely, single answers are wrong both ways, the sum is not
    int64_t stood() const { return stood_.load(std::memory_order_relaxed); }
    Time done{};  // the end of its last work; for the thread itself

private:
    static constexpr uint32_t kEvery = 16;
    uint32_t steps_ = 0;
    Clock::duration spent_{}, ran_{-1};
    std::atomic<int64_t> stood_{0};
};

struct Metrics {
    static constexpr std::chrono::milliseconds kSlow{8};    // the delay a bank may have without anyone noticing it on the screen
    static constexpr std::chrono::milliseconds kBlind{3};   // vertical blanking takes half of this
    static constexpr uint32_t kProbed = 61;  // the parts of the work are measured in one bank of so many. A prime number: any line of a field gets its turn

    // The source thread
    struct alignas(64) Usb {
        Count banks, lost;
        Troubles troubles;

        void arrived(Time now, size_t samples, const BankInfo &info) {
            banks.add(1);
            if (info.lost) {
                lost.add(info.lost);
                const Clock::duration bank = seconds(static_cast<double>(samples) / info.sample_rate);
                troubles.add({Trouble::kLost, info.captured - (info.lost + 1) * bank, info.lost * bank});
            }
            // The time of capture starts over with every run, so between two of them only the silence shows
            const bool fresh = info.run != run_;
            const Clock::duration late = !fresh ? now - info.captured : last_ == Time{} ? Clock::duration::zero() : now - last_;
            if (late <= kSlow) told_ = {};
            else if (2 * late > 3 * told_) troubles.add({Trouble::kLate, now - late, late}), told_ = late;
            run_ = info.run, last_ = now;
        }

    private:
        uint32_t run_ = 0;
        Time last_{};
        Clock::duration told_{};
    } usb;

    // A stage of the processing. `signal`: how long the signal it has processed lasts. busy / signal is the load: above 1 it falls behind
    struct alignas(64) Stage {
        Count busy, signal;  // ns
        Peak longest;        // ns
        Troubles troubles;

        // could: since when the thread could have been at work
        void woken(Time began, Time could) {
            if (const auto late = began - could; late > kSlow) troubles.add({Trouble::kWoken, could, late, late});
        }
        void worked(Time began, Time done, uint64_t signal_ns, Worker &worker) {
            const Clock::duration took = done - began;
            busy.add(ns(took)), signal.add(signal_ns), longest.see(ns(took));
            const Clock::duration stood = worker.step(took, took > kSlow);
            if (took > kSlow) troubles.add({Trouble::kSlow, began, took, stood});
            worker.done = done;
        }
    };
    struct alignas(64) Demod : Stage {
        Count weak, weak_turns, specks;  // while there is a signal. The weak signal mode: ns, how many times it turned on
        Count probed;                    // ns of the signal in the banks whose parts were measured
    } demod;
    struct alignas(64) Decode : Stage {
        Count fields, lines, broken;
        Count probed;
        Troubles blind;
        std::atomic<bool> picture{false};  // there is a signal. On bare noise the filters turn on and off all the time, and that is not counted
    } decode;
    std::array<Count, analog::kParts> parts{};  // ns in the probed banks. The first three belong to demod, the others to decode

    Worker demod_thread, decode_thread;  // the first one decodes too while it keeps up

    // Lines for the screen. Call offer() before giving them to VideoFeed, and then whoever reads them knows how long the first ones wait
    void offer() {
        if (!offered_.load(std::memory_order_relaxed)) offered_.store(Clock::now().time_since_epoch().count(), std::memory_order_release);
    }
    Time taken() { return Time(Clock::duration(offered_.exchange(0, std::memory_order_acquire))); }  // {}: unknown

private:
    std::atomic<Clock::rep> offered_{0};
};

}  // namespace vrx

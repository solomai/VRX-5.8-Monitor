// SPDX-License-Identifier: GPL-2.0-only
// Common for sources that set their own pace: the file and the simulator.
#pragma once
#include <mutex>
#include <thread>

#include "source/bank_source.h"

namespace vrx {

// Gives bank capture moments as if an adapter received them.
class Pacer {
public:
    // paced = false: no waiting, at the processing pace
    Pacer(double bank_seconds, bool paced) : bank_(bank_seconds), paced_(paced) {}
    // Waits for the capture of the next bank. If it fell behind by more than 15 ms, skips banks: skipped.
    Time next(uint32_t &skipped);

private:
    static constexpr double kMostLate = 0.015;  // less than the demod age limit: otherwise it would discard everything that arrived
    const double bank_;
    const bool paced_;
    Time start_{};
    uint64_t count_ = 0;
};

class ThreadedSource : public BankSource {
public:
    ~ThreadedSource() override;
    void start(BankSink sink, std::function<void()> changed) final;
    void stop() final;
    SourceStatus status() const final;

protected:
    // The thread body. Returns when stopping() or the data ran out. A subclass calls stop() in its destructor.
    virtual void run() = 0;
    bool stopping() const { return stop_; }
    void deliver(const uint64_t *words, size_t count, const BankInfo &info) { sink_(words, count, info); }
    void set_status(vrx_link link, vrx_error error = VRX_ERROR_NONE);

private:
    BankSink sink_;
    std::function<void()> changed_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    SourceStatus status_;
    std::thread thread_;
};

}  // namespace vrx

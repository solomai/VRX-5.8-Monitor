// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <atomic>
#include <functional>
#include <vector>

#include "source/bank.h"
#include "vrx/core.h"

namespace vrx {

struct SourceStatus {
    vrx_link link = VRX_LINK_CLOSED;
    vrx_error error = VRX_ERROR_NONE;
    uint32_t restarts = 0;  // the stream started over after a failure
    uint32_t moves = 0;     // the adapter was pulled out or reception moved to another socket: what is known about the port no longer applies
};

// How to receive
struct RadioSettings {
    double freq_hz = 5658e6;
    bool fast = true;  // 40 MS/s, otherwise 20
    float gain_db = 30;
    // Scanning: the receiver goes around these steps, step_s seconds on each. Empty: only freq_hz.
    std::vector<ScanStep> steps;
    double step_s = 0;
    uint32_t plan = 0;  // round number, every bank carries it. A different number: the round starts from the first step
    bool operator==(const RadioSettings &) const = default;
};

// A source of banks. The control thread drives it, banks come from the source's own thread.
class BankSource {
public:
    virtual ~BankSource() = default;
    // changed: the source state changed, called from its thread
    virtual void start(BankSink sink, std::function<void()> changed) = 0;
    virtual void stop() = 0;  // sink is not called after return
    virtual SourceStatus status() const = 0;
    virtual void tune(const RadioSettings &) {}  // does not wait; an IQ recording has nothing to change
};

}  // namespace vrx

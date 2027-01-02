// SPDX-License-Identifier: GPL-2.0-only
// Whether the USB port holds the stream: switching 40 → 20 MS/s and the port check at the user's request.
#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>

#include "clock.h"
#include "vrx/core.h"

namespace vrx {

// Source counters since opening
struct UsbCount {
    uint64_t banks = 0, lost = 0;
    uint32_t restarts = 0;
    double loss_since(const UsbCount &then) const {  // fraction lost
        const double more = static_cast<double>(lost - then.lost), all = more + static_cast<double>(banks - then.banks);
        return all > 0 ? more / all : 0;
    }
};

// Automatic rate: 40 MS/s while the port and the CPU keep up. It does not switch back by itself: the port will not get
// better in a minute, and every attempt would cost a break in the picture. It starts over, reset(), on another port and
// after a check with no remarks.
class RateRule {
public:
    static constexpr double kLoss = 0.02;                 // per second
    static constexpr int kBadSeconds = 3, kWindow = 5;    // this many bad seconds of the last
    static constexpr uint32_t kRestarts = 3;              // or this many restarts within kRestartWindow
    static constexpr std::chrono::seconds kRestartWindow{10};

    bool fast() const { return fast_; }
    void reset() { *this = {}; }
    void slow() { short_ |= fast_, slow("the processor falls behind"); }  // half the samples
    bool processor() const { return short_; }  // that was why
    const char *why() const { return why_; }  // why it is not fast, for the log
    // running: banks are coming
    void update(Time now, bool running, const UsbCount &count) {
        if (!fast_) return;
        if (window_at_ == Time{} || now - window_at_ > kRestartWindow) window_at_ = now, restarts_then_ = count.restarts;
        if (count.restarts - restarts_then_ >= kRestarts) slow("stream restarts");
        if (second_at_ == Time{}) second_at_ = now, then_ = count;
        if (now - second_at_ < std::chrono::seconds(1)) return;
        if (running) {
            history_ = (history_ << 1 | (count.loss_since(then_) > kLoss)) & ((1u << kWindow) - 1);
            if (__builtin_popcount(history_) >= kBadSeconds) slow("USB losses");
        }
        second_at_ = now, then_ = count;
    }

private:
    void slow(const char *why) {
        if (std::exchange(fast_, false)) why_ = why;
    }

    bool fast_ = true, short_ = false;
    const char *why_ = "";
    Time second_at_{}, window_at_{};
    UsbCount then_;
    uint32_t restarts_then_ = 0;
    unsigned history_ = 0;
};

// Port check: for 20 s counts losses at 40 MS/s on top of regular viewing
class UsbCheck {
public:
    static constexpr double kSeconds = 20, kPatience = 10;  // how long we wait for a 40 MS/s stream
    static constexpr double kGood = 0.001, kFair = 0.02;    // fraction of losses

    void start(Time now) { *this = {}, result_ = VRX_USB_CHECKING, asked_ = now; }
    void reset() { *this = {}; }
    void stop() {
        if (running()) result_ = VRX_USB_UNKNOWN, done_ = 0;
    }
    bool running() const { return result_ == VRX_USB_CHECKING; }
    // fast: a 40 MS/s stream is running
    void update(Time now, bool fast, const UsbCount &count) {
        if (!running()) return;
        const auto passed = [now](Time since) { return std::chrono::duration<double>(now - since).count(); };
        if (began_ == Time{}) {
            if (fast) began_ = now, then_ = count;
            else if (passed(asked_) > kPatience) result_ = VRX_USB_POOR, loss_ = 1;
            return;
        }
        loss_ = count.loss_since(then_), restarts_ = count.restarts - then_.restarts;
        done_ = std::min(1.0, passed(began_) / kSeconds);
        if (done_ < 1) return;
        result_ = !fast || loss_ > kFair || restarts_ > 1 ? VRX_USB_POOR
                  : loss_ > kGood || restarts_ > 0        ? VRX_USB_FAIR
                                                          : VRX_USB_GOOD;
    }
    vrx_usb result() const { return result_; }
    double done() const { return done_; }
    double loss() const { return loss_; }

private:
    vrx_usb result_ = VRX_USB_UNKNOWN;
    Time asked_{}, began_{};
    UsbCount then_;
    double done_ = 0, loss_ = 0;
    uint32_t restarts_ = 0;
};

}  // namespace vrx

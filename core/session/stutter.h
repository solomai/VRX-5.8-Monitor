// SPDX-License-Identifier: GPL-2.0-only
// Why the picture stood still. Only times go in and a cause comes out: no clock, no threads
#pragma once
#include <span>

#include "clock.h"
#include "pipeline/delay_meter.h"

namespace vrx {

// In the order of the way from the adapter to the screen
enum class Cause { Usb, Demod, Decode, Reception, Screen, Unknown };
constexpr size_t kCauses = 6;

// What was wrong somewhere, and when
struct Evidence {
    enum How { Late, Lost, Slow, Dropped, Blind };
    Cause cause = Cause::Unknown;
    How how = Late;
    Time from{};
    Clock::duration took{};
    Clock::duration part{};  // Slow, Dropped: without a core, < 0: unknown. Blind: without a carrier
};

struct Verdict {
    Cause cause = Cause::Unknown;
    Evidence::How how = Evidence::Late;
    Clock::duration took{}, part{};
    Cause also = Cause::Unknown;  // another one that alone would do half as much or more
    Clock::duration also_took{};
};

// The cause that takes the largest share of the time the picture stood. Nothing is blamed without a trace of its own: without one
// the cause is unknown
Verdict judge(const DelayMeter::Stop &stop, std::span<const Evidence> all);

}  // namespace vrx

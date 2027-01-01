// SPDX-License-Identifier: GPL-2.0-only
#include "session/stutter.h"

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace vrx {

Verdict judge(const DelayMeter::Stop &stop, std::span<const Evidence> all) {
    constexpr std::chrono::milliseconds kBefore{20};  // what is on the screen was received this long ago at most
    constexpr std::chrono::milliseconds kEnough{8};   // less than this does not stop the picture
    constexpr std::chrono::milliseconds kScreen{20};  // lines may wait for the next frame of the screen anyway
    const Time from = stop.from - kBefore, to = stop.to;
    struct Sum {
        Clock::duration took{}, part{}, by[5]{};
        bool known = true;
    };
    // Troubles of one stage may overlap: a slow step and what was dropped because of it
    const auto sum = [&](Cause cause, auto &&fits) {
        std::vector<std::pair<Time, Time>> spans;
        Sum s;
        for (const Evidence &e : all) {
            const Time a = std::max(from, e.from), b = std::min(to, e.from + e.took);
            if (e.cause != cause || b <= a || !fits(e)) continue;
            spans.emplace_back(a, b);
            s.by[e.how] += b - a;
            if (e.part < Clock::duration::zero()) s.known = false;
            else s.part += std::chrono::round<Clock::duration>(e.part * (std::chrono::duration<double>(b - a) / e.took));  // in double: a product of two long times does not fit
        }
        std::sort(spans.begin(), spans.end());
        Time end{};
        for (const auto &[a, b] : spans) s.took += std::max(Clock::duration::zero(), b - std::max(a, end)), end = std::max(end, b);
        return s;
    };
    const auto find = [&](auto &&fits, Clock::duration least) {
        std::array<Sum, kCauses> sums;
        for (const Cause c : {Cause::Usb, Cause::Demod, Cause::Decode, Cause::Reception}) sums[static_cast<size_t>(c)] = sum(c, fits);
        if (stop.ready != Time{})
            if (const auto waited = to - std::max(stop.ready, stop.from); waited > kScreen) sums[static_cast<size_t>(Cause::Screen)].took = waited;
        Verdict v;
        // What comes earlier on the way delays everything after it, so a later stage has to be clearly worse
        for (size_t c = 0; c < kCauses; c++)
            if (sums[c].took > least && 4 * sums[c].took > 5 * v.took) v.cause = static_cast<Cause>(c), v.took = sums[c].took;
        if (v.cause == Cause::Unknown) return v;
        const Sum &best = sums[static_cast<size_t>(v.cause)];
        v.part = best.known ? std::min(best.part, best.took) : Clock::duration{-1};
        v.how = static_cast<Evidence::How>(std::max_element(std::begin(best.by), std::end(best.by)) - std::begin(best.by));
        for (size_t c = 0; c < kCauses; c++)
            if (static_cast<Cause>(c) != v.cause && 2 * sums[c].took >= v.took && sums[c].took > v.also_took) v.also = static_cast<Cause>(c), v.also_took = sums[c].took;
        return v;
    };
    if (const Verdict v = find([](const Evidence &e) { return e.how != Evidence::Dropped; }, kEnough); v.cause != Cause::Unknown) return v;
    // No single long trouble: many small ones, or a few banks lost where the field begins
    return find([](const Evidence &) { return true; }, Clock::duration::zero());
}

}  // namespace vrx

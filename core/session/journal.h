// SPDX-License-Identifier: GPL-2.0-only
// How smoothly the picture goes, what stops it and what the processing costs. The log gets a few lines once a minute of viewing and
// one at every stutter, the app a summary for the user. `control` passes everything in, also the time, so all of it is tested without
// a clock. What the lines say: architecture/log.md
#pragma once
#include <algorithm>
#include <array>
#include <deque>
#include <string>
#include <vector>

#include "pipeline/delay_meter.h"
#include "pipeline/metrics.h"
#include "session/stutter.h"
#include "vrx/core.h"

namespace vrx {

// When the numbers go to the log: every kEvery of viewing. Sooner if what they depend on has changed (the channel, the rate, the
// filters), but a line covers at least kLeast: a user who tries the switches does not fill the log. The first line of a source
// does not wait for the whole minute either: the program may not live that long. Scans do not count
class Interval {
public:
    static constexpr std::chrono::seconds kEvery{60}, kLeast{10};
    void add(Clock::duration viewed) { time_ += viewed; }
    Clock::duration time() const { return time_; }
    void change() {
        changed_ = true;
        mixed_ |= time_ > std::chrono::seconds(1) && time_ < kLeast;
    }
    bool due() const { return time_ >= (first_ || changed_ ? kLeast : kEvery); }
    bool mixed() const { return mixed_; }  // the line covers the time before the change and after it
    void next() { *this = {}, first_ = false; }

private:
    Clock::duration time_{};
    bool first_ = true, changed_ = false, mixed_ = false;
};

class Journal {
public:
    struct Seen {  // as of now
        bool viewing = false;  // a source is running and there is no scan
        bool signal = false;
        double sample_rate = 0, centre_hz = 0;
        float snr_db = 0, gain_db = -1;              // gain < 0: unknown
        float usb_losing = 0, cpu_losing = 0;        // persistent losses, as in vrx_state
        uint32_t restarts = 0;                       // since the source opened
        uint64_t demod_lost = 0, decode_lost = 0;    // since the start of the program
        bool relieved = false;                       // some work has been turned off, because the processor did not keep up
        Time view_changed{};                         // when the picture on the screen changed its size, went out of sight or came back
    };
    using Lines = std::vector<std::string>;  // for the log

    // clock: the time of day as the log writes it
    Journal(Metrics &metrics, DelayMeter &delay, std::string (*clock)(Time)) : metrics_(metrics), delay_(delay), clock_(clock) {}

    // Several times a second while a source is open
    Lines look(Time now, const Seen &seen);
    // The picture stops on purpose: "the channel changed". Such a stop is not a stutter. nullptr: there is no exact moment from
    // which to count how long the picture took to come back
    void moved(Time now, const char *what);
    void settings_changed() { interval_.change(); }
    // Auto search has looked around and come back to the same picture. took: how long there was none
    void scanned(Clock::duration took) { part_.scans++, part_.scan_longest = std::max(part_.scan_longest, took); }
    // What the queues have dropped by now, as in Seen. Without it the end of one source would be counted in the next one
    struct Dropped {
        uint64_t demod = 0, decode = 0;
    };
    void opened(const Dropped &dropped);              // another source
    Lines closed(Time now, const Dropped &dropped);  // the source, no more banks come: what has not been told yet

    Lines report(Time now) const;  // for the top of a saved log: the time since the last lines, and how many stutters there were
    vrx_smoothness smoothness(Time now) const;
    // ", 0.19 s after the channel changed" or ", after 3.2 s without it". on: when the signal appeared. lost: when it had been
    // lost, {}: it was not there since the switching
    std::string waited(Time on, Time lost) const;

private:
    static constexpr size_t kMostLines = 6;  // stutters a minute, the others are only counted
    static constexpr std::chrono::seconds kRecent{60};

    struct Totals {  // since the start of the program
        uint64_t banks = 0, usb_lost = 0, demod_lost = 0, decode_lost = 0;
        uint64_t demod_busy = 0, demod_signal = 0, decode_busy = 0, decode_signal = 0;
        uint64_t weak = 0, weak_turns = 0, specks = 0, fields = 0, lines = 0, broken = 0, demod_probed = 0, decode_probed = 0;
        int64_t stood = 0;
        std::array<uint64_t, analog::kParts> parts{};
        Totals operator-(const Totals &before) const;
    };
    struct Stutters {
        std::array<uint32_t, kCauses> by{};
        uint32_t breaks = 0;  // the signal was lost and came back
        Clock::duration longest{};
        uint32_t all() const;
        std::string text() const;  // "usb 3, screen 2"
    };
    struct Part {  // of the interval that is not in Totals
        Clock::duration signal{}, demod_longest{}, decode_longest{}, blind_longest{}, scan_longest{};
        uint32_t blind = 0, restarts = 0, scans = 0;
        std::vector<float> snr, snr_without;  // with a signal and without
        float gain_low = 0, gain_high = -1;
        Stutters stutters;
    };
    struct Moment {
        Time time{};
        Totals totals;
        Clock::duration signal{};
    };

    Totals totals(const Dropped &dropped) const;
    void collect(Time now, const Seen &seen);
    void take_traces();
    void judge_stops(Time now, Lines &lines);
    void judge_one(const DelayMeter::Stop &stop, Lines &lines);
    void losing(const char *where, float share, Moment &from, Lines &lines);
    bool may_tell(Time now);
    Lines numbers() const;
    void next();
    std::string load(const Totals &spent) const;
    Totals lately(Clock::duration *signal = nullptr) const;

    Metrics &metrics_;
    DelayMeter &delay_;
    std::string (*const clock_)(Time);

    Interval interval_;
    Totals from_, now_;
    Part part_;
    double rate_ = 0, centre_hz_ = 0;  // what the interval is about
    uint32_t restarts_ = 0;
    Time looked_{};
    bool viewing_ = false, relieved_ = false, cpu_short_ = false;
    bool signal_ = false, lost_ = false;  // there was one at the last look; it has gone by itself and is not back yet

    uint64_t usb_seen_ = 0, demod_seen_ = 0, decode_seen_ = 0, blind_seen_ = 0;
    std::deque<Evidence> evidence_;
    std::deque<DelayMeter::Stop> stops_;  // not judged yet
    struct Move {
        Time time;
        const char *what;
        bool lost;  // the signal had been lost before it: auto search starts because of that
    };
    std::deque<Move> moves_;
    Time view_changed_{};
    std::deque<Time> told_;
    Moment usb_losing_{}, cpu_losing_{};
    std::deque<Moment> lately_;  // one a second

    // Since the start of the program
    Stutters all_;
    Clock::duration watched_{};
    std::deque<std::pair<Time, Cause>> recent_;
    Time last_{};
};

}  // namespace vrx

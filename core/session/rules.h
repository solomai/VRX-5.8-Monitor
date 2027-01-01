// SPDX-License-Identifier: GPL-2.0-only
// Rules for viewing, auto search, the map and recording: what to do after a command, a scan pass, a lost signal or adapter.
// No threads, clock or hardware here: time and state come from outside, so a table of tests checks every rule.
#pragma once
#include <optional>

#include "clock.h"
#include "vrx/core.h"

namespace vrx {

class Rules {
public:
    static constexpr std::chrono::seconds kLost{2};  // no signal for this long, and auto search searches again
    static constexpr std::chrono::seconds kMute{60};  // ... and recording stops

    enum class Link {
        Down,    // the adapter is not open yet or cannot be used
        Paused,  // the stream is about to come back
        Running
    };
    // What the session should do
    struct Do {
        bool scan = false;  // start a scan with a clean picture
        int stronger = -1;  // say: switched to this channel because the signal there is stronger
        bool record = false;  // start recording
        std::optional<vrx_stop> stop{};  // stop it
    };
    // What the pass gave. best: where to go from the current channel, -1: stay.
    // rough: the receiver is overloaded, so the transmitter levels are compared imprecisely.
    struct Pass {
        int videos = 0, best = -1;
        bool rough = false;
    };

    // saved: the channel from the last run, -1: there is none, then the app searches by itself
    Do open(int saved);
    void close();
    Do pick(int channel);  // the user's choice, -1: a frequency outside the table
    Do search(bool on);
    Do map(bool open);
    // footage: the pre-record has video. Without it and without a picture there is nothing to record
    Do record(bool on, bool footage);
    Do recorded();  // recording stopped by itself: disk, standard, error
    Do pass(const Pass &pass);
    // Every few dozen milliseconds. hold: scanning is not allowed now (port check), the countdown stands still
    Do tick(Time now, Link link, bool signal, bool hold);
    void every(Clock::duration time) { every_ = left_ = time; }

    vrx_scan scan() const { return scan_; }
    bool recording() const { return recording_; }
    bool picture() const { return scan_ == VRX_SCAN_NONE ? signal_ : scan_ == VRX_SCAN_SEARCH && alive_; }  // there is something to save
    int channel() const { return channel_; }  // the receiver is on it or will return to it
    int keep() const { return keep_; }        // save for the next run, -1: none
    bool searching() const { return search_; }
    bool first() const { return first_; }
    bool alive() const { return alive_; }  // there was a picture before the scan
    bool routine() const { return scan_ == VRX_SCAN_SEARCH && routine_; }  // the time for a scan has come, and nothing else happened
    uint32_t empty() const { return empty_; }
    const char *why() const { return why_; }  // the last event that could change the mode, for the log
    // Until the next scan, < 0: the countdown is not running
    double left() const {
        const bool counts = search_ && !recording_ && scan_ == VRX_SCAN_NONE && link_ == Link::Running && signal_ && !hold_;
        return counts ? std::max(0.0, std::chrono::duration<double>(left_).count()) : -1;
    }

private:
    Do begin_search(bool alive, const char *why);
    Do end_record(vrx_stop reason);
    void view(const char *why);

    vrx_scan scan_ = VRX_SCAN_NONE;
    int channel_ = -1, keep_ = -1;
    bool search_ = false;  // auto search is on
    bool first_ = false;   // there was no channel yet: we search by ourselves until we find one or get stopped
    bool alive_ = false, again_ = false, routine_ = false;
    uint32_t empty_ = 0;  // passes without transmitters
    bool recording_ = false;
    bool owed_ = false;  // auto search was turned on during recording: scan right after it
    const char *why_ = "";

    Link link_ = Link::Down;
    bool signal_ = false, hold_ = false;
    Time at_{};
    Clock::duration every_ = std::chrono::seconds(30), left_ = every_, quiet_{};  // quiet_: no signal for this long
    Clock::duration mute_{};  // the same since the start of recording, also without an adapter
};

}  // namespace vrx

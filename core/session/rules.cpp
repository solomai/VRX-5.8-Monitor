// SPDX-License-Identifier: GPL-2.0-only
#include "session/rules.h"

namespace vrx {

void Rules::view() {
    scan_ = VRX_SCAN_NONE;
    left_ = every_, quiet_ = {};
    signal_ = false;  // unknown yet at the new place
}

Rules::Do Rules::begin_search(bool alive) {
    scan_ = VRX_SCAN_SEARCH;
    alive_ = alive, again_ = false, empty_ = 0;
    return {.scan = true};
}

void Rules::close() {
    const Clock::duration time = every_;
    *this = {};
    every(time);
}

Rules::Do Rules::open(int saved) {
    close();
    channel_ = keep_ = saved;
    first_ = saved < 0;
    return first_ ? begin_search(false) : Do{};
}

Rules::Do Rules::pick(int channel) {
    const Do todo = channel == channel_ && channel >= 0 ? Do{} : end_record(VRX_STOP_CHANNEL);
    first_ = search_ = false;  // otherwise the next scan would cancel the choice
    channel_ = channel;
    keep_ = channel;
    view();
    return todo;
}

Rules::Do Rules::end_record(vrx_stop reason) {
    if (!recording_) return {};
    recording_ = false;
    left_ = every_, quiet_ = {};
    return {.stop = reason};
}

Rules::Do Rules::record(bool on, bool footage) {
    if (on == recording_ || scan_ == VRX_SCAN_MAP) return {};
    if (on) {
        if (!picture() && !footage) return {};
        if (scan_ != VRX_SCAN_NONE) {  // the pass is cancelled, the picture is the same
            view();
            signal_ = alive_;
        }
        recording_ = true, owed_ = false, mute_ = {};
        return {.record = true};
    }
    return {.scan = recorded().scan, .stop = VRX_STOP_USER};
}

Rules::Do Rules::recorded() {
    recording_ = false;
    left_ = every_, quiet_ = {};
    if (search_ && scan_ == VRX_SCAN_NONE && link_ == Link::Running && !hold_ && (owed_ || !signal_)) return begin_search(signal_);
    return {};
}

Rules::Do Rules::search(bool on) {
    if (on == search_ && !(first_ && !on)) return {};
    search_ = on, owed_ = on && recording_;
    if (owed_) return {};
    if (on) return scan_ == VRX_SCAN_SEARCH ? Do{} : begin_search(scan_ == VRX_SCAN_NONE ? signal_ : alive_);
    if (scan_ != VRX_SCAN_SEARCH) return {};
    // The last active channel stays. If there was none yet: R1, but it is not worth saving
    if (first_) channel_ = 0, first_ = false;
    view();
    return {};
}

Rules::Do Rules::map(bool open) {
    if (open == (scan_ == VRX_SCAN_MAP)) return {};
    if (open) {
        if (scan_ == VRX_SCAN_NONE) alive_ = signal_;
        Do todo = end_record(VRX_STOP_MAP);
        scan_ = VRX_SCAN_MAP;
        todo.scan = true;
        return todo;
    }
    if (first_ || (search_ && !alive_)) return begin_search(false);  // there was nothing to show, keep searching
    view();
    return {};
}

Rules::Do Rules::pass(const Pass &p) {
    if (scan_ != VRX_SCAN_SEARCH) return {};
    if (p.videos == 0) {
        empty_++;
        // The decoder shows an even weaker signal than the scan hears. If there was a picture, we go back to it
        if (alive_) view();
        return {};
    }
    if (p.rough && p.videos > 1 && !again_) {  // one more pass, already quieter
        again_ = true;
        return {};
    }
    const bool moved = p.best >= 0 && p.best != channel_;
    if (moved) channel_ = p.best;
    keep_ = channel_, first_ = false;
    view();
    return {.stronger = moved && alive_ ? channel_ : -1};
}

Rules::Do Rules::tick(Time now, Link link, bool signal, bool hold) {
    const Clock::duration passed = at_ == Time{} ? Clock::duration{} : now - at_;
    const Link was = link_;
    at_ = now, link_ = link, hold_ = hold;
    if (recording_) {
        mute_ = link == Link::Running && signal ? Clock::duration{} : mute_ + passed;
        if (mute_ >= kMute) {
            signal_ = false;
            return {.scan = recorded().scan, .stop = VRX_STOP_NO_SIGNAL};
        }
    }
    if (link != Link::Running) {
        signal_ = false;
        if (link == Link::Down && was != Link::Down) {  // after the adapter comes back, the same channel
            if (first_) return begin_search(false);
            view();
        }
        return {};
    }
    if (was != Link::Running) quiet_ = {};
    if (scan_ != VRX_SCAN_NONE) return {};
    signal_ = signal;
    if (signal) quiet_ = {};
    if (!search_ || hold || recording_) return {};
    if (signal) left_ -= passed;
    else quiet_ += passed;
    if (signal ? left_ > Clock::duration{} : quiet_ < kLost) return {};
    return begin_search(signal);
}

}  // namespace vrx

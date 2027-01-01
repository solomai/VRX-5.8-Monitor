// SPDX-License-Identifier: GPL-2.0-only
// Session rules: the event table from the architecture. No time or hardware here, hours pass instantly.
#include <cmath>

#include "check.h"
#include "session/notes.h"
#include "session/reception.h"
#include "session/rules.h"

using namespace std::chrono_literals;
using namespace vrx;
using Link = Rules::Link;

namespace {

constexpr int kR1 = 0, kR4 = 3, kR8 = 7;

// A session in which time goes in steps of 50 ms
struct Table {
    Rules rules;
    Time now{1h};
    Link link = Link::Running;
    bool signal = true, hold = false;
    int scans = 0, stronger = -1, records = 0;
    std::optional<vrx_stop> stopped;

    Table &did(const Rules::Do &todo) {
        scans += todo.scan, records += todo.record;
        if (todo.stop) stopped = todo.stop;
        if (todo.stronger >= 0) stronger = todo.stronger;
        return *this;
    }
    Table &pass(int videos, int best = -1, bool rough = false) { return did(rules.pass({videos, best, rough})); }
    Table &run(Clock::duration time) {
        for (const Time until = now + time; now < until;) now += 50ms, did(rules.tick(now, link, signal, hold));
        return *this;
    }
    bool view(int channel) const { return rules.scan() == VRX_SCAN_NONE && rules.channel() == channel; }
    bool searches() const { return rules.scan() == VRX_SCAN_SEARCH; }
};

// Viewing on a channel with a signal
Table watching(int channel) {
    Table t;
    t.did(t.rules.open(channel)).run(1s);
    return t;
}
Table auto_search(int channel, Clock::duration every = 30s) {
    Table t = watching(channel);
    t.rules.every(every);
    t.did(t.rules.search(true)).pass(1).run(100ms);
    return t;
}

}  // namespace

TEST("C3: the saved channel opens at once, auto search is off") {
    Table t = watching(kR4);
    CHECK(t.view(kR4) && !t.rules.searching() && t.rules.keep() == kR4 && t.scans == 0 && t.rules.left() < 0);
    t.run(1h);
    CHECK(t.view(kR4) && t.scans == 0);
    t.signal = false;
    t.run(1h);
    CHECK(t.view(kR4) && t.scans == 0);  // without auto search it does not search by itself
}

TEST("C12: the first run searches without pauses until a find, does not turn the mode on") {
    Table t;
    t.signal = false, t.link = Link::Down;
    t.did(t.rules.open(-1)).run(3s);
    t.link = Link::Running;
    t.run(1s);
    CHECK(t.searches() && t.scans == 1 && t.rules.keep() < 0);
    t.pass(0).pass(0);
    CHECK(t.searches() && t.rules.empty() == 2 && t.scans == 1);
    t.pass(1, kR8);
    CHECK(t.view(kR8) && t.rules.keep() == kR8 && !t.rules.searching() && t.stronger < 0);
    t.run(1min);
    CHECK(t.view(kR8));
}

TEST("C12: the first search is stopped: R1, but the next run searches again") {
    Table t;
    t.did(t.rules.open(-1)).run(1s).pass(0);
    t.did(t.rules.search(false));
    CHECK(t.view(kR1) && t.rules.keep() < 0 && !t.rules.first());
    t.did(t.rules.search(true));  // then the mode was turned on and off with nothing: R1 is still not saved
    t.pass(0).did(t.rules.search(false));
    CHECK(t.view(kR1) && t.rules.keep() < 0);
    t.did(t.rules.pick(kR1));  // while a selected one is saved
    CHECK(t.rules.keep() == kR1);
}

TEST("C12: the first search and the map: closed without a choice returns to the search") {
    Table t;
    t.did(t.rules.open(-1)).run(1s);
    t.did(t.rules.map(true));
    CHECK(t.rules.scan() == VRX_SCAN_MAP && t.scans == 2);
    t.pass(1, kR8);
    CHECK(t.rules.scan() == VRX_SCAN_MAP);  // the map does not go anywhere by itself
    t.did(t.rules.map(false));
    CHECK(t.searches() && t.scans == 3);
    t.did(t.rules.map(true)).did(t.rules.pick(kR4));
    CHECK(t.view(kR4) && !t.rules.first());
}

TEST("C7: auto search scans at once, then one interval after the end of the previous scan") {
    Table t = watching(kR4);
    t.rules.every(10s);
    t.did(t.rules.search(true));
    CHECK(t.searches() && t.rules.alive() && t.rules.left() < 0);
    t.run(1s).pass(1);
    CHECK(t.view(kR4) && t.stronger < 0);
    t.run(3s);
    CHECK(std::fabs(t.rules.left() - 7) < 0.11);
    t.run(6900ms);
    CHECK(t.view(kR4));
    t.run(200ms);
    CHECK(t.searches() && t.scans == 2);
}

TEST("C8: a move to a stronger one with a message, without a stronger one the channel stays") {
    Table t = auto_search(kR4);
    CHECK(t.view(kR4) && t.stronger < 0);
    t.run(31s);
    CHECK(t.searches());
    t.pass(2, kR8);
    CHECK(t.view(kR8) && t.stronger == kR8 && t.rules.keep() == kR8);
}

TEST("C8: the receiver is overloaded, several transmitters: one more pass, but no more") {
    Table t = auto_search(kR4);
    t.run(31s).pass(2, kR8, true);
    CHECK(t.searches());
    t.pass(2, -1, true);
    CHECK(t.view(kR4));
    t.run(31s).pass(1, -1, true);  // nothing to compare with
    CHECK(t.view(kR4));
}

TEST("C11: turned off mid-scan: the last active channel") {
    Table t = auto_search(kR4);
    t.run(31s).pass(2, kR8).run(31s);
    CHECK(t.searches());
    t.did(t.rules.search(false));
    CHECK(t.view(kR8) && !t.rules.searching());
    t.run(1h);
    CHECK(t.view(kR8));
}

TEST("C11: no transmitter found: the channel that was there before turning on") {
    Table t = watching(kR4);
    t.signal = false;
    t.run(1s);
    t.did(t.rules.search(true));
    CHECK(!t.rules.alive());
    t.pass(0).pass(0).pass(0);
    CHECK(t.searches());
    t.did(t.rules.search(false));
    CHECK(t.view(kR4) && t.rules.keep() == kR4);
}

TEST("C11: choosing a channel turns auto search off, even if the same one is chosen") {
    for (const int channel : {kR4, kR8}) {
        Table t = auto_search(kR4);
        t.did(t.rules.map(true)).did(t.rules.pick(channel));
        CHECK(t.view(channel) && !t.rules.searching() && t.rules.keep() == channel);
        t.did(t.rules.map(false));  // the app closes an already closed map
        CHECK(t.view(channel));
    }
}

TEST("C11: during the map auto search does not change the channel, after it the countdown starts over") {
    Table t = auto_search(kR4, 10s);
    t.run(8s);
    t.did(t.rules.map(true)).run(1min).pass(2, kR8);
    CHECK(t.rules.scan() == VRX_SCAN_MAP && t.rules.channel() == kR4 && t.rules.left() < 0 && t.rules.searching());
    t.did(t.rules.map(false)).run(100ms);
    CHECK(t.view(kR4) && t.rules.left() > 9.7);
}

TEST("auto search from an open map closes it and scans") {
    Table t = watching(kR4);
    t.did(t.rules.map(true)).did(t.rules.search(true));
    CHECK(t.searches() && t.rules.alive());
    t.did(t.rules.map(false));
    CHECK(t.searches());
}

TEST("C12: the signal is gone for 2 s: scanning without pauses; a short break does not reset the countdown") {
    Table t = auto_search(kR4, 10s);
    t.run(4s);
    t.signal = false;
    t.run(1900ms);
    CHECK(t.view(kR4) && t.rules.left() < 0);
    t.signal = true;
    t.run(1s);
    CHECK(std::fabs(t.rules.left() - 4.9) < 0.2);
    t.signal = false;
    t.run(2100ms);
    CHECK(t.searches() && !t.rules.alive());
    t.pass(0).pass(0);
    CHECK(t.searches());
    t.pass(1, kR8);
    CHECK(t.view(kR8) && t.stronger < 0);  // no message needed: there was no picture
}

TEST("a weak picture that the scan does not hear is brought back") {
    Table t = auto_search(kR4, 10s);
    t.run(11s);
    CHECK(t.searches() && t.rules.alive());
    t.pass(0);
    CHECK(t.view(kR4));
    t.signal = false;  // and if it is already gone, search without pauses
    t.run(2100ms).pass(0).pass(0);
    CHECK(t.searches());
}

TEST("the map is closed and there is nothing to show: auto search goes on at once") {
    Table t = auto_search(kR4);
    t.signal = false;
    t.run(3s);
    CHECK(t.searches());
    t.did(t.rules.map(true)).did(t.rules.map(false));
    CHECK(t.searches());
}

TEST("the adapter was disconnected: after it returns the same channel, auto search is kept") {
    Table t = auto_search(kR4, 10s);
    t.run(11s);
    CHECK(t.searches());
    t.link = Link::Paused, t.signal = false;
    t.run(2s);
    CHECK(t.searches());  // a short break in the stream does not cancel the scan
    t.link = Link::Down;
    t.run(1min);
    CHECK(t.view(kR4) && t.rules.searching() && t.rules.left() < 0);
    t.link = Link::Running;
    t.run(1500ms);
    CHECK(t.view(kR4));
    t.signal = true;
    t.run(1s);
    CHECK(t.view(kR4) && t.rules.left() > 8);

    Table first;  // while the first search continues
    first.did(first.rules.open(-1)).run(1s);
    first.link = Link::Down;
    first.run(1min);
    first.link = Link::Running;
    first.run(1s).pass(1, kR8);
    CHECK(first.view(kR8));
}

TEST("back from the background: auto search, turned on before the adapter is ready, goes on, also after an open map") {
    for (const bool map : {false, true}) {  // the same order as in Store.open()
        Table t;
        t.signal = false, t.link = Link::Down;
        t.did(t.rules.open(kR4)).did(t.rules.search(true));
        if (map) t.did(t.rules.map(true));
        t.run(3s);
        t.link = Link::Running;
        t.run(1s);
        CHECK(t.rules.searching() && t.rules.scan() == (map ? VRX_SCAN_MAP : VRX_SCAN_SEARCH));
        if (map) t.did(t.rules.map(false));
        CHECK(t.searches());
        t.pass(1).signal = true;
        t.run(1s);
        CHECK(t.view(kR4) && t.rules.searching() && t.rules.left() > 28);
    }
}

TEST("a stream restart does not count as signal loss") {
    Table t = auto_search(kR4, 30s);
    t.signal = false, t.link = Link::Paused;
    t.run(10s);
    CHECK(t.view(kR4));
    t.link = Link::Running;
    t.run(1900ms);
    CHECK(t.view(kR4));
}

TEST("port check: the countdown stands, scanning does not start") {
    Table t = auto_search(kR4, 5s);
    t.hold = true;
    t.run(20s);
    CHECK(t.view(kR4) && t.rules.left() < 0);
    t.hold = false;
    t.run(6s);
    CHECK(t.searches());
}

TEST("a new interval applies at once") {
    Table t = auto_search(kR4, 60s);
    t.run(20s);
    t.rules.every(2s);
    t.run(2100ms);
    CHECK(t.searches());
}

TEST("a frequency outside the table: we return to it, but do not save it") {
    Table t = watching(kR4);
    t.did(t.rules.pick(-1)).run(1s);
    CHECK(t.view(-1) && t.rules.keep() < 0);
    t.did(t.rules.map(true)).did(t.rules.map(false));
    CHECK(t.view(-1));
}

namespace {

struct Air {
    WeakWatch watch;
    Time now{1h};
    uint32_t run(Clock::duration time, float snr, bool watching = true) {
        for (const Time until = now + time; now < until;) now += 50ms, watch.update(now, watching, snr);
        return watch.warning();
    }
};

}  // namespace

TEST("V11: weak reception only after a good one, within a second, with a new number after a good one") {
    Air a;
    CHECK(!a.run(1min, 6));  // the transmitter is far from the start: silent
    CHECK(!a.run(1s, 20) && !a.run(5s, 6));  // it was good too briefly
    CHECK(!a.run(3s, 20));
    CHECK(!a.run(500ms, 6));
    CHECK(a.run(1s, 6) == 1);
    CHECK(a.run(1min, 9.5f) == 1);   // does not blink between the thresholds
    CHECK(!a.run(1s, 10.5f));
    CHECK(a.run(2s, 8) == 1);        // there was no good reception yet: the same warning
    CHECK(!a.run(3s, 15) && a.run(2s, 8) == 2);
}

TEST("V11: the signal is gone or a scan runs: silent, a short break does not reset readiness") {
    Air a;
    a.run(3s, 20);
    CHECK(a.run(2s, 7) == 1 && !a.run(50ms, 7, false));
    CHECK(!a.run(1s, 0, false) && a.run(2s, 7));   // this happens during an auto search scan
    CHECK(!a.run(3s, 0, false) && !a.run(10s, 7)); // the transmitter was turned off
    a.run(3s, 20);
    CHECK(a.run(2s, 7));
    a.watch.reset();  // another channel
    CHECK(!a.run(10s, 7));
}

TEST("losses: steady ones are visible, single seconds are not") {
    LossWatch w;
    Time now{1h};
    uint64_t taken = 0, lost = 0;
    const auto second = [&](double share) {
        for (int k = 0; k < 20; k++) {
            now += 50ms;
            taken += static_cast<uint64_t>(250 * (1 - share)), lost += static_cast<uint64_t>(250 * share);
            w.update(now, taken, lost);
        }
        return w.losing();
    };
    second(0);
    CHECK(second(0.1) == 0 && second(0) == 0 && second(0.1) == 0);
    second(0.1);  // the conclusion appears when the second has already passed
    CHECK(second(0.1) > 0.05f);
    for (int k = 0; k < 4; k++) CHECK(second(0) > 0);
    second(0);
    CHECK(second(0) == 0);
    for (int k = 0; k < 5; k++) second(0.1);
    CHECK(w.losing() > 0.08f);
    const uint64_t before = taken;
    now += 10s, w.update(now, taken, lost);  // a scan: the counters stand still, the conclusion is the same
    CHECK(taken == before && w.losing() > 0.08f);
    w.update(now, 0, 0);  // a new source
    CHECK(second(0.1) > 0);
}

TEST("C9: during recording auto search is paused, after the stop the countdown starts over") {
    Table t = auto_search(kR4, 10s);
    t.run(6s).did(t.rules.record(true, false));
    CHECK(t.rules.recording() && t.records == 1 && t.rules.left() < 0);
    const int scans = t.scans;
    t.run(1h);
    CHECK(t.view(kR4) && t.scans == scans && t.rules.searching());
    t.did(t.rules.record(false, false));
    CHECK(t.stopped == VRX_STOP_USER && !t.rules.recording() && t.rules.left() == 10);
    t.run(9s);
    CHECK(t.scans == scans);
    t.run(2s);
    CHECK(t.scans == scans + 1);
}

TEST("C9: the map, another channel and frequency stop recording, the same channel does not") {
    Table t = watching(kR4);
    t.did(t.rules.record(true, false)).did(t.rules.pick(kR4));
    CHECK(t.rules.recording() && !t.stopped);
    t.did(t.rules.pick(kR8));
    CHECK(!t.rules.recording() && t.stopped == VRX_STOP_CHANNEL && t.view(kR8));
    t.stopped.reset();
    t.run(1s).did(t.rules.record(true, false)).did(t.rules.map(true));
    CHECK(!t.rules.recording() && t.stopped == VRX_STOP_MAP && t.rules.scan() == VRX_SCAN_MAP);
    t.did(t.rules.record(true, true));  // on the map the button is inactive
    CHECK(!t.rules.recording());
    t.did(t.rules.map(false)).run(1s);
    CHECK(t.view(kR8) && !t.rules.recording());  // does not resume by itself
    t.did(t.rules.pick(-1)).run(1s).did(t.rules.record(true, false));
    t.stopped.reset();
    t.did(t.rules.pick(-1));  // another frequency outside the table
    CHECK(t.stopped == VRX_STOP_CHANNEL);
}

TEST("C9: 'Record' during a scan with a live picture interrupts it, without a picture does nothing") {
    Table t = auto_search(kR4, 10s);
    t.run(11s);
    CHECK(t.searches() && t.rules.picture());
    t.did(t.rules.record(true, false));
    CHECK(t.view(kR4) && t.rules.recording() && t.records == 1);
    t.did(t.rules.pass({2, kR8, false}));  // a pass that was just ending
    CHECK(t.view(kR4) && t.rules.recording());

    Table first;
    first.signal = false;
    first.did(first.rules.open(-1)).run(1s).did(first.rules.record(true, false));
    CHECK(first.searches() && !first.rules.recording());
    Table empty = watching(kR4);
    empty.signal = false;
    empty.run(1s).did(empty.rules.record(true, false));
    CHECK(!empty.rules.recording() && !empty.rules.picture());
}

TEST("D10: recording survives signal loss up to 60 s, then stops") {
    Table t = watching(kR4);
    t.did(t.rules.record(true, false));
    t.signal = false;
    t.run(59s);
    CHECK(t.rules.recording());
    t.signal = true;
    t.run(1s);
    t.signal = false;
    t.run(59s);
    CHECK(t.rules.recording());
    t.run(2s);
    CHECK(!t.rules.recording() && t.stopped == VRX_STOP_NO_SIGNAL && t.view(kR4) && t.scans == 0);
}

TEST("D10: a disconnected adapter is the same signal loss") {
    Table t = watching(kR4);
    t.did(t.rules.record(true, false));
    t.link = Link::Down;
    t.run(30s);
    CHECK(t.rules.recording());
    t.link = Link::Running;
    t.run(1s);
    t.link = Link::Paused;
    t.run(59s);
    CHECK(t.rules.recording());
    t.run(2s);
    CHECK(t.stopped == VRX_STOP_NO_SIGNAL);
}

TEST("D10, C9: after such a stop auto search scans at once") {
    Table t = auto_search(kR4);
    t.did(t.rules.record(true, false));
    const int scans = t.scans;
    t.signal = false;
    t.run(59s);
    CHECK(t.scans == scans);
    t.run(2s);
    CHECK(t.stopped == VRX_STOP_NO_SIGNAL && t.searches() && t.scans == scans + 1);
}

TEST("D9: recording without a signal is possible while the buffer has video, 60 s from the press") {
    Table t = watching(kR4);
    t.signal = false;
    t.run(5min).did(t.rules.record(true, true));
    CHECK(t.rules.recording() && t.records == 1);
    t.run(59s);
    CHECK(t.rules.recording());
    t.run(2s);
    CHECK(t.stopped == VRX_STOP_NO_SIGNAL);
}

TEST("auto search turned on during recording scans after it stops") {
    Table t = watching(kR4);
    t.did(t.rules.record(true, false)).did(t.rules.search(true));
    CHECK(t.rules.searching() && t.scans == 0 && t.rules.recording());
    t.run(10s).did(t.rules.recorded());  // stopped by itself: disk or standard
    CHECK(t.searches() && t.scans == 1 && !t.rules.recording());
    Table off = watching(kR4);
    off.did(off.rules.record(true, false)).did(off.rules.search(true)).did(off.rules.search(false)).did(off.rules.record(false, false));
    CHECK(off.view(kR4) && off.scans == 0);
}

TEST("log: all settings first, then a switch at once, a slider in one line when it calms down") {
    SettingsNote note;
    Time now{1h};
    CHECK(!note.waiting() && note.tell(now).empty());
    note.toggle("comb", true, now), note.put("gain", "auto", now), note.slide("saturation", "0.00", now);
    CHECK(note.waiting() && note.tell(now + 900ms).empty());  // settings come in several commands
    CHECK(note.tell(now + 1s) == "comb on, gain auto, saturation 0.00" && !note.waiting());
    for (int k = 0; k < 100; k++) {
        note.slide("saturation", "0." + std::to_string(10 + k % 90), now += 50ms);
        CHECK(note.tell(now).empty());
    }
    note.toggle("comb", false, now);
    CHECK(note.tell(now) == "comb on -> off" && note.waiting());  // the slider does not hold the switch back
    CHECK(note.tell(now + 1s) == "saturation 0.00 -> 0.19" && !note.waiting());
    note.slide("saturation", "0.50", now += 5s), note.slide("saturation", "0.19", now);  // moved back: nothing changed
    CHECK(!note.waiting() && note.tell(now + 1s).empty());
    note.put("gain", "30 dB", now);
    CHECK(note.tell(now) == "gain auto -> 30 dB");
    note.slide("gain", "31 dB", now);
    CHECK(note.tell(now).empty() && note.tell(now, true) == "gain 30 dB -> 31 dB");  // closing the program does not wait
    CHECK(note.all() == "comb off, gain 31 dB, saturation 0.19");

    SettingsNote late;  // the source opens before the second of silence has passed
    late.toggle("comb", false, now);
    CHECK(late.tell(now, true) == "comb off");
    late.put("rate", "auto", now);  // came later: there is no value before it
    CHECK(late.tell(now) == "rate auto");
}

TEST("log: switches turned all at once are one change") {
    SettingsNote note;
    Time now{1h};
    const auto filters = [&](bool comb, bool sparkles, bool hold) {
        note.put("receivers", "both", now);
        note.toggle("comb", comb, now, "filters"), note.toggle("sparkles", sparkles, now, "filters"), note.toggle("hold torn", hold, now, "filters");
        note.toggle("smooth lines", false, now, "enhancements"), note.toggle("auto levels", true, now, "enhancements");
    };
    filters(true, true, false);
    CHECK(note.tell(now, true) == "receivers both, comb on, sparkles on, hold torn off, smooth lines off, auto levels on");  // every option by its name
    CHECK(note.all() == "receivers both, filters on (comb, sparkles), enhancements on (auto levels)");
    filters(false, false, false);
    CHECK(note.tell(now) == "filters off (comb, sparkles)" && note.all() == "receivers both, filters off, enhancements on (auto levels)");
    filters(true, true, true);
    CHECK(note.tell(now) == "filters on (comb, sparkles, hold torn)");
    filters(true, false, true);
    CHECK(note.tell(now) == "sparkles on -> off");
    filters(false, true, true);
    CHECK(note.tell(now) == "comb on -> off, sparkles off -> on");
}

TEST("log: a group that comes after the first line is told by its names, those that are off too") {
    for (const bool comb : {true, false}) {
        SettingsNote note;
        Time now{1h};
        note.put("rate", "auto", now);
        CHECK(note.tell(now, true) == "rate auto");
        const auto filters = [&](bool first, bool others) {
            note.toggle("comb", first, now, "filters"), note.toggle("sparkles", others, now, "filters"), note.toggle("weak signal", others, now, "filters");
        };
        filters(comb, false);
        CHECK(note.tell(now) == (comb ? "comb on, sparkles off, weak signal off" : "comb off, sparkles off, weak signal off"));
        filters(true, true);
        CHECK(note.tell(now) == (comb ? "sparkles off -> on, weak signal off -> on" : "filters on (comb, sparkles, weak signal)"));  // from now on as usual
        filters(false, false);
        CHECK(note.tell(now) == "filters off (comb, sparkles, weak signal)");
    }
}

TEST("log: a scan by the clock is a routine one, any other is not") {
    Table t = watching(kR4);
    t.did(t.rules.search(true));
    CHECK(t.searches() && !t.rules.routine());  // the user has asked for it
    t.pass(1);
    CHECK(!t.rules.routine());
    for (const bool empty : {false, true}) {
        t.run(31s);
        CHECK(t.searches() && t.rules.routine());
        t.pass(empty ? 0 : 1, kR4);
        CHECK(t.view(kR4) && !t.rules.routine());
    }
    t.run(31s).did(t.rules.map(true));
    CHECK(!t.rules.routine());
    t.did(t.rules.map(false)).run(1s);
    t.signal = false;
    t.run(3s);
    CHECK(t.searches() && !t.rules.routine());  // the signal is lost
    t.pass(1, kR8);
    t.signal = true;
    t.run(1s).did(t.rules.record(true, false)).run(31s).did(t.rules.search(false)).did(t.rules.search(true)).did(t.rules.record(false, false));
    CHECK(t.searches() && !t.rules.routine());  // it was waiting for the end of the recording
}

TEST("log: every change of the mode has a reason") {
    const auto why = [](const Table &t) { return std::string(t.rules.why()); };
    Table t;
    t.did(t.rules.open(-1));
    CHECK(t.searches() && why(t) == "no saved channel");
    t.did(t.rules.search(false));
    CHECK(t.view(kR1) && why(t) == "search stopped");
    t = watching(kR4);
    CHECK(why(t) == "source opened");
    t.did(t.rules.pick(kR8));
    CHECK(why(t) == "channel chosen");
    t.did(t.rules.map(true));
    CHECK(why(t) == "map opened");
    t.did(t.rules.map(false));
    CHECK(t.view(kR8) && why(t) == "map closed");
    t.run(1s).did(t.rules.search(true));
    CHECK(t.searches() && why(t) == "auto search turned on");
    t.pass(1);
    CHECK(t.view(kR8) && why(t) == "scan finished");
    t.run(31s);
    CHECK(t.searches() && why(t) == "time to scan");
    t.pass(0);  // the decoder sees a weaker signal
    CHECK(t.view(kR8) && why(t) == "nothing found");
    t.run(31s).pass(2, kR4);
    CHECK(t.view(kR4) && why(t) == "stronger signal");
    t.signal = false;
    t.run(3s);
    CHECK(t.searches() && why(t) == "no signal for 2 s");
    t.pass(1, kR8);
    CHECK(t.view(kR8) && why(t) == "transmitter found");
    t.signal = true;
    t.run(31s).did(t.rules.record(true, false));
    CHECK(t.view(kR8) && t.rules.recording() && why(t) == "recording started");
    t.signal = false;
    t.run(61s);
    CHECK(t.searches() && why(t) == "recording stopped");
    t.link = Link::Down;
    t.run(1s);
    CHECK(t.view(kR8) && why(t) == "adapter gone");
    t.did(t.rules.search(false));
    CHECK(t.view(kR8) && why(t) == "auto search turned off");
}

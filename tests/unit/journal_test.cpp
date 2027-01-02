// SPDX-License-Identifier: GPL-2.0-only
// Does the log tell the truth about what went wrong? First on made up numbers with a made up clock, then on the real pipeline with one
// of its stages slowed down on purpose: the log has to name that stage.
#include "session/journal.h"

#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <thread>

#include "check.h"
#include "pipeline/pipeline.h"
#include "platform/device.h"
#include "platform/threads.h"
#include "source/sim_source.h"

using namespace std::chrono_literals;
using namespace vrx;

namespace {

const Time kStart{1h};

bool has(const std::string &text, const std::string &what) {
    if (text.find(what) != std::string::npos) return true;
    std::printf("  no \"%s\" in \"%s\"\n", what.c_str(), text.c_str());
    return false;
}

std::string time_of(Time t) {
    char text[32];
    std::snprintf(text, sizeof text, "+%.3f", std::chrono::duration<double>(t - kStart).count());
    return text;
}

// A minute of viewing takes no time here. Everything a real source and a real screen would have done is written down by hand
struct Made {
    Metrics metrics;
    DelayMeter delay;
    Journal journal{metrics, delay, time_of};
    Journal::Seen seen{.viewing = true, .signal = true, .sample_rate = 40e6, .centre_hz = 5917e6, .snr_db = 20, .gain_db = 30};
    Time now = kStart, drawn = kStart;
    double demod = 0.3, decode = 0.2;  // the load
    std::vector<std::string> all;

    Made() { open(), journal.look(now, seen); }
    void open() { journal.opened({seen.demod_lost, seen.decode_lost}); }
    void close() { add(journal.closed(now, {seen.demod_lost, seen.decode_lost})); }
    void add(const Journal::Lines &lines) { all.insert(all.end(), lines.begin(), lines.end()); }
    void run(Clock::duration time, bool draws = true) {
        for (const Time end = now + time; now < end;) {
            now += 50ms;
            for (; draws && drawn + 20ms <= now; drawn += 20ms) draw(drawn + 20ms);
            if (!draws) drawn = now;
            if (seen.viewing) {
                metrics.usb.banks.add(244);
                const uint64_t signal = ns(50ms);
                metrics.demod.signal.add(signal), metrics.demod.busy.add(static_cast<uint64_t>(demod * 50e6)), metrics.demod.longest.see(ns(1200us));
                metrics.decode.signal.add(signal), metrics.decode.busy.add(static_cast<uint64_t>(decode * 50e6)), metrics.decode.longest.see(ns(800us));
                if (seen.signal) metrics.decode.fields.add(ns(now - kStart) / 20'000'000 - ns(now - kStart - 50ms) / 20'000'000), metrics.decode.lines.add(780), metrics.decode.broken.add(8);
            }
            add(journal.look(now, seen));
        }
    }
    void draw(Time t) { delay.taken(std::vector<Time>(288, t - 10ms)), delay.shown(t); }
    // The picture stands for so long because of this
    void stop(Clock::duration time, Troubles *where, Trouble::Kind kind, Clock::duration part = {}) {
        const Time from = drawn;
        if (where) where->add({kind, from + 5ms, time, part});
        now = from + time;
        draw(drawn = now);
    }
    int count(const std::string &what) const {
        int n = 0;
        for (const std::string &one : all) n += one.find(what) != std::string::npos;
        return n;
    }
    std::string last(const std::string &start) const {
        for (auto one = all.rbegin(); one != all.rend(); ++one)
            if (one->starts_with(start)) return *one;
        return "no line";
    }
};

DelayMeter::Stop stood(Clock::duration time, Clock::duration ready = {}) { return {kStart, kStart + time, ready == Clock::duration{} ? Time{} : kStart + ready}; }

}  // namespace

// ---------------------------------------------------------------------------------------------------- the cause

TEST("cause: each stage is known by its own trace") {
    const auto because = [](Cause cause, Evidence::How how) {
        const Evidence one[] = {{cause, how, kStart + 5ms, 60ms, 50ms}};
        return judge(stood(80ms), one);
    };
    for (const auto &[cause, how] : {std::pair(Cause::Usb, Evidence::Late), std::pair(Cause::Usb, Evidence::Lost), std::pair(Cause::Demod, Evidence::Slow),
                                     std::pair(Cause::Decode, Evidence::Slow), std::pair(Cause::Decode, Evidence::Dropped), std::pair(Cause::Reception, Evidence::Blind)}) {
        const Verdict v = because(cause, how);
        CHECK(v.cause == cause && v.how == how && v.took == 60ms && v.part == 50ms && v.also == Cause::Unknown);
    }
}

TEST("cause: without a trace nobody is blamed") {
    CHECK(judge(stood(80ms), {}).cause == Cause::Unknown);
    const Evidence other[] = {{Cause::Demod, Evidence::Slow, kStart - 200ms, 100ms}, {Cause::Usb, Evidence::Late, kStart + 81ms, 50ms}};
    CHECK(judge(stood(80ms), other).cause == Cause::Unknown);  // it was before the stop, or after it
    CHECK(judge(stood(80ms, 70ms), {}).cause == Cause::Unknown);  // the lines came late, and the screen took them at once
}

TEST("cause: the screen is to blame only when there was something to draw") {
    const Verdict v = judge(stood(80ms, 15ms), {});
    CHECK(v.cause == Cause::Screen && v.took == 65ms);
    const Evidence slow[] = {{Cause::Decode, Evidence::Slow, kStart + 1ms, 70ms}};
    CHECK(judge(stood(80ms, 72ms), slow).cause == Cause::Decode);
}

TEST("cause: a stage that only waited for the one before it is not blamed") {
    // The adapter was silent for 60 ms, then everything came at once and took the processor a while
    const Evidence usb[] = {{Cause::Decode, Evidence::Slow, kStart + 62ms, 12ms}, {Cause::Usb, Evidence::Late, kStart, 60ms}};
    CHECK(judge(stood(80ms), usb).cause == Cause::Usb && judge(stood(80ms), usb).also == Cause::Unknown);
    // Equally long: the earlier one explains both
    const Evidence equal[] = {{Cause::Decode, Evidence::Slow, kStart, 50ms}, {Cause::Demod, Evidence::Slow, kStart, 46ms}};
    CHECK(judge(stood(80ms), equal).cause == Cause::Demod && judge(stood(80ms), equal).also == Cause::Decode);
    const Evidence longer[] = {{Cause::Decode, Evidence::Slow, kStart, 70ms}, {Cause::Demod, Evidence::Slow, kStart, 46ms}};
    CHECK(judge(stood(80ms), longer).cause == Cause::Decode);
}

TEST("cause: pieces that overlap are not counted twice, small ones count when there is nothing else") {
    const Evidence twice[] = {{Cause::Demod, Evidence::Slow, kStart, 30ms, 30ms}, {Cause::Demod, Evidence::Slow, kStart + 20ms, 20ms, 0ms}};
    const Verdict v = judge(stood(80ms), twice);
    CHECK(v.took == 40ms && v.part == 30ms);
    const Evidence unknown[] = {{Cause::Demod, Evidence::Slow, kStart, 30ms, Clock::duration{-1}}};
    CHECK(judge(stood(80ms), unknown).part < 0ms);
    const Evidence few[] = {{Cause::Usb, Evidence::Lost, kStart + 10ms, 1ms}};
    CHECK(judge(stood(60ms), few).cause == Cause::Usb);
    // What the queue dropped is a consequence while there is a cause
    const Evidence dropped[] = {{Cause::Decode, Evidence::Dropped, kStart, 50ms}, {Cause::Usb, Evidence::Late, kStart + 10ms, 30ms}};
    CHECK(judge(stood(80ms), dropped).cause == Cause::Usb);
}

// ---------------------------------------------------------------------------------------------------- counting

TEST("cause: a very long stop has the right share too") {
    for (const Clock::duration time : {3s, 4s, 10s, 3600s}) {  // in ns two of these multiplied do not fit into 64 bits
        const Evidence whole[] = {{Cause::Demod, Evidence::Slow, kStart, time, time}};
        CHECK(judge(stood(time), whole).took == time && judge(stood(time), whole).part == time);
        const Evidence half[] = {{Cause::Demod, Evidence::Slow, kStart, 2 * time, time}};  // it goes on after the picture is back
        CHECK(judge(stood(time), half).took == time && judge(stood(time), half).part == time / 2);
    }
}

TEST("metrics: troubles are read once each, what was written over is skipped") {
    Troubles all;
    uint64_t seen = 0;
    const auto read = [&] {
        std::vector<int64_t> took;
        all.read(seen, [&](const Trouble &t) { took.push_back(t.took.count()); });
        return took;
    };
    const auto add = [&](int from, int to) {
        for (int k = from; k < to; k++) all.add({Trouble::kSlow, kStart, Clock::duration(k), {}});
    };
    CHECK(read().empty());
    add(0, 3);
    CHECK(read() == (std::vector<int64_t>{0, 1, 2}) && read().empty());
    add(3, 203);
    const std::vector<int64_t> last = read();
    CHECK(last.size() == 63 && last.front() == 140 && last.back() == 202);  // the oldest of the 64 may be the one that is being written over
}

TEST("metrics: banks that are late or missing leave a trace with their time") {
    Metrics::Usb usb;
    uint64_t seen = 0;
    BankInfo info{.sample_rate = 40e6, .run = 1};
    Time captured = kStart;
    std::vector<Trouble> all;
    const auto send = [&](Clock::duration late, uint32_t lost = 0) {
        captured += (lost + 1) * 204800ns, info.captured = captured, info.lost = lost;
        usb.arrived(captured + late, 8192, info);
        all.clear(), usb.troubles.read(seen, [&](const Trouble &t) { all.push_back(t); });
    };
    for (int k = 0; k < 100; k++) send(2ms);
    CHECK(all.empty() && usb.banks.get() == 100);
    send(30ms);
    CHECK(all.size() == 1 && all[0].kind == Trouble::kLate && all[0].from == captured && all[0].took == 30ms);
    send(29ms);
    CHECK(all.empty());  // the rest of the same burst
    send(1ms), send(1ms, 50);
    CHECK(all.size() == 1 && all[0].kind == Trouble::kLost && all[0].took == 50 * 204800ns && all[0].from + all[0].took == captured - 204800ns && usb.lost.get() == 50);
    // Another run: the clock of captures starts over, and how long there was nothing is known from the arrival
    const Time before = captured + 1ms;
    info.run = 2, captured += 700ms, send(0ms);
    CHECK(all.size() == 1 && all[0].kind == Trouble::kLate && all[0].from == before);
}

// ---------------------------------------------------------------------------------------------------- when and what the log gets

TEST("log: numbers once per minute of viewing, the first ones sooner") {
    Interval interval;
    const auto count = [&](std::chrono::seconds time) {
        int n = 0;
        for (auto t = 0ms; t < time; t += 50ms) {
            interval.add(50ms);
            if (interval.due()) n++, interval.next();
        }
        return n;
    };
    CHECK(count(9s) == 0 && count(1s) == 1);
    CHECK(count(600s) == 10 && !interval.mixed());
    // A change that the numbers depend on ends the line, but a line covers 10 s at least
    CHECK(count(30s) == 0);
    interval.change();
    CHECK(interval.due() && !interval.mixed());
    interval.next();
    CHECK(count(5s) == 0);
    interval.change();
    CHECK(!interval.due() && interval.mixed());
    CHECK(count(5s) == 1);
    int n = 0;
    for (int k = 0; k < 600; k++) interval.change(), n += count(1s);  // the user tries every switch for ten minutes
    CHECK(n == 60);
}

TEST("log: a quiet minute, every number in its place") {
    Made m;
    m.run(9900ms);
    CHECK(m.all.empty());
    m.run(100ms);
    CHECK(m.count("perf: ") == 1 && m.count("reception: ") == 1 && m.count("filters: ") == 1);
    m.metrics.demod.weak.add(ns(12s)), m.metrics.demod.weak_turns.add(3), m.metrics.demod.specks.add(41 * 3000);
    m.metrics.demod.probed.add(1000), m.metrics.decode.probed.add(2000);
    m.metrics.parts[analog::kChannelPart].add(123), m.metrics.parts[analog::kLinesPart].add(244);
    m.run(50s);
    m.seen.snr_db = 14, m.seen.gain_db = 33;
    m.run(10s);
    CHECK(m.all.size() == 6);
    for (const char *one : {"perf", "reception", "filters"}) std::printf("  %s\n", m.last(one).c_str());
    CHECK(has(m.last("perf"), "perf: 60 s at 40 MS/s, 5917 MHz, signal 60 s; load demod 30 %, decode 20 %, longest 1.2 and 0.8 ms; lost nothing; "
                              "50.0 fields/s, 50.0 drawn/s, delay 10."));
    CHECK(m.last("perf").ends_with(" ms; no stutters"));
    CHECK(m.last("reception") == "reception: SNR 14/20/20 dB, gain 30-33 dB, broken lines 1.0 %, fades 0");
    CHECK(m.last("filters") == "filters: weak signal at work 12.0 s, turned on 3 times; specks 41.0 a field; cost channel 12.3, lines 12.2 %");
}

TEST("log: losses, restarts and the lack of processors are in the same line") {
    Made m;
    m.run(10s);
    m.metrics.usb.lost.add(2928), m.seen.demod_lost = 1464, m.seen.decode_lost = 2928, m.seen.restarts = 2;
    m.demod = 0.95, m.decode = 1.2;
    m.run(60s);
    CHECK(has(m.last("perf"), "load demod 95 %, decode 120 %, longest 1.2 and 0.8 ms; lost usb 0.99, demod 0.50, decode 1.00 %, restarts 2; "));
}

TEST("log: without a signal there is nothing to say about the picture, and a scan is not viewing") {
    Made m;
    m.seen.signal = false, m.seen.snr_db = 3;
    m.run(10s, false);
    CHECK(m.all.size() == 2 && m.all[0] == "perf: 10 s at 40 MS/s, 5917 MHz, signal 0 s; load demod 30 %, decode 20 %, longest 1.2 and 0.8 ms; lost nothing");
    CHECK(m.all[1] == "reception: no signal, SNR 3/3/3 dB, gain 30-30 dB");
    m.seen.viewing = false;
    m.run(600s, false);
    CHECK(m.all.size() == 2);
}

TEST("log: another channel or setting starts new numbers") {
    Made m;
    m.run(30s);
    m.journal.moved(m.now, "the channel changed"), m.seen.centre_hz = 5800e6;
    m.run(50ms);
    CHECK(m.count("perf: ") == 2 && has(m.last("perf"), "perf: 20 s at 40 MS/s, 5917 MHz"));
    m.run(5s);
    m.journal.settings_changed();
    m.run(4900ms);
    CHECK(m.count("perf: ") == 2);
    m.run(100ms);
    CHECK(m.count("perf: ") == 3 && has(m.last("perf"), ", 5800 MHz") && m.last("perf").ends_with("; something was switched meanwhile"));
}

TEST("log: the source closes: the rest of the numbers and the last stutter") {
    Made m;
    m.run(14s);
    m.stop(90ms, &m.metrics.decode.troubles, Trouble::kSlow, 80ms);
    m.add(m.journal.look(m.now, m.seen));
    CHECK(m.count("problem: ") == 0);  // a thread may still be writing down what has happened
    m.close();
    CHECK(m.count("problem: stood 90 ms") == 1 && m.count("perf: 4 s at") == 1);
    m.open();
    m.run(3s);
    CHECK(m.count("perf: ") == 2);
    m.close();
    CHECK(has(m.last("perf"), "perf: 3 s at") && m.last("perf").ends_with("no stutters"));
}

TEST("log: what happened right before the source closed is told then, and the next source does not get it") {
    for (const auto pause : {1s, 10s}) {
        Made m;
        const auto open = [&] {
            m.now += pause, m.open(), m.journal.moved(m.now, "the source opened");
            m.seen.viewing = m.seen.signal = true;
            m.draw(m.drawn = m.now += 200ms);
        };
        m.run(5s);
        m.stop(80ms, &m.metrics.demod.troubles, Trouble::kSlow);  // and no look() after it
        m.close();
        CHECK(m.count("problem: ") == 1 && has(m.last("problem"), "problem: stood 80 ms from +5.000: demod 75 ms"));
        CHECK(has(m.last("perf"), "; stutters 1: demod 1, longest 80 ms"));
        // One more while it is closed: the last lines were still being drawn
        m.stop(80ms, &m.metrics.decode.troubles, Trouble::kSlow);
        open(), m.run(12s);
        CHECK(m.count("problem: ") == 1 && m.last("perf").ends_with("; no stutters"));
        CHECK(m.journal.smoothness(m.now).stutters[VRX_CAUSE_PROCESSOR] == 1 && m.journal.smoothness(m.now).stutters[VRX_CAUSE_UNKNOWN] == 0);
        // The signal was lost, and the source closed while auto search was looking for it
        m.seen.signal = false, m.run(2s, false);
        m.seen.viewing = false, m.journal.moved(m.now, "the scan began"), m.run(2s, false);
        m.close(), open(), m.run(12s);
        CHECK(m.last("reception").ends_with(", fades 0") && m.journal.smoothness(m.now).breaks == 0);
    }
}

TEST("log: what was lost right before the source closed is in its own numbers, and not in those of the next one") {
    Made m;
    m.run(15s);
    const auto lose = [&] { m.metrics.usb.lost.add(244), m.seen.demod_lost += 50, m.seen.decode_lost += 30, m.metrics.demod.longest.see(ns(7ms)); };
    lose();  // and no look() after it
    m.close();
    CHECK(has(m.last("perf"), "perf: 5 s at") && has(m.last("perf"), "; lost usb 0.99, demod 0.20, decode 0.12 %") && has(m.last("perf"), ", longest 7.0 and 0.8 ms"));
    lose();  // the queues were not empty yet
    m.open(), m.run(12s);
    CHECK(has(m.last("perf"), "perf: 10 s at") && has(m.last("perf"), "; lost nothing; ") && has(m.last("perf"), ", longest 1.2 and 0.8 ms"));
}

TEST("log: scans that change nothing are only counted") {
    Made m;
    m.run(11s);
    CHECK(!m.last("perf").ends_with(" s"));
    m.journal.scanned(1200ms), m.journal.scanned(1740ms), m.journal.scanned(-3s);  // the last one: the signal held all the time
    m.run(60s);
    CHECK(m.last("perf").ends_with("; no stutters; scans without changes 3, longest 1.7 s"));
    m.run(60s);
    CHECK(m.last("perf").ends_with("; no stutters"));
}

TEST("log: a stutter says when, how long and why") {
    Made m;
    m.run(2s);
    m.stop(67ms, &m.metrics.demod.troubles, Trouble::kSlow, 60ms), m.run(1s);
    CHECK(has(m.last("problem"), "problem: stood 67 ms from +2.000: demod 62 ms, waited for a core"));
    m.stop(67ms, &m.metrics.decode.troubles, Trouble::kSlow, 2ms), m.run(1s);
    CHECK(has(m.last("problem"), ": decode 62 ms, worked"));
    m.stop(80ms, &m.metrics.usb.troubles, Trouble::kLate), m.run(1s);
    CHECK(has(m.last("problem"), ": usb late by 75 ms"));
    m.stop(80ms, &m.metrics.usb.troubles, Trouble::kLost), m.run(1s);
    CHECK(has(m.last("problem"), ": usb lost 75 ms"));
    m.stop(80ms, &m.metrics.decode.blind, Trouble::kBlind, 70ms), m.run(1s);
    CHECK(has(m.last("problem"), ": reception 75 ms, no carrier"));
    m.stop(80ms, &m.metrics.decode.blind, Trouble::kBlind), m.run(1s);
    CHECK(has(m.last("problem"), ": reception 75 ms, no sync"));
    CHECK(m.count("problem: ") == 6);
    m.run(3s);
    CHECK(has(m.last("perf"), "stutters 6: usb 2, demod 1, decode 1, reception 2, longest 80 ms"));
    CHECK(has(m.last("reception"), "fades 2, longest 80 ms"));
}

TEST("log: a stop that the user has caused is not a stutter") {
    Made m;
    m.run(2s);
    m.journal.moved(m.now + 1ms, "the channel changed");
    m.stop(190ms, nullptr, Trouble::kSlow), m.run(1s);
    CHECK(m.count("problem: ") == 0 && m.journal.waited(m.now, {}).empty() == false);
    // The window has been resized: the log says so, the user is not told that the screen does not keep up
    m.seen.view_changed = m.now;
    m.delay.taken({m.now}, m.now), m.now += 90ms, m.drawn = m.now, m.delay.shown(m.now);
    m.run(1s);
    CHECK(has(m.last("problem"), ": screen 90 ms, the window has just changed"));
    const vrx_smoothness s = m.journal.smoothness(m.now);
    CHECK(s.recent[VRX_CAUSE_SCREEN] + s.recent[VRX_CAUSE_UNKNOWN] + s.stutters[VRX_CAUSE_SCREEN] == 0 && s.last_s < 0);
}

TEST("log: a window that was on another workspace is not a stutter") {
    for (const bool hidden : {true, false}) {
        Made m;
        m.run(2s);
        const Time from = m.now;
        m.run(100ms, false);  // the lines are ready, nobody asks for a frame, and only that tells the app that it is not seen
        if (hidden) m.seen.view_changed = m.now;
        m.run(2900ms, false);
        m.delay.taken({m.now}, from), m.drawn = m.now, m.delay.shown(m.now);
        m.run(1s);
        CHECK(has(m.last("problem"), ": screen 3") && has(m.last("problem"), ", the window has just changed") == hidden);
        CHECK(m.journal.smoothness(m.now).stutters[VRX_CAUSE_SCREEN] == (hidden ? 0u : 1u));
    }
}

TEST("log: the signal is gone for a long time: that is not a stutter, it is counted apart") {
    Made m;
    m.run(2s);
    m.stop(3s, &m.metrics.decode.blind, Trouble::kBlind), m.run(8s);
    CHECK(m.count("problem: ") == 0 && has(m.last("reception"), "signal lost 1 time"));
    CHECK(m.journal.smoothness(m.now).breaks == 1 && m.journal.smoothness(m.now).stutters[VRX_CAUSE_RECEPTION] == 0);
}

TEST("log: a signal lost before auto search is counted, what the switching itself does is not") {
    Made m;
    const auto breaks = [&] { return m.journal.smoothness(m.now).breaks; };
    const auto scan = [&](Clock::duration time) {
        m.seen.viewing = m.seen.signal = false, m.journal.moved(m.now, "the scan began"), m.run(time, false);
        m.seen.viewing = true, m.journal.moved(m.now, "the scan"), m.run(50ms, false);
        m.seen.signal = true;
    };
    m.run(10s);
    scan(1s), m.run(5s);  // the usual one: there was a picture before it
    CHECK(breaks() == 0);
    m.seen.signal = false, m.run(2s, false), scan(20s), m.run(5s);  // longer than traces are kept
    CHECK(breaks() == 1 && m.count("problem: ") == 0);
    m.seen.signal = false, m.run(2s, false), scan(1s), m.run(5s);
    CHECK(breaks() == 2);
    // Nobody transmits on the channel the user has chosen, and then they come back
    m.journal.moved(m.now, "the channel changed"), m.run(300ms, false), m.seen.signal = false, m.run(5s, false);
    m.journal.moved(m.now, "the channel changed"), m.run(100ms, false), m.seen.signal = true, m.run(5s);
    CHECK(breaks() == 2);
    // It is USB that is silent
    const Time from = m.now;
    m.seen.signal = false, m.now += 300ms, m.add(m.journal.look(m.now, m.seen));
    scan(1s), m.metrics.usb.troubles.add({Trouble::kLate, from, m.now - from}), m.run(5s);
    CHECK(breaks() == 2);
    m.close();
    CHECK(has(m.last("reception"), "signal lost"));
}

TEST("log: an hour takes little room, also when the picture stutters all the time") {
    Made quiet, m;
    size_t bytes = 0, quiet_bytes = 0;
    for (int k = 0; k < 60; k++) {
        quiet.metrics.demod.weak.add(ns(12s)), quiet.metrics.demod.weak_turns.add(3), quiet.metrics.demod.specks.add(1000);
        quiet.metrics.demod.probed.add(1000), quiet.metrics.decode.probed.add(1000);
        for (Count &part : quiet.metrics.parts) part.add(123);
        quiet.run(60s);
    }
    for (const std::string &one : quiet.all) quiet_bytes += one.size() + 26;  // the date and the time, the end of the line
    std::printf("  a quiet hour: %zu lines, %.0f KB\n", quiet.all.size(), static_cast<double>(quiet_bytes) / 1e3);
    CHECK(quiet.count("problem: ") == 0 && quiet_bytes < 35'000);
    m.run(1s);
    for (int k = 0; k < 3600 * 2; k++) m.stop(67ms, &m.metrics.decode.troubles, Trouble::kSlow, 10ms), m.run(450ms);
    for (const std::string &one : m.all) bytes += one.size() + 26;
    std::printf("  an hour: %zu lines, %.0f KB\n", m.all.size(), static_cast<double>(bytes) / 1e3);
    CHECK(m.count("problem: ") >= 300 && m.count("problem: ") <= 6 * 62 && bytes < 150'000);
    CHECK(m.journal.smoothness(m.now).stutters[VRX_CAUSE_PROCESSOR] == 7200);  // all of them are counted
    // The same, and losses of both kinds come and go as often as LossWatch lets them: 3 bad seconds, 5 good ones
    Made worst;
    worst.run(1s);
    for (int k = 0; k < 3600 * 2; k++) {
        worst.seen.cpu_losing = worst.seen.usb_losing = k % 16 < 10 ? 0.05f : 0;
        worst.stop(67ms, &worst.metrics.decode.troubles, Trouble::kSlow, 10ms), worst.run(450ms);
    }
    bytes = 0;
    for (const std::string &one : worst.all) bytes += one.size() + 26;
    std::printf("  the worst hour: %zu lines, %.0f KB\n", worst.all.size(), static_cast<double>(bytes) / 1e3);
    CHECK(bytes < 250'000);
}

TEST("log: persistent losses begin and end, with the load at that time") {
    Made m;
    m.run(5s);
    m.demod = 0.97, m.run(12s);
    m.seen.cpu_losing = 0.051f, m.run(12s);
    CHECK(m.count("problem: ") == 1 && has(m.last("problem"), "problem: processor losses 5.1 %, load demod 97 %, decode 20 %"));
    m.seen.cpu_losing = 0, m.demod = 0.3, m.run(1s);
    CHECK(m.count("problem: ") == 2 && has(m.last("problem"), "problem: processor losses are over, 12 s, load demod 97 %"));
    m.seen.usb_losing = 0.02f, m.run(1s);
    CHECK(has(m.last("problem"), "problem: usb losses 2.0 %"));
    // Stutters have used up their lines. Losses are told anyway, and from when they are
    for (int k = 0; k < 8; k++) m.stop(80ms, &m.metrics.demod.troubles, Trouble::kSlow), m.run(500ms);
    CHECK(m.count("problem: stood") == 6);
    m.seen.cpu_losing = 0.03f, m.run(1s);
    CHECK(has(m.last("problem"), "problem: processor losses 3.0 %"));
    m.run(29s), m.seen.cpu_losing = 0, m.run(1s);
    CHECK(has(m.last("problem"), "problem: processor losses are over, 30 s"));
}

TEST("log: how long the picture took to come back") {
    Made m;
    CHECK(m.journal.waited(m.now, m.now - 3200ms) == ", after 3.2 s without it");
    m.journal.moved(m.now, "the channel changed");
    CHECK(m.journal.waited(m.now + 190ms, {}) == ", 0.19 s after the channel changed");
    CHECK(m.journal.waited(m.now + 190ms, m.now - 1s) == ", 0.19 s after the channel changed");  // lost before the switching
    CHECK(m.journal.waited(m.now + 60s, {}).empty());  // there was no transmitter until now
}

// ---------------------------------------------------------------------------------------------------- for the user

TEST("user: how smooth it was, all the time and in the last minute, and how much the processor has to spare") {
    Made m;
    vrx_smoothness s = m.journal.smoothness(m.now);
    CHECK(s.size == sizeof s && s.spare == VRX_SPARE_UNKNOWN && s.last_s < 0 && s.watched_s == 0);
    m.run(10s);
    m.stop(67ms, &m.metrics.decode.troubles, Trouble::kSlow), m.run(1s);
    m.stop(67ms, &m.metrics.demod.troubles, Trouble::kSlow), m.run(1s);
    m.stop(67ms, &m.metrics.usb.troubles, Trouble::kLate), m.run(20s);
    s = m.journal.smoothness(m.now);
    CHECK(s.stutters[VRX_CAUSE_PROCESSOR] == 2 && s.stutters[VRX_CAUSE_USB] == 1 && s.recent[VRX_CAUSE_PROCESSOR] == 2 && s.recent[VRX_CAUSE_USB] == 1);
    CHECK(std::abs(s.watched_s - 32) < 1 && std::abs(s.last_s - 20) < 0.5f && s.spare == VRX_SPARE_PLENTY);
    m.run(45s);
    s = m.journal.smoothness(m.now);
    CHECK(s.stutters[VRX_CAUSE_PROCESSOR] == 2 && s.recent[VRX_CAUSE_PROCESSOR] + s.recent[VRX_CAUSE_USB] == 0);
    const Journal::Lines top = m.journal.report(m.now);
    CHECK(has(top.back(), "stutters: 3 in 1.3 min of viewing: usb 1, demod 1, decode 1, the last one 65 s ago"));
    m.demod = 0.7, m.run(15s);
    CHECK(m.journal.smoothness(m.now).spare == VRX_SPARE_LITTLE);
    m.demod = 0.95, m.run(15s);
    CHECK(m.journal.smoothness(m.now).spare == VRX_SPARE_NONE);
    m.demod = 0.3, m.seen.relieved = true, m.run(15s);  // it keeps up only because a filter rests
    CHECK(m.journal.smoothness(m.now).spare == VRX_SPARE_LITTLE);
}

// ---------------------------------------------------------------------------------------------------- the device

TEST("device: cores by their frequency, and that they are held back") {
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "vrx-cores";
    if (std::thread::hardware_concurrency() < 4) return;  // as many are asked about as there are
    const auto core = [&](int k, int most, int limit) {
        const fs::path one = folder / ("cpu" + std::to_string(k)) / "cpufreq";
        fs::create_directories(one);
        std::ofstream(one / "cpuinfo_max_freq") << most << "\n";
        if (limit) std::ofstream(one / "scaling_max_freq") << limit << "\n";
    };
#ifndef __APPLE__
    const std::string path = folder.string();
    CHECK(platform::cores(path).empty());
    core(0, 1803000, 1803000), core(1, 1803000, 1803000), core(2, 2850000, 2850000);  // the fourth one is turned off
    CHECK(platform::cores(path) == "cores 2 x 1.80 + 1 x 2.85 GHz");
    core(2, 2850000, 2400000), core(1, 1803000, 0);
    CHECK(platform::cores(path) == "cores 2 x 1.80 + 1 x 2.85 GHz, held at 1.80 + 2.40 GHz");
#endif
    std::printf("  here: %s\n", platform::device().c_str());
    std::error_code error;
    fs::remove_all(folder, error);
}

// ---------------------------------------------------------------------------------------------------- the real pipeline

#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)  // these need the usual speed
namespace {

enum class Fault { None, DemodWorks, DemodWaits, DecodeWorks, DecodeWaits, UsbPauses, UsbLoses, Screen, Fades, Overload };

void hold(Clock::duration time, bool works) {
    if (!works) return platform::sleep_until(Clock::now() + time);  // here and below: an ordinary sleep is too long on Windows and macOS
    for (const Time end = Clock::now() + time; Clock::now() < end;) {}
}

// Live, at the pace of an adapter and with a screen of 60 Hz. Every 400 ms one stage stops for 80 ms
struct Live {
    std::map<std::string, int> causes;  // by the log
    std::vector<std::string> lines;
    int injected = 0;
    vrx_smoothness smooth{};

    Live(Fault fault, Clock::duration time, bool whole_fields = false) {
        constexpr auto kHolds = 80ms, kEvery = 400ms;
        std::atomic<bool> stop{false}, due{false};
        const auto now_if_due = [&](Fault works, Fault waits) {
            if ((fault == works || fault == waits) && due.exchange(false)) hold(kHolds, fault == works);
        };
        VideoFeed feed;
        DelayMeter delay;
        Pipeline pipeline(feed, [&] {
            now_if_due(Fault::DecodeWorks, Fault::DecodeWaits);
            if (fault == Fault::Overload) hold(2500us, true);  // called once in 2 ms of the signal
        }, {.gain = [&](float) { now_if_due(Fault::DemodWorks, Fault::DemodWaits); }});
        pipeline.set_picture({.antenna = VRX_ANTENNA_COMBINED, .smooth_lines = 1, .whole_fields = whole_fields});
        Journal journal(pipeline.metrics(), delay, time_of);
        vrx_sim air{};
        air.pal = 1, air.snr_db = 30;
        SimSource source(air);
        uint32_t skipped = 0;
        Time loses{};
        std::vector<uint64_t> quiet(kBankSamples);
        source.start([&](const uint64_t *words, size_t count, BankInfo info) {
            if (fault == Fault::UsbPauses && due.exchange(false)) hold(kHolds, false);
            if (fault == Fault::UsbLoses && due.exchange(false)) loses = Clock::now() + kHolds;
            if (Clock::now() < loses) return void(skipped += 1 + info.lost);
            info.lost += std::exchange(skipped, 0);
            if (fault == Fault::DemodWorks || fault == Fault::DemodWaits) {  // too quiet: the gain has to be changed, and that is where demod lets us in
                for (size_t k = 0; k < count; k++) {
                    const auto part = [&](int shift) { return static_cast<float>(static_cast<int32_t>(static_cast<uint32_t>(words[k] >> shift) << 20) >> 23); };
                    quiet[k] = pack_word(part(0), part(12), part(24), part(36));
                }
                words = quiet.data(), info.gain_db = 30;
            }
            pipeline.push(words, count, info);
        }, [] {});
        std::thread screen([&] {
            platform::name_thread("test-screen", platform::Priority::High);
            uint64_t seen = 0;
            vrx_rows rows{.size = sizeof rows};
            std::vector<uint8_t> pixels;
            std::vector<Time> captured;
            for (Time next = Clock::now(); !stop; next += 16667us) {
                platform::sleep_until(next);
                if (fault == Fault::Screen && due.exchange(false)) hold(kHolds, false);
                vrx_rows_result result = feed.read(seen, pixels.data(), rows.width * 4, rows, &captured);
                if (result == VRX_ROWS_RESIZED) pixels.resize(size_t{rows.width} * rows.height * 4), result = feed.read(seen, pixels.data(), rows.width * 4, rows, &captured);
                if (result == VRX_ROWS_NEW) delay.taken(captured, pipeline.metrics().taken()), delay.shown(Clock::now());
            }
        });
        const Time start = Clock::now();
        journal.opened({pipeline.demod_lost(), pipeline.decode_lost()}), journal.moved(start, "the source opened");
        Time next = start + 1s, muted{};
        for (Time now = start; now < start + time; now = Clock::now()) {
            // The last 200 ms are for the picture to recover
            if (now >= next && now < start + time - 200ms) {
                next = now + kEvery, due = true, injected++;
                if (fault == Fault::Fades) air.muted = 1, source.set(air), muted = now + kHolds;
            }
            if (muted != Time{} && now >= muted) air.muted = 0, source.set(air), muted = {};
            const PipelineStats p = pipeline.stats();
            note(journal.look(now, {.viewing = true, .signal = p.signal, .sample_rate = p.sample_rate, .centre_hz = p.centre_hz, .snr_db = p.snr_db, .gain_db = p.gain_db,
                                    .demod_lost = pipeline.demod_lost(), .decode_lost = pipeline.decode_lost()}));
            platform::sleep_until(Clock::now() + 10ms);
        }
        stop = true;
        source.stop(), screen.join();
        smooth = journal.smoothness(Clock::now());
        note(journal.closed(Clock::now(), {pipeline.demod_lost(), pipeline.decode_lost()}));
    }
    void note(const Journal::Lines &more) {
        for (const std::string &one : more) {
            lines.push_back(one);
            const size_t at = one.find(" from ");
            if (!one.starts_with("problem: stood") || at == std::string::npos) continue;
            const size_t from = one.find(": ", at) + 2;
            causes[one.substr(from, one.find_first_of(" ", from) - from)]++;
        }
    }
    // The stage we have stopped is named for most of the stops, and no other one as often. One may be lost to a busy computer
    bool blames(const std::string &cause, const std::string &detail = "") {
        int others = 0, details = 0;
        for (const auto &[name, n] : causes) others += name != cause ? n : 0;
        for (const std::string &one : lines) details += one.starts_with("problem: stood") && one.find(detail) != std::string::npos;
        const int right = causes[cause];
        const bool good = right >= injected - 2 && right > 2 * others && 2 * details >= right;
        std::printf("  %d stops: %s %d, others %d\n", injected, cause.c_str(), right, others);
        if (!good)
            for (const std::string &one : lines) std::printf("    %s\n", one.c_str());
        return good;
    }
};
constexpr auto kLong = 3300ms;  // six stops: the log gets no more in a minute

// Two at once: each of them takes half a core and mostly waits
template <class A, class B>
bool both(A &&a, B &&b) {
    bool other = false;
    std::thread thread([&] { other = b(); });
    const bool one = a();
    thread.join();
    return one && other;
}

}  // namespace

TEST("live: demod stops, working or waiting for a core") {
    CHECK(both([] { return Live(Fault::DemodWorks, kLong).blames("demod", ", worked"); }, [] { return Live(Fault::DemodWaits, kLong).blames("demod", ", waited for a core"); }));
}
TEST("live: decode stops, working or waiting for a core") {
    CHECK(both([] { return Live(Fault::DecodeWorks, kLong).blames("decode", ", worked"); }, [] { return Live(Fault::DecodeWaits, kLong).blames("decode", ", waited for a core"); }));
}
TEST("live: the adapter is silent or loses banks") {
    CHECK(both([] { return Live(Fault::UsbPauses, kLong).blames("usb", "late by"); }, [] { return Live(Fault::UsbLoses, kLong).blames("usb", "lost"); }));
}
TEST("live: the screen does not draw, the transmitter fades") {
    CHECK(both([] { return Live(Fault::Screen, kLong).blames("screen"); }, [] { return Live(Fault::Fades, kLong).blames("reception", "no carrier"); }));
}
TEST("live: the cause is the same with whole fields") { CHECK(Live(Fault::DecodeWaits, kLong, true).blames("decode")); }

TEST("live: nothing is wrong, and the log says the same") {
    const Live live(Fault::None, 5s);
    int stutters = 0;
    for (const uint32_t n : live.smooth.stutters) stutters += static_cast<int>(n);
    for (const std::string &one : live.lines) std::printf("  %s\n", one.c_str());
    CHECK(stutters <= 1);  // a busy computer
    CHECK(live.smooth.watched_s > 3 && live.smooth.spare != VRX_SPARE_UNKNOWN);
    for (const char *start : {"perf: ", "reception: ", "filters: "}) {
        bool found = false;
        for (const std::string &one : live.lines) found |= one.starts_with(start);
        CHECK(found);
    }
}

TEST("live: a processor that does not keep up all the time shows in the load") {
    const Live live(Fault::Overload, 4s);
    const auto perf = std::find_if(live.lines.begin(), live.lines.end(), [](const std::string &one) { return one.starts_with("perf: "); });
    CHECK(perf != live.lines.end());
    if (perf == live.lines.end()) return;
    std::printf("  %s\n", perf->c_str());
    double demod = 0, decode = 0;
    CHECK(std::sscanf(perf->c_str() + perf->find("; load"), "; load demod %lf %%, decode %lf", &demod, &decode) == 2 && decode > 90);
    CHECK(perf->find("lost nothing") == std::string::npos);
    CHECK(live.smooth.spare == VRX_SPARE_NONE);
}
#endif

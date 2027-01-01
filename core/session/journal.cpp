// SPDX-License-Identifier: GPL-2.0-only
#include "session/journal.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <utility>

#include "pipeline/signal_watch.h"

namespace vrx {
namespace {

using Ms = std::chrono::milliseconds;

__attribute__((format(printf, 1, 2))) std::string printed(const char *format, ...) {
    char text[200];
    va_list all;
    va_start(all, format);
    std::vsnprintf(text, sizeof text, format, all);
    va_end(all);
    return text;
}

double in_s(Clock::duration d) { return std::chrono::duration<double>(d).count(); }
double percent(uint64_t part, uint64_t whole) { return whole ? 100 * static_cast<double>(part) / static_cast<double>(whole) : 0; }
Clock::duration of_ns(uint64_t n) { return std::chrono::duration_cast<Clock::duration>(std::chrono::nanoseconds(n)); }

constexpr const char *kNames[kCauses] = {"usb", "demod", "decode", "reception", "screen", "unknown"};
const char *name(Cause c) { return kNames[static_cast<size_t>(c)]; }

vrx_cause for_user(Cause c) {
    switch (c) {
    case Cause::Usb: return VRX_CAUSE_USB;
    case Cause::Demod:
    case Cause::Decode: return VRX_CAUSE_PROCESSOR;
    case Cause::Reception: return VRX_CAUSE_RECEPTION;
    case Cause::Screen: return VRX_CAUSE_SCREEN;
    default: return VRX_CAUSE_UNKNOWN;
    }
}

// "demod 45 ms, waited for a core"
std::string told(const Verdict &v) {
    const double took = milliseconds(v.took);
    const char *const core = v.part < Clock::duration::zero() ? "" : 2 * v.part > v.took ? ", waited for a core" : ", worked";
    switch (v.cause) {
    case Cause::Usb: return printed(v.how == Evidence::Lost ? "usb lost %.0f ms" : "usb late by %.0f ms", took);
    case Cause::Demod:
    case Cause::Decode: return printed("%s %s%.0f ms%s", name(v.cause), v.how == Evidence::Dropped ? "dropped " : "", took, core);
    case Cause::Reception: return printed("reception %.0f ms, %s", took, 4 * v.part > v.took ? "no carrier" : "no sync");
    case Cause::Screen: return printed("screen %.0f ms", took);
    default: return "unknown";
    }
}

// 5 %, half, 95 %
std::array<double, 3> levels(std::vector<float> all) {
    std::array<double, 3> out{};
    if (all.empty()) return out;
    std::sort(all.begin(), all.end());
    for (size_t k = 0; k < 3; k++) out[k] = static_cast<double>(all[static_cast<size_t>(std::array{0.05, 0.5, 0.95}[k] * static_cast<double>(all.size() - 1))]);
    return out;
}

}  // namespace

Journal::Totals Journal::Totals::operator-(const Totals &b) const {
    Totals d{.banks = banks - b.banks, .usb_lost = usb_lost - b.usb_lost, .demod_lost = demod_lost - b.demod_lost, .decode_lost = decode_lost - b.decode_lost,
             .demod_busy = demod_busy - b.demod_busy, .demod_signal = demod_signal - b.demod_signal, .decode_busy = decode_busy - b.decode_busy, .decode_signal = decode_signal - b.decode_signal,
             .weak = weak - b.weak, .weak_turns = weak_turns - b.weak_turns, .specks = specks - b.specks, .fields = fields - b.fields, .lines = lines - b.lines, .broken = broken - b.broken,
             .demod_probed = demod_probed - b.demod_probed, .decode_probed = decode_probed - b.decode_probed, .stood = stood - b.stood};
    for (size_t k = 0; k < parts.size(); k++) d.parts[k] = parts[k] - b.parts[k];
    return d;
}

Journal::Totals Journal::totals(const Dropped &dropped) const {
    const Metrics::Usb &usb = metrics_.usb;
    const Metrics::Demod &demod = metrics_.demod;
    const Metrics::Decode &decode = metrics_.decode;
    Totals t{.banks = usb.banks.get(), .usb_lost = usb.lost.get(), .demod_lost = dropped.demod, .decode_lost = dropped.decode,
             .demod_busy = demod.busy.get(), .demod_signal = demod.signal.get(), .decode_busy = decode.busy.get(), .decode_signal = decode.signal.get(),
             .weak = demod.weak.get(), .weak_turns = demod.weak_turns.get(), .specks = demod.specks.get(), .fields = decode.fields.get(), .lines = decode.lines.get(), .broken = decode.broken.get(),
             .demod_probed = demod.probed.get(), .decode_probed = decode.probed.get(), .stood = metrics_.demod_thread.stood() + metrics_.decode_thread.stood()};
    for (size_t k = 0; k < t.parts.size(); k++) t.parts[k] = metrics_.parts[k].get();
    return t;
}

uint32_t Journal::Stutters::all() const {
    uint32_t sum = 0;
    for (const uint32_t n : by) sum += n;
    return sum;
}
std::string Journal::Stutters::text() const {
    std::string text;
    for (size_t c = 0; c < kCauses; c++)
        if (by[c]) text += (text.empty() ? "" : ", ") + printed("%s %u", kNames[c], by[c]);
    return text;
}

// ----------------------------------------------------------------------------------------------------

void Journal::opened(const Dropped &dropped) {
    restarts_ = 0;
    relieved_ = false;
    interval_ = {};
    // What came after closed() is not about this source: the queues had not been empty yet
    take_traces();
    stops_.clear(), evidence_.clear(), moves_.clear();
    now_ = totals(dropped);
    from_ = now_, part_ = {};
    delay_.start_over();
}

void Journal::moved(Time now, const char *what) {
    moves_.push_back({now, what, std::exchange(lost_, false)});
    if (moves_.size() > 16) moves_.pop_front();
}

std::string Journal::waited(Time on, Time lost) const {
    constexpr std::chrono::seconds kTogether{10};  // later it is not the switching that took so long: nobody was transmitting
    const auto move = std::find_if(moves_.rbegin(), moves_.rend(), [](const Move &m) { return m.what != nullptr; });
    if (move != moves_.rend() && move->time > lost) {
        const Clock::duration took = on - move->time;
        return took >= Clock::duration::zero() && took < kTogether ? printed(", %.2f s after %s", in_s(took), move->what) : "";
    }
    return lost != Time{} && on > lost ? printed(", after %.1f s without it", in_s(on - lost)) : "";
}

// How the picture stood since the last time, the traces of what went wrong and the longest steps
void Journal::take_traces() {
    part_.demod_longest = std::max(part_.demod_longest, of_ns(metrics_.demod.longest.take()));
    part_.decode_longest = std::max(part_.decode_longest, of_ns(metrics_.decode.longest.take()));
    // The stops first: what has caused them is then in the lists already
    for (const DelayMeter::Stop &stop : delay_.stops()) stops_.push_back(stop);
    const auto take = [&](const Troubles &from, uint64_t &read, Cause cause) {
        from.read(read, [&](const Trouble &t) {
            static constexpr Evidence::How kHow[] = {Evidence::Late, Evidence::Lost, Evidence::Slow, Evidence::Slow, Evidence::Blind};
            evidence_.push_back({cause, kHow[t.kind], t.from, t.took, t.part});
            if (t.kind == Trouble::kBlind) part_.blind++, part_.blind_longest = std::max(part_.blind_longest, t.took);
        });
    };
    take(metrics_.usb.troubles, usb_seen_, Cause::Usb), take(metrics_.demod.troubles, demod_seen_, Cause::Demod);
    take(metrics_.decode.troubles, decode_seen_, Cause::Decode), take(metrics_.decode.blind, blind_seen_, Cause::Reception);
}

void Journal::collect(Time now, const Seen &seen) {
    const Totals was = std::exchange(now_, totals({seen.demod_lost, seen.decode_lost}));
    const Time before = std::exchange(looked_, now);
    const Clock::duration passed = std::exchange(viewing_, seen.viewing) && seen.viewing ? now - before : Clock::duration::zero();
    // Gone by itself: banks still come, and nothing was switched just before
    constexpr std::chrono::seconds kSwitched{1};
    const bool had = std::exchange(signal_, seen.signal);
    if (seen.signal) lost_ = false;
    else if (had && seen.viewing && now_.banks > was.banks && (moves_.empty() || now - moves_.back().time > kSwitched)) lost_ = true;
    relieved_ = seen.relieved, cpu_short_ = seen.cpu_losing > 0, view_changed_ = seen.view_changed;
    if (passed > Clock::duration::zero()) {
        interval_.add(passed);
        if (seen.signal) part_.signal += passed, watched_ += passed;
        (seen.signal ? part_.snr : part_.snr_without).push_back(seen.snr_db);
        if (seen.gain_db >= 0) {
            part_.gain_low = part_.gain_high < 0 ? seen.gain_db : std::min(part_.gain_low, seen.gain_db);
            part_.gain_high = std::max(part_.gain_high, seen.gain_db);
        }
    }
    part_.restarts += seen.restarts - std::min(seen.restarts, restarts_), restarts_ = seen.restarts;

    take_traces();
    // What the queues dropped has no time of its own, only between which two looks it happened
    if (before != Time{} && now > before && seen.sample_rate > 0) {
        const Totals d = now_ - was;
        const uint64_t busy = d.demod_busy + d.decode_busy;
        const double without_core = busy ? std::clamp(static_cast<double>(d.stood) / static_cast<double>(busy), 0.0, 1.0) : 0;
        for (const auto &[cause, lost] : {std::pair(Cause::Demod, d.demod_lost), std::pair(Cause::Decode, d.decode_lost)}) {
            const Clock::duration took = std::min(now - before, seconds(static_cast<double>(lost * kBankSamples) / seen.sample_rate));
            if (lost) evidence_.push_back({cause, Evidence::Dropped, before, took, seconds(without_core * in_s(took))});
        }
    }
    while (!evidence_.empty() && (evidence_.size() > 2000 || evidence_.front().from + evidence_.front().took < now - std::chrono::seconds(5))) evidence_.pop_front();

    if (lately_.empty() || now - lately_.back().time >= std::chrono::seconds(1)) lately_.push_back({now, now_, watched_});
    while (lately_.size() > 11) lately_.pop_front();
}

Journal::Lines Journal::look(Time now, const Seen &seen) {
    Lines lines;
    collect(now, seen);
    judge_stops(now, lines);
    losing("usb", seen.usb_losing, usb_losing_, lines);
    losing("processor", seen.cpu_losing, cpu_losing_, lines);
    if (seen.sample_rate != rate_ || seen.centre_hz != centre_hz_) {
        if (rate_ > 0) interval_.change();
        if (!interval_.due()) rate_ = seen.sample_rate, centre_hz_ = seen.centre_hz;  // the line is about what comes now
    }
    if (interval_.due()) {
        for (const std::string &one : numbers()) lines.push_back(one);
        next();
        rate_ = seen.sample_rate, centre_hz_ = seen.centre_hz;
    }
    return lines;
}

Journal::Lines Journal::closed(Time now, const Dropped &dropped) {
    Lines lines;
    now_ = totals(dropped), take_traces();  // since the last look
    judge_stops(now + std::chrono::seconds(1), lines);  // nothing more will come to explain them
    if (interval_.time() >= std::chrono::seconds(1))
        for (const std::string &one : numbers()) lines.push_back(one);
    next();
    viewing_ = false, rate_ = centre_hz_ = 0;
    usb_losing_ = cpu_losing_ = {};
    signal_ = lost_ = false;
    lately_.clear(), evidence_.clear();
    return lines;
}

void Journal::next() {
    interval_.next();
    from_ = now_, part_ = {};
    delay_.start_over();
}

// ----------------------------------------------------------------------------------------------------

void Journal::judge_stops(Time now, Lines &lines) {
    constexpr Ms kSettle{50};  // a thread writes down a slow step right after it, and the picture may be on the screen earlier
    for (; !stops_.empty() && now - stops_.front().to >= kSettle; stops_.pop_front()) judge_one(stops_.front(), lines);
}

void Journal::judge_one(const DelayMeter::Stop &stop, Lines &lines) {
    constexpr Ms kMoves{300}, kResized{1000}, kLate{300};
    constexpr std::chrono::seconds kNobodyLooks{5};
    const auto broke = [&] { all_.breaks++, part_.stutters.breaks++; };  // not a stutter: the app has said that there is no signal
    bool switched = false, lost = false;
    for (const Move &m : moves_)
        if (stop.to > m.time && stop.from < m.time + kMoves) switched = true, lost |= m.lost;
    if (lost) broke();
    if (switched) return;
    const Verdict v = judge(stop, std::vector<Evidence>(evidence_.begin(), evidence_.end()));
    if (v.cause == Cause::Reception && v.took > SignalWatch::kHold) return broke();
    const Clock::duration stood = stop.to - stop.from;
    if (v.cause == Cause::Screen && stood > kNobodyLooks) return;  // the window is hidden, and the system does not ask for frames
    const bool resized = v.cause == Cause::Screen && view_changed_ != Time{} && stop.from < view_changed_ + kResized && view_changed_ < stop.to + kLate;
    if (!resized) {
        const auto count = [&](Stutters &s) { s.by[static_cast<size_t>(v.cause)]++, s.longest = std::max(s.longest, stood); };
        count(all_), count(part_.stutters);
        recent_.emplace_back(stop.to, v.cause), last_ = stop.to;
        while (stop.to - recent_.front().first > kRecent) recent_.pop_front();
    }
    if (!may_tell(stop.to)) return;
    std::string text = "problem: stood " + printed("%.0f ms", milliseconds(stood)) + " from " + clock_(stop.from) + ": " + told(v);
    if (v.also != Cause::Unknown) text += printed("; also %s %.0f ms", name(v.also), milliseconds(v.also_took));
    lines.push_back(text + (resized ? ", the window has just changed" : ""));
}

bool Journal::may_tell(Time now) {
    while (!told_.empty() && now - told_.front() >= kRecent) told_.pop_front();
    if (told_.size() >= kMostLines) return false;
    told_.push_back(now);
    return true;
}

// Persistent losses. Even many of them may leave the picture moving, only with holes. LossWatch does not let them come and go
// often, so they have no limit: stutters must not push them out of the log
void Journal::losing(const char *where, float share, Moment &from, Lines &lines) {
    const bool was = from.time != Time{};
    if (share > 0 && !was) {
        from = {looked_, now_, {}};
        lines.push_back(printed("problem: %s losses %.1f %%, load ", where, 100 * static_cast<double>(share)) + load(lately()));
    } else if (was && !(share > 0)) {
        const Totals d = now_ - from.totals;
        lines.push_back(printed("problem: %s losses are over, %.0f s, load ", where, in_s(looked_ - from.time)) + load(d));
        from = {};
    }
}

// "demod 31 %, decode 22 %, waited for a core 2 %"
std::string Journal::load(const Totals &d) const {
    std::string text = printed("demod %.0f %%, decode %.0f %%", percent(d.demod_busy, d.demod_signal), percent(d.decode_busy, d.decode_signal));
    if (const double stood = percent(static_cast<uint64_t>(std::max<int64_t>(0, d.stood)), d.demod_signal); stood >= 1) text += printed(", waited for a core %.0f %%", stood);
    return text;
}

Journal::Totals Journal::lately(Clock::duration *signal) const {
    if (lately_.empty()) return {};
    if (signal) *signal = watched_ - lately_.front().signal;
    return now_ - lately_.front().totals;
}

// ----------------------------------------------------------------------------------------------------

Journal::Lines Journal::numbers() const {
    const Totals d = now_ - from_;
    const double passed = in_s(interval_.time()), signal = in_s(part_.signal);
    std::string perf = printed("perf: %.0f s at %.0f MS/s, %.0f MHz, signal %.0f s; load ", passed, rate_ / 1e6, centre_hz_ / 1e6, signal) + load(d);
    perf += printed(", longest %.1f and %.1f ms; lost ", milliseconds(part_.demod_longest), milliseconds(part_.decode_longest));
    if (d.usb_lost + d.demod_lost + d.decode_lost == 0) perf += "nothing";
    else perf += printed("usb %.2f, demod %.2f, decode %.2f %%", percent(d.usb_lost, d.banks + d.usb_lost), percent(d.demod_lost, d.banks), percent(d.decode_lost, d.banks));
    if (part_.restarts) perf += printed(", restarts %u", part_.restarts);
    if (signal >= 1) {
        const DelayMeter::Result delay = delay_.whole();
        perf += printed("; %.1f fields/s", static_cast<double>(d.fields) / signal);
        if (delay.draws > 0) {  // otherwise nobody draws
            perf += printed(", %.1f drawn/s, delay %.1f / %.1f ms; ", static_cast<double>(delay.draws) / signal, static_cast<double>(delay.median_ms), static_cast<double>(delay.p99_ms));
            if (const Stutters &s = part_.stutters; s.all() == 0) perf += "no stutters";
            else perf += printed("stutters %u: ", s.all()) + s.text() + printed(", longest %.0f ms", milliseconds(s.longest));
        }
    }
    if (part_.scans) perf += printed("; scans without changes %u, longest %.1f s", part_.scans, in_s(part_.scan_longest));
    if (interval_.mixed()) perf += "; something was switched meanwhile";

    std::string reception = signal > 0 ? "reception: " : "reception: no signal, ";
    const auto [low, middle, high] = levels(signal > 0 ? part_.snr : part_.snr_without);
    reception += printed("SNR %.0f/%.0f/%.0f dB", low, middle, high);
    if (part_.gain_high >= 0) reception += printed(", gain %.0f-%.0f dB", static_cast<double>(part_.gain_low), static_cast<double>(part_.gain_high));
    Lines all{perf};
    if (signal > 0) {
        reception += printed(", broken lines %.1f %%, fades %u", percent(d.broken, d.lines), part_.blind);
        if (part_.blind) reception += printed(", longest %.0f ms", milliseconds(part_.blind_longest));
        if (part_.stutters.breaks) reception += printed(", signal lost %u %s", part_.stutters.breaks, part_.stutters.breaks == 1 ? "time" : "times");
    }
    all.push_back(reception);
    if (signal < 1) return all;

    std::string filters = "filters: ";
    if (d.weak) filters += printed("weak signal at work %.1f s, turned on %u times; ", static_cast<double>(d.weak) / 1e9, static_cast<unsigned>(d.weak_turns));
    filters += printed("specks %.1f a field; cost", d.fields ? static_cast<double>(d.specks) / static_cast<double>(d.fields) : 0);
    static constexpr const char *kPartNames[analog::kParts] = {"channel", "weak signal", "demodulator", "sync", "colour", "noise", "lines", "output"};
    const char *before = " ";
    for (size_t k = 0; k < analog::kParts; k++)
        if (d.parts[k]) filters += before + printed("%s %.1f", kPartNames[k], percent(d.parts[k], k < analog::kSyncPart ? d.demod_probed : d.decode_probed)), before = ", ";
    all.push_back(filters + " %");
    return all;
}

Journal::Lines Journal::report(Time now) const {
    Lines all = interval_.time() >= std::chrono::seconds(1) ? numbers() : Lines{};
    std::string text = all_.all() ? printed("stutters: %u in %.1f min of viewing: ", all_.all(), in_s(watched_) / 60) + all_.text() : printed("stutters: none in %.1f min of viewing", in_s(watched_) / 60);
    if (last_ != Time{}) text += printed(", the last one %.0f s ago", in_s(now - last_));
    if (all_.breaks) text += printed("; signal lost %u %s", all_.breaks, all_.breaks == 1 ? "time" : "times");
    all.push_back(text);
    return all;
}

vrx_smoothness Journal::smoothness(Time now) const {
    constexpr double kNone = 90, kLittle = 60;  // load of the busier stage, %: the two can work at the same time
    vrx_smoothness s{};
    s.size = sizeof s;
    for (size_t c = 0; c < kCauses; c++) s.stutters[for_user(static_cast<Cause>(c))] += all_.by[c];
    for (const auto &[time, cause] : recent_) s.recent[for_user(cause)] += now - time < kRecent;
    s.breaks = all_.breaks;
    s.watched_s = static_cast<float>(in_s(watched_));
    s.last_s = last_ == Time{} ? -1 : static_cast<float>(std::max(0.0, in_s(now - last_)));
    Clock::duration signal{};
    const Totals d = lately(&signal);
    const double load = std::max(percent(d.demod_busy, d.demod_signal), percent(d.decode_busy, d.decode_signal));
    if (signal >= std::chrono::seconds(3)) s.spare = cpu_short_ || load > kNone ? VRX_SPARE_NONE : relieved_ || load > kLittle ? VRX_SPARE_LITTLE : VRX_SPARE_PLENTY;
    return s;
}

}  // namespace vrx

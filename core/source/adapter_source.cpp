// SPDX-License-Identifier: GPL-2.0-only
#include "source/adapter_source.h"

#include <algorithm>
#include <sstream>
#include <utility>

#include "log/log.h"
#include "platform/threads.h"

namespace vrx {

namespace {
bool holds(const std::string &id, const std::string &place) {
    std::istringstream places(id);
    for (std::string one; places >> one;)
        if (one == place) return true;
    return false;
}

// Pauses while scanning change no state, so the log is the only trace of a slow scan. The gains tell whether a strong
// transmitter is behind it: with several of them the stream also stops between the parts of a round. A single short pause is
// usual and not in the log: with auto search there would be a line about it every half a minute.
class ScanPauses {
public:
    ScanPauses(Clock::duration least, Clock::duration slow, Clock::duration sum) : least_(least), slow_(slow), sum_(sum) {}
    ~ScanPauses() { tell(); }
    ScanPauses(const ScanPauses &) = delete;
    ScanPauses &operator=(const ScanPauses &) = delete;

    // silence: how long there have been no banks
    void update(Time now, Clock::duration silence, const RadioSettings &s) {
        if (s.steps.empty()) return tell();
        const bool before = std::exchange(paused_, silence >= least_);
        if (paused_) {
            if (!before && !count_++) since_ = now, plan_ = s.plan, low_ = high_ = s.steps.front().gain_db;
            longest_ = std::max(longest_, silence);
        }
        if (!count_) return;
        rounds_ += std::exchange(plan_, s.plan) != s.plan;
        int parts = 1;
        for (size_t k = 0; k < s.steps.size(); k++) {
            low_ = std::min(low_, s.steps[k].gain_db), high_ = std::max(high_, s.steps[k].gain_db);
            parts += k && s.steps[k].gain_db != s.steps[k - 1].gain_db;
        }
        parts_ = std::max(parts_, parts);
        if (!paused_ && now - since_ >= sum_) tell();
    }

private:
    void tell() {
        if (count_ > 1 || longest_ >= slow_)
            log::add("scan: %d %s, the longest %.2f s, gain %.0f-%.0f dB, parts in a round %d, new rounds %d", count_, count_ > 1 ? "pauses" : "pause",
                     std::chrono::duration<double>(longest_).count(), static_cast<double>(low_), static_cast<double>(high_), parts_, rounds_);
        count_ = parts_ = rounds_ = 0, longest_ = {}, paused_ = false;
    }

    const Clock::duration least_, slow_, sum_;
    bool paused_ = false;
    int count_ = 0, parts_ = 0, rounds_ = 0;  // since the first pause of the line
    uint32_t plan_ = 0;
    float low_ = 0, high_ = 0;
    Clock::duration longest_{};
    Time since_{};
};
}  // namespace

AdapterSource::AdapterSource(std::unique_ptr<Radio> radio, const RadioSettings &settings, Times times)
    : radio_(std::move(radio)), times_(times), settings_(settings) {}

void AdapterSource::start(BankSink sink, std::function<void()> changed) {
    stop();
    changed_ = std::move(changed);
    sink_ = [this, sink = std::move(sink)](const uint64_t *words, size_t count, const BankInfo &info) {
        last_bank_ = Clock::now().time_since_epoch().count();
        sink(words, count, info);
    };
    stop_ = false;
    say(VRX_LINK_OPENING);
    thread_ = std::thread([this] {
        platform::name_thread("vrx-adapter");
        run();
    });
}

void AdapterSource::stop() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

SourceStatus AdapterSource::status() const {
    std::lock_guard lock(mutex_);
    return status_;
}

RadioSettings AdapterSource::settings() const {
    std::lock_guard lock(mutex_);
    return settings_;
}

void AdapterSource::tune(const RadioSettings &settings) {
    {
        std::lock_guard lock(mutex_);
        if (settings == settings_) return;
        settings_ = settings;
        changes_++;
    }
    wake_.notify_all();
}

std::string AdapterSource::id_of(const UsbAdapter &adapter) const {
    const std::string place = adapter.place();
    for (const auto &[usb2, usb3] : twins_)
        if (place == (adapter.usb3 ? usb3 : usb2)) return usb2 + " " + usb3;
    return holds(wanted_, place) ? wanted_ : place;  // the pair may have been known since the last run
}

std::vector<AdapterSource::Listed> AdapterSource::adapters() const {
    std::lock_guard lock(mutex_);
    asked_ = true;
    std::vector<Listed> all;
    for (const UsbAdapter &a : found_) all.push_back({id_of(a), a, a.place() == used_, holds(wanted_, a.place())});
    std::sort(all.begin(), all.end(), [](const Listed &a, const Listed &b) { return a.id < b.id; });  // the order does not depend on USB 2 or 3
    return all;
}

uint32_t AdapterSource::connected() const {
    std::lock_guard lock(mutex_);
    return static_cast<uint32_t>(found_.size());
}

void AdapterSource::choose(const std::string &id) {
    {
        std::lock_guard lock(mutex_);
        if (id == wanted_ && (id.empty() || holds(id, used_))) return;
        wanted_ = id;
        chosen_ = true;
        changes_++;
    }
    wake_.notify_all();
}

std::vector<UsbAdapter> AdapterSource::look() {
    auto now = radio_->list();
    std::lock_guard lock(mutex_);
    found_ = now;
    return now;
}

const UsbAdapter *AdapterSource::pick(const std::vector<UsbAdapter> &found, bool wait) const {
    std::lock_guard lock(mutex_);
    const auto find = [&](auto &&fits) -> const UsbAdapter * {
        const auto one = std::find_if(found.begin(), found.end(), fits);
        return one == found.end() ? nullptr : &*one;
    };
    if (const auto *const ours = find([&](const UsbAdapter &a) { return holds(wanted_, a.place()); })) return ours;
    if (const auto *const same = find([&](const UsbAdapter &a) { return holds(id_of(a), used_); })) return same;
    if (wait && !used_.empty()) return nullptr;  // after a port reset it comes back by itself: do not jump to another one
    const auto *const fast = find([](const UsbAdapter &a) { return a.usb3; });
    return fast ? fast : &found.front();
}

void AdapterSource::met(const UsbAdapter &before, const UsbAdapter &after) {
    std::lock_guard lock(mutex_);
    const std::string usb2 = before.place(), usb3 = after.place();
    std::erase_if(twins_, [&](const auto &t) { return t.first == usb2 || t.second == usb3; });
    twins_.emplace_back(usb2, usb3);
    if (usb3_tries_ > 1) log::add("adapter: from %s to %s, USB 3, try %d", usb2.c_str(), usb3.c_str(), usb3_tries_);
    else log::add("adapter: from %s to %s, USB 3", usb2.c_str(), usb3.c_str());
    if (holds(wanted_, usb2) || holds(wanted_, usb3)) wanted_ = usb2 + " " + usb3;
    if (used_ == usb2) used_ = usb3;
}

void AdapterSource::say(vrx_link link, vrx_error error) {
    {
        std::lock_guard lock(mutex_);
        if (status_.link == link && status_.error == error) return;
        status_.link = link, status_.error = error;
    }
    // How long the user waited for the stream: since it stopped or since there is something to start
    if (link == VRX_LINK_WAITING) start_ = {};
    else if (link != VRX_LINK_RUNNING && start_ == Time{}) start_ = Clock::now();
    static constexpr const char *kLinks[] = {"closed", "opening", "running", "ended", "failed", "waiting", "restarting"};
    static constexpr const char *kErrors[] = {"", ": file", ": format", ": internal", ": no adapter", ": no driver", ": no access", ": busy", ": USB 2", ": does not start"};
    if (link == VRX_LINK_RUNNING && start_ != Time{}) log::add("adapter: running, after %.1f s", std::chrono::duration<double>(Clock::now() - std::exchange(start_, {})).count());
    else log::add("adapter: %s%s", kLinks[link], kErrors[error]);
    if (changed_) changed_();
}

bool AdapterSource::wait(Clock::duration time) {
    std::unique_lock lock(mutex_);
    return !wake_.wait_for(lock, time, [this] { return stop_; });
}

void AdapterSource::run() {
    while (wait({})) {
        try {
            UsbAdapter adapter;
            if (!prepare(adapter)) continue;
            // Failed starts in a row: keep trying, but say that the adapter is the problem
            if (failures_ < kFailures) say(received_ ? VRX_LINK_RESTARTING : VRX_LINK_OPENING);
            if (const vrx_error error = radio_->open(adapter, settings()); error != VRX_ERROR_NONE) {
                radio_->close();
                failures_++;
                if (error != VRX_ERROR_ADAPTER || failures_ >= kFailures) say(VRX_LINK_WAITING, error);
                wait(times_.poll);
                continue;
            }
            receive();
        } catch (const std::exception &e) {  // the adapter was pulled out in the middle of talking to it
            log::add("adapter: %s", e.what());
            failures_++;
            wait(times_.poll);
        }
        radio_->close();
    }
    try {
        radio_->close();
    } catch (const std::exception &e) {
        log::add("adapter: close: %s", e.what());
    }
}

bool AdapterSource::prepare(UsbAdapter &adapter) {
    const auto found = look();
    if (switching_) {  // after USB 2 → 3 it is the one that was not there before
        const auto fresh = std::find_if(found.begin(), found.end(), [&](const UsbAdapter &a) {
            return a.usb3 && std::find(before_.begin(), before_.end(), a.place()) == before_.end();
        });
        const bool same = std::any_of(found.begin(), found.end(), [&](const UsbAdapter &a) { return a.place() == switching_->place(); });
        if (fresh != found.end()) met(*switching_, *fresh);
        else if (!same && Clock::now() < grace_) return wait(times_.look), false;  // wait for exactly this one instead of taking another
        else if (!same) log::line("adapter: has not come back after the switch to USB 3"), log::details(true);
        switching_.reset();
        if (!found.empty()) grace_ = Clock::now() + times_.settle;  // it came back: from now on as if just connected
    }
    const bool early = Clock::now() < grace_;
    if (found.empty()) {
        if (early) return wait(times_.look), false;
        from_scratch();  // really pulled out
        if (std::exchange(seen_, false)) {
            std::lock_guard lock(mutex_);
            status_.moves++;
        }
        say(VRX_LINK_WAITING, VRX_ERROR_NO_ADAPTER);
        return wait(times_.poll), false;
    }
    if (!seen_) {
        seen_ = true;
        grace_ = std::max(grace_, Clock::now() + times_.settle);
        if (status().link == VRX_LINK_WAITING) say(received_ ? VRX_LINK_RESTARTING : VRX_LINK_OPENING);
    }
    const UsbAdapter *const chosen = pick(found, early);
    if (!chosen) return wait(times_.look), false;
    adapter = *chosen;
    {
        std::lock_guard lock(mutex_);
        if (used_ != adapter.place()) {
            log::add("adapter: at %s, USB %d, %zu connected", adapter.place().c_str(), adapter.usb3 ? 3 : 2, found.size());
            from_scratch();
            if (!used_.empty() && !holds(id_of(adapter), used_)) status_.moves++;  // the same socket has a different place on USB 2
        }
        used_ = adapter.place();
    }
    if (const vrx_error error = radio_->check(adapter); error != VRX_ERROR_NONE) {
        if (Clock::now() < grace_) return wait(times_.look), false;
        say(VRX_LINK_WAITING, error);
        return wait(times_.poll), false;
    }
    if (adapter.usb3) return true;
    if (only_usb2_) return say(VRX_LINK_WAITING, VRX_ERROR_USB2), wait(times_.poll), false;  // check() may have named another reason meanwhile
    if (failures_ < kFailures) say(received_ ? VRX_LINK_RESTARTING : VRX_LINK_OPENING);
    before_.clear();
    for (const UsbAdapter &a : found) before_.push_back(a.place());
    const Radio::Usb3 result = radio_->to_usb3(adapter, usb3_tries_++);
    if (result == Radio::Usb3::Over) {  // the number of attempts is finite: on a port without USB 3 the adapter would switch endlessly
        only_usb2_ = true;
        say(VRX_LINK_WAITING, VRX_ERROR_USB2);
    } else if (result == Radio::Usb3::Left) {
        switching_ = adapter;
        grace_ = Clock::now() + times_.back;
        // While the old device is still in the list, do not touch it
        const auto still = [&] {
            const auto now = radio_->list();
            return std::any_of(now.begin(), now.end(), [&](const UsbAdapter &a) { return a.place() == adapter.place(); });
        };
        for (const Time until = Clock::now() + times_.settle; Clock::now() < until && still();)
            if (!wait(times_.look)) break;
    }
    return false;
}

void AdapterSource::from_scratch() {
    usb3_tries_ = failures_ = 0;
    only_usb2_ = false;
}

void AdapterSource::receive() {
    uint32_t applied;
    {
        std::lock_guard lock(mutex_);
        applied = changes_ - 1;  // settings_ may have changed while the adapter was opening
        restarts_before_ = std::max(restarts_before_, status_.restarts);  // the radio counts from zero after every opening
    }
    const Time began = Clock::now();
    last_bank_ = 0;
    radio_->start(sink_);
    bool steady = false;
    Time listed = began;
    Radio::Status known;  // what is already in the log
    ScanPauses pauses(times_.silent, times_.slow, times_.sum);
    for (;;) {
        RadioSettings now;
        bool fresh, other = false, list = false;
        {
            std::unique_lock lock(mutex_);
            wake_.wait_for(lock, std::chrono::milliseconds(20), [&] { return stop_ || changes_ != applied; });
            if (stop_) return;
            fresh = changes_ != applied;
            applied = changes_, now = settings_;
            // Another one was selected and it is here: release this one. If it is not here, stay on this one
            // Only on a command: an adapter that came back by itself waits, since there is already a picture
            if (std::exchange(chosen_, false) && !wanted_.empty() && !holds(wanted_, used_))
                other = std::any_of(found_.begin(), found_.end(), [&](const UsbAdapter &a) { return holds(wanted_, a.place()); });
            if (Clock::now() - listed >= times_.list) list = asked_, asked_ = false;
        }
        if (other) return say(VRX_LINK_OPENING);
        if (list) look(), listed = Clock::now();
        if (fresh) radio_->set(now);
        const Radio::Status s = radio_->status();
        {
            std::lock_guard lock(mutex_);
            status_.restarts = restarts_before_ + s.restarts;
        }
        if (s.restarts != known.restarts || (s.gone && s.fault != known.fault)) {
            const uint32_t more = s.restarts - known.restarts;
            const char *const why = s.fault.empty() ? "stream restarted" : s.fault.c_str();
            if (more > 1) log::add("adapter: %s, %u restarts", why, more);
            else log::add("adapter: %s", why);
            known = s;
        }
        const Time last{Clock::duration(last_bank_.load())};
        if (last != Time{}) {
            const Time at = Clock::now();
            pauses.update(at, at - last, now);
            if (at - last < (now.steps.empty() ? times_.silent : times_.pause)) {
                received_ = true;
                say(VRX_LINK_RUNNING);
            } else if (failures_ < kFailures) {
                say(VRX_LINK_RESTARTING);
            }
            if (!steady && last - began > std::chrono::seconds(1)) steady = true, from_scratch();
        }
        if (s.gone) {
            restarts_before_ += s.restarts + 1;
            if (!steady) failures_++;
            if (failures_ >= kFailures) say(VRX_LINK_WAITING, VRX_ERROR_ADAPTER);
            else say(VRX_LINK_RESTARTING);
            grace_ = Clock::now() + times_.settle;  // after sleep or a port reset it comes back by itself
            return;
        }
    }
}

}  // namespace vrx

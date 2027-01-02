// SPDX-License-Identifier: GPL-2.0-only
#include "log/log.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "log/losses.h"
#include "log/queue.h"
#include "platform/files.h"
#include "platform/threads.h"

namespace vrx::log {
namespace {

using namespace std::chrono_literals;
using Moment = std::chrono::system_clock::time_point;

constexpr std::string_view kStarted = "core: started", kStopped = "core: stopped", kDriver = "devourer [", kDetail = "devourer [I] ";
constexpr std::string_view kSent = "devourer [I] bulk_send ";  // the firmware goes to the chip in dozens of pieces; one that fails is an error
constexpr std::string_view kLine = "-----------------------\n";  // above every start, as wide as the time
constexpr size_t kDetails = 200;                           // driver lines kept in memory
constexpr std::chrono::milliseconds kNextTick = 150ms;     // three times as long as from one tick() to another
constexpr std::chrono::milliseconds kSlow = 200ms;         // as long as the log is given at the exit: on a slower disk the last lines may not get there
constexpr std::chrono::seconds kLosses{60};                // from one loss summary to the next while a source is open
constexpr std::string_view kTell = "\x01+", kForget = "\x01-";  // details() in the same channel, so after all previous lines
constexpr std::string_view kOurs = "\x01:";                // detail(): the text comes right after it

// The driver says this at every start or channel, always the same, and it does not concern us: Android has no folder for its lock,
// some channels are outside the range for transmitting, and the restart after a stall is told by `adapter:`. So these are details too
constexpr std::string_view kUsual[] = {"devourer [W] USB adapter lock unavailable", "is outside the characterized range", "receiver: RX-DMA stall; from the next start"};

struct Log {
    // Those who only write use nothing but this
    std::atomic<bool> open{false};
    Queue queue;
    std::atomic<uint32_t> lost{0};    // lines that found the queue full
    std::atomic<bool> works{false};   // vrx-log is there. Without it everyone takes the lines to the file themselves
    std::atomic<bool> asleep{false};  // vrx-log waits for the bell
    std::atomic<Time> ticks_until{Time{}};  // before this moment there should be another tick()
    std::atomic<Time> owes{Time::max()};    // when to write the loss summary, max(): there is nothing to write
    std::atomic<uint32_t> refused{0};  // lines the file did not take, no space or it cannot be opened, and the log does not say so yet
    std::atomic<uint32_t> gone{0};     // all of them since the start of the process
    std::atomic<Time> tell_slow_from{Time{}};  // before this moment the log does not say again that the disk is slow
    std::atomic<uint32_t> files{0};   // turned over
    platform::Bell bell;

    // The first crash of the process. The text is copied: whoever crashed may have no memory to allocate from
    std::atomic<bool> crashing{false}, crashed{false};  // someone has begun filling in the text; it is ready
    std::atomic<bool> said{false}, told{false};         // someone writes the reason; everything is in the file
    std::atomic<std::thread::id> writer{};              // vrx-log
    std::atomic<int> number{-1};                        // of the open file. Whoever crashed writes there by it, see close_file()
    char crash[1024] = "", brief[100] = "";
    platform::ReadyPath path;                           // of vrx.log, for when it is not open

    std::atomic<int> wanted{0};  // who waits for the mutex, see hold()
    std::mutex mutex;  // for the file and everything below. vrx-log holds it while it writes, so never take it to write a line
    std::string folder;
    platform::File file;
    int64_t bytes = 0, limit = kFileBytes;
    bool finished = true;  // the previous run wrote its end
    bool ended = false;    // after a crash the queue is in the file: once is enough
    Time opened;  // the last attempt, also a failed one
    std::string batch;  // ready lines that go to the file at once
    std::vector<std::pair<size_t, uint32_t>> counts;  // a line of the batch that says how many others there were: where it ends, how many
    std::string home = platform::home_folder();
    std::string last;  // the same line in a row is written once, and then how many there were
    Moment last_time;
    uint32_t repeats = 0;
    uint32_t slow = 0;  // how many times the disk took longer than kSlow, and the log does not say so yet
    Clock::duration slowest{};
    Moment slowest_at;  // when it began
    std::deque<std::string> details;  // each with its own time
    std::map<std::string, std::chrono::steady_clock::time_point, std::less<>> warned;  // driver warnings and when they were written
    Losses losses;
    Time losses_from, losses_told = Time::min();  // the first one that is not in the log yet; the last summary
    Moment losses_since;                          // losses_from as the log has it
};
// What flush() has to know about the lines of this thread since the previous one
struct Given {
    bool any = false, missed = false;  // missed: the queue was full
    uint32_t gone = 0;                 // how many the file had not taken before the first of them
};
thread_local Given given;

Log &log() {
    static Log *const one = new Log;  // lives until the end of the process: threads that stop last write too
    return *one;
}

// The mutex for those who are not vrx-log; not taken: the time is out. While vrx-log has what to write, it lets go of the mutex
// only for an instant, and on a slow disk nobody else would ever get it. So we say that we want it, and vrx-log waits
std::unique_lock<std::mutex> hold(Log &l, Time until = Time::max()) {
    l.wanted++;
    // Not timed_mutex: GCC's race check does not know it and reports what is not there
    std::unique_lock lock(l.mutex, std::try_to_lock);
    while (!lock && !lock.try_lock() && Clock::now() < until) std::this_thread::sleep_for(1ms);
    l.wanted--;
    return lock;
}

// --- from here on under the mutex ------------------------------------------------------------------

Moment now() { return std::chrono::system_clock::now(); }
std::string text_of(Moment time) {
    const std::tm t = platform::local_time(std::chrono::system_clock::to_time_t(time));
    char text[96];
    std::snprintf(text, sizeof text, "%04d-%02d-%02d %02d:%02d:%02d.%03d  ", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec,
                  static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count() % 1000));
    return text;
}

std::string name(const Log &l, bool old) { return l.folder + (old ? "/vrx.1.log" : "/vrx.log"); }

bool open_file(Log &l) {
    l.opened = Clock::now();
    l.file = platform::File::append(name(l, false));
    l.number = l.file.number();
    return static_cast<bool>(l.file);
}
// false: someone has crashed, and the file stays open. Whoever crashed reads the number after setting crashed, so either it is
// -1 already, or we see crashed here: a number once read never becomes another file
bool close_file(Log &l) {
    l.number = -1;
    if (l.crashed) return l.number = l.file.number(), false;
    l.file.close();
    return true;
}

// Everything that waits for the disk while the log is being written
template <class F>
void on_disk(Log &l, F &&work) {
    const Moment at = now();
    const Time from = Clock::now();
    work();
    const Clock::duration took = Clock::now() - from;
    if (took <= kSlow) return;
    l.slow++;
    if (took > l.slowest) l.slowest = took, l.slowest_at = at;
}

void pour(Log &l) {
    if (l.batch.empty() && !l.refused) return;
    const auto give = [&l](const std::string &text) {
        size_t size = 0;
        if (l.file) on_disk(l, [&] { size = l.file.write_some(text.data(), text.size()); });
        l.bytes += static_cast<int64_t>(size);
        return size;
    };
    // First about those that did not get here, on a line of its own: the last one may have been cut in the middle
    uint32_t before = l.refused;
    const std::string note = !before ? "" : "\n" + text_of(now()) + "log: " + std::to_string(before) + (before == 1 ? " line" : " lines") + " lost, the file did not take them\n";
    const bool told = !before || give(note) == note.size();
    if (told) before = 0;
    if (const size_t there = told ? give(l.batch) : 0; there < l.batch.size()) {
        auto lost = static_cast<uint32_t>(std::count(l.batch.begin() + static_cast<std::ptrdiff_t>(there), l.batch.end(), '\n'));
        for (const auto &[end, n] : l.counts) lost += end > there ? n - 1 : 0;
        // The last line is not there, so nothing can be "more of the same"
        lost += std::exchange(l.repeats, 0), l.last.clear();
        before += lost, l.gone += lost;
    }
    l.refused = before;
    l.batch.clear(), l.counts.clear();
}

void turn_over(Log &l) {
    pour(l);
    // After a crash its reason may already be in the file, and changing files twice would delete it
    if (!close_file(l)) return;
    on_disk(l, [&l] {
        platform::replace_file(name(l, false), name(l, true));
        open_file(l);  // renaming failed: keep writing to the same one
    });
    l.bytes = 0;
    l.files++;
}

void put(Log &l, const std::string &ready) {
    const int64_t before = l.bytes + static_cast<int64_t>(l.batch.size());
    if (before > 0 && before + static_cast<int64_t>(ready.size()) > l.limit) turn_over(l);
    l.batch += ready;
}
void put(Log &l, const std::string &text, Moment time) { put(l, text_of(time) + text + "\n"); }
void tell_repeats(Log &l) {
    // The time is when the line repeated last. A single repeat is written as is: it is not longer than the counter
    if (const uint32_t n = std::exchange(l.repeats, 0)) {
        put(l, n == 1 ? l.last : "  ... and " + std::to_string(n) + " more of the same", l.last_time);
        l.counts.emplace_back(l.batch.size(), n);
    }
}

void write(Log &l, std::string_view one, Moment time) {
    std::string ready = clean(one, l.home);
    if (ready == l.last) {
        l.repeats++, l.last_time = time;
        return;
    }
    tell_repeats(l);
    put(l, ready, time);
    l.last = std::move(ready);
}
// It was slow before the lines that come now. Usually not more often than once a minute: this is one more line for the same disk
void tell_slow(Log &l) {
    const uint32_t n = std::exchange(l.slow, 0);
    if (!n) return;
    const auto longest = std::chrono::duration_cast<std::chrono::milliseconds>(std::exchange(l.slowest, {})).count();
    l.tell_slow_from = Clock::now() + 1min;
    write(l, "log: slow disk: " + std::to_string(n) + (n == 1 ? " wait" : " waits") + " over " + std::to_string(kSlow.count()) + " ms, the longest " + std::to_string(longest) + " ms at " +
                 text_of(l.slowest_at).substr(11, 12), now());
}
void tell_losses(Log &l, Moment time) {
    if (l.losses.empty()) return;
    write(l, l.losses.tell() + ", since " + text_of(l.losses_since).substr(11, 12), time);
    l.losses_told = Clock::now();
}
// The first summary comes a second after the loss. While the stream goes on, the next ones are at least a minute apart, or losses
// that do not stop would fill the log
Time losses_due(const Log &l) {
    if (l.losses.empty()) return Time::max();
    const Time soon = l.losses_from + 1s;
    return l.ticks_until.load() == Time{} ? soon : std::max(soon, l.losses_told + kLosses);
}
void tell_details(Log &l, Moment time) {
    if (l.details.empty()) return;
    tell_repeats(l);
    put(l, "details: the last " + std::to_string(l.details.size()) + ":", time);
    for (const std::string &one : l.details) put(l, one + "\n");
    l.details.clear(), l.last.clear();
}
// A detail or a warning that was just seen: an adapter that does not start repeats them twice a second
bool is_detail(Log &l, std::string_view one) {
    if (std::any_of(std::begin(kUsual), std::end(kUsual), [&](std::string_view usual) { return one.find(usual) != std::string_view::npos; })) return true;
    if (!one.starts_with(kDriver)) return false;
    if (one.starts_with(kDetail)) return true;
    const auto now = std::chrono::steady_clock::now();
    if (const auto known = l.warned.find(one); known != l.warned.end() && now - known->second < std::chrono::minutes(1)) return true;
    if (l.warned.size() > 50) l.warned.clear();
    l.warned.insert_or_assign(std::string(one), now);
    return false;
}
void keep_detail(Log &l, std::string_view one, Moment time) {
    l.details.push_back(text_of(time) + clean(one, l.home));
    if (l.details.size() > kDetails) l.details.pop_front();
}

template <class F>
void each_line(std::string_view text, F &&f) {
    while (!text.empty()) {
        const size_t end = std::min(text.find('\n'), text.size());
        std::string_view one = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        while (!one.empty() && std::isspace(static_cast<unsigned char>(one.back()))) one.remove_suffix(1);
        if (!one.empty()) f(one);
    }
}

void own_line(Log &l, std::string_view one, Moment time) {
    if (one == kStopped) tell_losses(l, time);  // after it there is nothing
    write(l, one, time);
}
void driver_line(Log &l, std::string_view one, Moment time) {
    if (one == kTell) return tell_losses(l, time), tell_details(l, time);
    if (one == kForget) return l.details.clear();
    if (one.starts_with(kOurs)) return keep_detail(l, one.substr(kOurs.size()), time);
    if (one.starts_with(kSent) && one.find(" OK ") != std::string_view::npos) return;
    if (is_detail(l, one)) return keep_detail(l, one, time);
    const bool first = l.losses.empty();
    if (!l.losses.take(std::string(one))) write(l, one, time);
    else if (first) l.losses_from = Clock::now(), l.losses_since = time;
}

// The lines of the queue go to the file in their order. If it cannot be opened, pour() counts them. crashing: threads that
// stopped halfway will not finish their lines, so these are skipped, and nothing is freed
bool take_in(Log &l, bool crashing = false) {
    if (l.ended) return false;
    // The file could not be opened when the previous one was full: perhaps now it can
    if (l.open && !l.file && (crashing || Clock::now() - l.opened >= 1s) && platform::make_folder(l.folder) && open_file(l)) l.bytes = std::max<int64_t>(l.file.size(), 0);
    if (l.file && Clock::now() >= l.tell_slow_from.load()) tell_slow(l);
    const uint64_t from = l.queue.first(), end = l.queue.last();
    uint64_t at = from;
    std::string text;
    for (; at < end; at++) {
        Queue::Slot *const slot = l.queue.look(at);
        if (!slot && !crashing) break;
        if (!slot || (!l.file && !l.open)) continue;  // closed: nowhere to write, and nobody to tell about it
        text.clear();
        if (slot->format) slot->print(slot->format, slot->data(), text);
        else text.assign(slot->data(), slot->size);
        each_line(text, [&](std::string_view one) { slot->driver ? driver_line(l, one, slot->time) : own_line(l, one, slot->time); });
    }
    if (Clock::now() >= losses_due(l)) tell_losses(l, now());
    if (const uint32_t n = l.file ? l.lost.exchange(0) : 0) {
        write(l, "log: " + std::to_string(n) + (n == 1 ? " line" : " lines") + " lost, the queue was full", now());
        l.counts.emplace_back(l.batch.size(), n);
    }
    pour(l);
    l.owes = losses_due(l);
    if (!crashing) l.queue.free(at);
    return at != from;
}
// And what waits in memory for more of the same
void take_all(Log &l) {
    take_in(l);
    if (l.file) tell_losses(l, now()), tell_repeats(l), tell_slow(l), pour(l);
}

// --- the vrx-log thread ----------------------------------------------------------------------------

[[noreturn]] void tell_crash(Log &l) {
    {
        const std::lock_guard lock(l.mutex);
        const Moment time = now();
        take_in(l, true);
        l.ended = true;
        tell_losses(l, time), tell_repeats(l), tell_details(l, time);
        pour(l);
        std::string ready = l.refused ? "\n" : "";  // the last line may have been cut in the middle
        each_line(l.crash, [&](std::string_view one) { ready += text_of(time) + clean(one, l.home) + "\n"; });
        if (l.file && !l.said.exchange(true)) l.file.write(ready.data(), ready.size());
    }
    l.told = true;
    for (;;) std::this_thread::sleep_for(1h);  // the process is ending
}

// When to look at the queue even if nobody rings. Urgent threads do not while a tick() is promised, and it may not come: whoever
// ticks may be stuck. The loss summary waits for its time, also when there is nothing else to write
Time look_at(const Log &l) {
    const Time now = Clock::now(), ticks = l.ticks_until.load(std::memory_order_seq_cst);
    const Time promised = ticks > now ? ticks + 1ms : Time::max();
    const Time owes = l.owes;  // as it was while somebody ticked: after the last tick() the summary does not wait for its minute
    return std::min({promised, owes, ticks == Time{} && owes < Time::max() ? now + 1s : Time::max()});
}

void work() {
    platform::name_thread("vrx-log");
    Log &l = log();
    l.writer = std::this_thread::get_id();
    for (;;) {
        while (l.wanted && !l.crashed) std::this_thread::sleep_for(1ms);  // whoever waits may be the one that crashed
        if (l.crashed) tell_crash(l);
        {
            const std::lock_guard lock(l.mutex);
            if (take_in(l)) continue;
        }
        l.asleep.store(true, std::memory_order_seq_cst);
        const Time until = look_at(l);  // before looking into the queue: whoever comes later than this moment rings
        const bool more = [&] {  // whoever came just now did not see that we sleep
            const std::lock_guard lock(l.mutex);
            return l.queue.ready();
        }();
        if (!more && !l.crashed) l.bell.wait(until);
        l.asleep = false;
    }
}

// --- from any thread -------------------------------------------------------------------------------

raw::Place place(Log &l, size_t size, const char *format, raw::Print print, bool driver) {
    raw::Place out;
    Queue::Slot *const slot = l.queue.take(size, out.at);
    if (!slot) return out;
    slot->time = now(), slot->format = format, slot->print = print, slot->driver = driver;
    out.slot = slot, out.data = slot->data();
    return out;
}
void ready(Log &l, const raw::Place &place) { l.queue.give(*static_cast<Queue::Slot *>(place.slot), place.at); }

void wake(Log &l) {
    if (!l.works) {
        if (const std::unique_lock lock(l.mutex, std::try_to_lock); lock) take_in(l);
    } else if (l.asleep.load(std::memory_order_seq_cst) && l.asleep.exchange(false)) {
        l.bell.ring();
    }
}

// For those who hold nobody up: waits for a place in the queue
void insist(std::string_view text, bool driver, Time until = Time::max()) {
    Log &l = log();
    while (l.open) {
        if (const raw::Place to = place(l, text.size(), nullptr, nullptr, driver); to.data) {
            std::memcpy(to.data, text.data(), text.size());
            ready(l, to);
            return wake(l);
        }
        wake(l);
        if (Clock::now() >= until) return void(l.lost++);
        std::this_thread::sleep_for(1ms);
    }
}

bool hex(char c) { return std::isxdigit(static_cast<unsigned char>(c)); }
bool word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80; }
bool slash(char c) { return c == '/' || c == '\\'; }
char low(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

bool begins(std::string_view text, std::string_view what) {
    return text.size() >= what.size() && std::equal(what.begin(), what.end(), text.begin(), [](char a, char b) { return slash(a) ? slash(b) : low(a) == low(b); });
}

// Length of a MAC address or a byte dump starting here: six or more pairs with the same separator, or exactly 12 digits in a row
size_t address(std::string_view s) {
    size_t pairs = 0, at = 0;
    char between = 0;
    while (at + 1 < s.size() && hex(s[at]) && hex(s[at + 1])) {
        pairs++, at += 2;
        if (at + 2 >= s.size() || std::string_view(":-. ").find(s[at]) == std::string_view::npos || (between && s[at] != between) || !hex(s[at + 1]) || !hex(s[at + 2])) break;
        between = s[at++];
    }
    if (pairs >= 6 && between && (at == s.size() || !word(s[at]))) return at;
    const size_t digits = static_cast<size_t>(std::find_if_not(s.begin(), s.end(), hex) - s.begin());
    return digits == 12 && (digits == s.size() || !word(s[digits])) ? digits : 0;
}

}  // namespace

std::string time_of_day(Time when) { return text_of(now() - std::chrono::duration_cast<Moment::duration>(Clock::now() - when)).substr(11, 12); }
uint32_t files() { return log().files; }

std::string clean(std::string_view text, std::string_view home) {
    while (home.size() > 1 && slash(home.back())) home.remove_suffix(1);
    std::string out;
    out.reserve(text.size());
    for (size_t k = 0; k < text.size();) {
        const std::string_view rest = text.substr(k);
        const bool fresh = k == 0 || !word(text[k - 1]);
        if (home.size() > 1 && begins(rest, home) && (rest.size() == home.size() || !word(rest[home.size()]))) {
            out += '~', k += home.size();
            continue;
        }
        // Someone's home folder, or the same one in another notation: C:\Users\name, /home/name, /mnt/c/Users/name
        size_t user = 0;
        for (const std::string_view root : {"/users/", "/home/"})
            if (begins(rest, root)) user = root.size();
        if (user) {
            const size_t end = std::min(rest.find_first_of("/\\\"'\r\n", user), rest.size());
            if (end > user) {
                out += rest.substr(0, user), out += "<user>", k += end;
                continue;
            }
        }
        if (fresh) {
            if (const size_t length = address(rest)) {
                out += "<hidden>", k += length;
                continue;
            }
            if (begins(rest, "serial")) {  // serial=123, Serial number: "123", iSerial stays a word
                size_t at = 6;
                if (begins(rest.substr(at), " number")) at += 7;
                const size_t value = std::min(rest.find_first_not_of(" :=\"'#", at), rest.size());
                const size_t end = std::min(rest.find_first_of(" ,;)\"'\r\n", value), rest.size());
                if (value > at && end > value) {
                    out += rest.substr(0, value), out += "<hidden>", k += end;
                    continue;
                }
            }
        }
        out += text[k++];
    }
    return out;
}

namespace raw {

Place take(size_t size, const char *format, Print print, bool driver) {
    Log &l = log();
    if (!l.open.load(std::memory_order_relaxed)) return {};
    if (!given.any) given = {true, false, l.gone};
    const Place out = place(l, size, format, print, driver);
    if (!out.data) l.lost++, given.missed = true;
    return out;
}

// An urgent thread leaves the waking to tick(), unless the queue fills up too soon or nobody ticks
void give(const Place &place) {
    Log &l = log();
    ready(l, place);
    if (!platform::urgent() || l.queue.half(place.at) || Clock::now() >= l.ticks_until.load(std::memory_order_seq_cst)) wake(l);
}

bool ours(std::FILE *to) { return to != stderr && to == stream(); }

std::string words(Error error) { return platform::error_text(error.code); }

}  // namespace raw

bool open(const std::string &folder, int64_t file_bytes) {
    Log &l = log();
    const auto lock = hold(l);
    if (!l.works) {
        try {
            std::thread(work).detach();  // as long as the process lives
            l.works = true;
        } catch (const std::system_error &) {  // nothing else will start either, and the log is where to look for the reason
        }
    }
    take_all(l);  // still to the previous file
    if (!close_file(l)) return l.open;
    l.folder = folder, l.limit = file_bytes, l.last.clear(), l.repeats = 0, l.details.clear(), l.warned.clear(), l.refused = 0, l.slow = 0, l.tell_slow_from = Time{}, l.losses_told = Time::min();
    l.path.set(name(l, false));
    // What the previous run left, before anything is added to it. A run may be so long that both files begin after its start
    std::string all, newest;
    platform::read_file(name(l, true), all), platform::read_file(name(l, false), newest);
    const bool cut = !newest.empty() && newest.back() != '\n';  // there was no space for the whole last line
    all += newest;
    const size_t from = all.rfind(kStarted), to = all.rfind(kStopped);
    l.finished = all.empty() || (to != std::string::npos && (from == std::string::npos || from < to));
    if (platform::make_folder(folder) && open_file(l)) {
        if (cut) l.file.write("\n", 1);
        l.bytes = std::max<int64_t>(l.file.size(), 0);
    }
    return l.open = static_cast<bool>(l.file);
}

void close() {
    Log &l = log();
    l.open = false;
    const auto lock = hold(l);
    take_all(l);
    close_file(l);
}

bool flush(std::chrono::milliseconds most) {
    Log &l = log();
    if (!l.open) return given = {}, true;
    const uint64_t to = l.queue.last();
    const auto until = Clock::now() + most;
    while (l.queue.first() < to) {
        if (Clock::now() >= until) return false;
        wake(l);  // each time: an urgent thread that was halfway through its line does not do it
        platform::sleep_until(Clock::now() + 1ms);
    }
    // Only now: after a flush() that ran out of time the next one has to know about the same lines.
    // Not only refused: another line may have got through since then, and the log has already said how many did not
    const Given mine = std::exchange(given, {});
    return !mine.missed && l.refused == 0 && (!mine.any || l.gone == mine.gone);
}

void begin(std::string_view about) {
    Log &l = log();
    const auto lock = hold(l);
    take_in(l);
    if (!l.file) return;
    const Moment time = now();
    std::string head{kLine};
    const auto add = [&](std::string_view one) { head += text_of(time) + clean(one, l.home) + "\n"; };
    each_line(about, add);
    if (!std::exchange(l.finished, true)) add("core: the previous run did not finish: crashed, killed, or another copy is still open");
    add(kStarted);
    tell_repeats(l), put(l, head), l.last.clear();  // all at once, so the line does not stay alone at the end of a full file
    pour(l);
}

void finish() {
    // Without this line the next start would say that we crashed, so it waits for a place too
    const Time until = Clock::now() + 200ms;
    log().tell_slow_from = Time{};  // there will be no other time
    insist(kStopped, false, until);
    flush(std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now()));
}

// Only what a signal handler may do: no memory, no locks
void last_words(const char *text, const char *brief) {
    Log &l = log();
    if (!l.open && l.number < 0) return;  // open, but without a number: the files are being changed right now
    if (!l.crashing.exchange(true)) {
        std::strncpy(l.crash, text, sizeof l.crash - 1);
        std::strncpy(l.brief, brief, sizeof l.brief - 2);
        l.brief[std::strlen(l.brief)] = '\n';
        l.crashed = true;
        l.bell.ring();
    }
    const auto wait = [](const auto &done) {
        for (const auto until = Clock::now() + 200ms; !done() && Clock::now() < until;) std::this_thread::sleep_for(1ms);
    };
    // vrx-log itself may crash too, also over what another thread left behind when it crashed. Then there is nobody to wait for,
    // except that thread if it is still copying the text: when we return, the process ends
    const std::atomic<bool> &enough = std::this_thread::get_id() == l.writer.load() ? l.crashed : l.told;
    wait([&] { return enough.load(); });
    if (!l.crashed) return;
    // Someone is writing the reason right now: once more as long
    if (l.said.exchange(true)) return wait([&] { return l.told.load(); });
    const size_t size = std::strlen(l.brief);
    // No number: the files are being changed, and none is open. It may take a few tries: Windows does not open a file while it is
    // renamed. Not by the path at once: there that needs memory
    if (const int number = l.number; number < 0 || !platform::write_now(number, l.brief, size)) wait([&] { return platform::append_now(l.path, l.brief, size); });
    l.told = true;
}

void line(std::string_view text) {
    const raw::Place to = raw::take(text.size(), nullptr, nullptr, false);
    if (!to.data) return;
    std::memcpy(to.data, text.data(), text.size());
    raw::give(to);
}

void tick(bool last) {
    Log &l = log();
    // seq_cst, in the queue too: an urgent thread either sees that there will be no more ticks, or its line is there for the
    // waking below
    const Time now = Clock::now(), before = l.ticks_until.exchange(last ? Time{} : now + kNextTick, std::memory_order_seq_cst);
    // The first tick after a pause: vrx-log fell asleep for good, and from now on it has to look at the clock
    if (last || before <= Clock::now() || now >= l.owes.load(std::memory_order_relaxed) || l.queue.first() != l.queue.last()) wake(l);
}

bool save(const std::string &path, std::string_view about) {
    Log &l = log();
    const auto lock = hold(l, Clock::now() + 1s);
    if (!lock) return false;  // the disk hangs
    take_all(l);
    // Next to it first: if space runs out, the user's previous file stays intact
    const std::string part = path + ".part";
    platform::remove_file(part);
    platform::File out = platform::File::create(part);
    if (!out) return false;
    const std::string top = clean(about, l.home) + "\n";
    bool good = out.write(top.data(), top.size()), first = true;
    for (const bool old : {true, false}) {
        if (l.folder.empty()) break;
        std::string all;
        if (!platform::read_file(name(l, old), all) || all.empty()) continue;
        // The oldest file may begin in the middle of a run
        if (std::exchange(first, false) && !all.starts_with(kLine)) good = good && out.write(kLine.data(), kLine.size());
        good = good && out.write(all.data(), all.size());
    }
    good = out.close() && good && platform::replace_file(part, path);
    if (!good) platform::remove_file(part);
    return good;
}

std::FILE *stream() {
    static std::FILE *const one = [] {
        platform::Pipe pipe = platform::make_pipe();
        if (!pipe.in) return stderr;
        std::setvbuf(pipe.in, nullptr, _IONBF, 0);
        std::thread([out = pipe.out] {
            platform::name_thread("vrx-driver", platform::Priority::Low);
            std::string text;
            char some[512];
            for (int got; (got = platform::read_pipe(out, some, sizeof some)) > 0;) {
                text.append(some, static_cast<size_t>(got));
                const size_t end = text.size() < 4096 ? text.rfind('\n') : text.size() - 1;  // only whole lines
                if (end == std::string::npos) continue;
                insist(std::string_view(text).substr(0, end + 1), true);  // a lost kTell or kForget would spoil the log
                text.erase(0, end + 1);
            }
        }).detach();  // reads as long as the process lives
        return pipe.in;
    }();
    return one;
}

void detail(std::string_view text) { raw::send(true, "\x01:%s", std::string(text).c_str()); }

void details(bool needed) {
    if (std::FILE *const to = stream(); to != stderr) std::fputs((std::string(needed ? kTell : kForget) + "\n").c_str(), to);
}

}  // namespace vrx::log

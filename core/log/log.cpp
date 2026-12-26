// SPDX-License-Identifier: GPL-2.0-only
#include "log/log.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#include "log/losses.h"
#include "platform/files.h"
#include "platform/threads.h"

namespace vrx::log {
namespace {

constexpr std::string_view kStarted = "core: started", kStopped = "core: stopped", kDriver = "devourer [", kDetail = "devourer [I] ";
constexpr size_t kDetails = 200;                           // driver lines kept in memory
constexpr std::string_view kTell = "\x01+", kForget = "\x01-";  // details() in the same channel, so after all previous lines

struct Log {
    std::mutex mutex;
    std::string folder;
    platform::File file;
    int64_t bytes = 0, limit = kFileBytes;
    std::string home = platform::home_folder();
    std::string last;  // the same line in a row is written once, and then how many there were
    std::string last_time;
    uint32_t repeats = 0;
    std::deque<std::string> details;  // each with its own time
    std::map<std::string, std::chrono::steady_clock::time_point, std::less<>> warned;  // driver warnings and when they were written
    Losses losses;
    std::chrono::steady_clock::time_point losses_from;
};
Log &log() {
    static Log *const one = new Log;  // lives until the end of the process: threads that stop last write too
    return *one;
}

std::string now_text() {
    const auto now = std::chrono::system_clock::now();
    const std::tm t = platform::local_time(std::chrono::system_clock::to_time_t(now));
    char text[96];
    std::snprintf(text, sizeof text, "%04d-%02d-%02d %02d:%02d:%02d.%03d  ", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec,
                  static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000));
    return text;
}

std::string name(const Log &l, bool old) { return l.folder + (old ? "/vrx.1.log" : "/vrx.log"); }

void turn_over(Log &l) {
    l.file.close();
    platform::replace_file(name(l, false), name(l, true));
    l.file = platform::File::append(name(l, false));  // renaming failed: keep writing to the same one
    l.bytes = 0;
}

void put(Log &l, const std::string &text, const std::string &time = now_text()) {
    const std::string ready = time + text + "\n";
    if (l.bytes > 0 && l.bytes + static_cast<int64_t>(ready.size()) > l.limit) turn_over(l);
    if (l.file && l.file.write(ready.data(), ready.size())) l.bytes += static_cast<int64_t>(ready.size());
}
void tell_repeats(Log &l) {
    // The time is when the line repeated last. A single repeat is written as is: it is not longer than the counter
    if (const uint32_t n = std::exchange(l.repeats, 0)) put(l, n == 1 ? l.last : "  ... and " + std::to_string(n) + " more of the same", l.last_time);
}

void write(Log &l, std::string_view one) {
    std::string ready = clean(one, l.home);
    if (ready == l.last) {
        l.repeats++, l.last_time = now_text();
        return;
    }
    tell_repeats(l);
    put(l, ready);
    l.last = std::move(ready);
}
void tell_losses(Log &l) {
    if (!l.losses.empty()) write(l, l.losses.tell());
}
void tell_details(Log &l) {
    if (l.details.empty()) return;
    tell_repeats(l);
    put(l, "driver: its last " + std::to_string(l.details.size()) + " messages:");
    for (const std::string &one : l.details) put(l, one, "");
    l.details.clear(), l.last.clear();
}
// A detail or a warning that was just seen: an adapter that does not start repeats them twice a second
bool is_detail(Log &l, std::string_view one) {
    if (!one.starts_with(kDriver)) return false;
    if (one.starts_with(kDetail)) return true;
    const auto now = std::chrono::steady_clock::now();
    if (const auto known = l.warned.find(one); known != l.warned.end() && now - known->second < std::chrono::minutes(1)) return true;
    if (l.warned.size() > 50) l.warned.clear();
    l.warned.insert_or_assign(std::string(one), now);
    return false;
}
bool second_passed(const Log &l) { return std::chrono::steady_clock::now() - l.losses_from >= std::chrono::seconds(1); }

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

void driver_line(std::string_view text) {
    Log &l = log();
    std::lock_guard lock(l.mutex);
    if (!l.file) return;
    each_line(text, [&](std::string_view one) {
        if (!l.losses.empty() && second_passed(l)) tell_losses(l);
        if (one == kTell) return tell_losses(l), tell_details(l);
        if (one == kForget) return l.details.clear();
        if (is_detail(l, one)) {
            l.details.push_back(now_text() + clean(one, l.home));
            if (l.details.size() > kDetails) l.details.pop_front();
            return;
        }
        const bool first = l.losses.empty();
        if (!l.losses.take(std::string(one))) {
            tell_losses(l);
            write(l, one);
        } else if (first) {
            l.losses_from = std::chrono::steady_clock::now();
        }
    });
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

bool open(const std::string &folder, int64_t file_bytes) {
    Log &l = log();
    std::lock_guard lock(l.mutex);
    l.file.close();
    l.folder = folder, l.limit = file_bytes, l.last.clear(), l.repeats = 0, l.details.clear(), l.warned.clear();
    if (!platform::make_folder(folder)) return false;
    l.file = platform::File::append(name(l, false));
    l.bytes = l.file ? std::max<int64_t>(l.file.size(), 0) : 0;
    return static_cast<bool>(l.file);
}

void close() {
    Log &l = log();
    std::lock_guard lock(l.mutex);
    if (l.file) tell_losses(l), tell_repeats(l);
    l.file.close();
}

void begin(const char *version) {
    Log &l = log();
    std::lock_guard lock(l.mutex);
    if (!l.file) return;
    for (const bool old : {false, true}) {  // the start may have stayed in the previous file
        std::string all;
        if (!platform::read_file(name(l, old), all)) continue;
        const size_t from = all.rfind(kStarted), to = all.rfind(kStopped);
        if (from == std::string::npos && to == std::string::npos) continue;
        if (from != std::string::npos && (to == std::string::npos || to < from))
            write(l, "core: the previous run did not finish: crashed, killed, or another copy is still open");
        break;
    }
    write(l, std::string(kStarted) + ", " + version);
}

void finish() { line(kStopped); }

void last_words(std::string_view text) {
    Log &l = log();
    std::unique_lock lock(l.mutex, std::defer_lock);
    for (int k = 0; !lock.try_lock() && k < 20; k++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (!lock || !l.file) return;
    tell_losses(l), tell_repeats(l), tell_details(l);
    each_line(text, [&](std::string_view one) { write(l, one); });
}

void line(std::string_view text) {
    Log &l = log();
    std::lock_guard lock(l.mutex);
    if (!l.file) return;
    tell_losses(l);  // the order in the log stays as it was
    each_line(text, [&](std::string_view one) { write(l, one); });
}

void tick() {
    Log &l = log();
    std::lock_guard lock(l.mutex);
    if (l.file && !l.losses.empty() && second_passed(l)) tell_losses(l);
}

void add(const char *format, ...) {
    char text[1024];
    va_list args;
    va_start(args, format);
    const int length = std::vsnprintf(text, sizeof text, format, args);
    va_end(args);
    if (length > 0) line(std::string_view(text, std::min<size_t>(static_cast<size_t>(length), sizeof text - 1)));
}

bool save(const std::string &path, std::string_view about) {
    Log &l = log();
    std::lock_guard lock(l.mutex);
    if (l.file) tell_losses(l), tell_repeats(l);
    // Next to it first: if space runs out, the user's previous file stays intact
    const std::string part = path + ".part";
    platform::remove_file(part);
    platform::File out = platform::File::create(part);
    if (!out) return false;
    const std::string top = clean(about, l.home) + "\n";
    bool good = out.write(top.data(), top.size());
    for (const bool old : {true, false}) {
        if (l.folder.empty()) break;
        std::string all;
        if (!platform::read_file(name(l, old), all)) continue;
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
            platform::name_thread("vrx-log", platform::Priority::Low);
            std::string text;
            char some[512];
            for (int got; (got = platform::read_pipe(out, some, sizeof some)) > 0;) {
                text.append(some, static_cast<size_t>(got));
                const size_t end = text.size() < 4096 ? text.rfind('\n') : text.size() - 1;  // only whole lines
                if (end == std::string::npos) continue;
                driver_line(std::string_view(text).substr(0, end + 1));
                text.erase(0, end + 1);
            }
        }).detach();  // reads as long as the process lives
        return pipe.in;
    }();
    return one;
}

void details(bool needed) {
    if (std::FILE *const to = stream(); to != stderr) std::fputs((std::string(needed ? kTell : kForget) + "\n").c_str(), to);
}

}  // namespace vrx::log

// SPDX-License-Identifier: GPL-2.0-only
// U6: the log as one file without personal data
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "check.h"
#include "log/crash.h"
#include "log/log.h"
#include "log/losses.h"
#include "one_line.h"
#include "platform/files.h"
#include "platform/threads.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#else
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif
#endif

using vrx::log::clean;
namespace fs = std::filesystem;

std::FILE *vrx_driver_log();

namespace {
std::string text_of(const fs::path &path) {
    std::string all;
    vrx::log::flush(std::chrono::seconds(5));
    const std::u8string name = path.u8string();
    vrx::platform::read_file({name.begin(), name.end()}, all);
    return all;
}
size_t count(const std::string &text, const std::string &what) {
    size_t n = 0;
    for (size_t at = 0; (at = text.find(what, at)) != std::string::npos; at += what.size()) n++;
    return n;
}
const std::string kLine(23, '-');  // above every start

// As many as the queue holds at a time: nobody waits for a place in it
void many_lines(int n, vrx::log::Format<int> format) {
    for (int k = 0; k < n; k++) {
        vrx::log::add(format, k);
        if (k % 1000 == 999) CHECK(vrx::log::flush(std::chrono::seconds(5)));
    }
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
}
// Without flush(): what would be left if the process were killed now
std::string left_in(const fs::path &path) {
    std::string all;
    const std::u8string name = path.u8string();
    vrx::platform::read_file({name.begin(), name.end()}, all);
    return all;
}
bool appears(const fs::path &path, const std::string &what, int ms = 3000) {
    for (const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms); std::chrono::steady_clock::now() < end; std::this_thread::sleep_for(std::chrono::milliseconds(2)))
        if (count(left_in(path), what)) return true;
    return false;
}
// As the driver's own fprintf does it, driver_log.h: not through the pipe, so the line is in the queue at once
void lose(unsigned in_run = 1) { vrx::log::raw::send(true, "stream: bank 9 dropped (%u this run): lost in an overrun\n", in_run); }
double passed(std::chrono::steady_clock::time_point from) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count(); }

// A line that does something to vrx-log when it makes the text
void bad_line(vrx::log::raw::Print what) {
    vrx::log::raw::give(vrx::log::raw::take(0, "", what, false));
}
void long_time(const char *, const char *, std::string &) { std::this_thread::sleep_for(std::chrono::milliseconds(600)); }
void very_long_time(const char *, const char *, std::string &) { std::this_thread::sleep_for(std::chrono::milliseconds(1500)); }

// vrx-log stands still until we say
class Stop {
public:
    Stop() {
        inside = go = false;
        bad_line([](const char *, const char *, std::string &) {
            for (inside = true; !go;) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        });
        while (!inside) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ~Stop() { over(); }
    static void over() { go = true; }

private:
    static inline std::atomic<bool> inside, go;
};

// The disk is slower than the lines come: while vrx-log writes one, there is already the next. Not longer than 3 s, or whoever
// waits for a pause in them would never tell that it was too long
class SlowDisk {
public:
    SlowDisk() : thread_([this] {
        const auto from = std::chrono::steady_clock::now();
        while (!stop_ && passed(from) < 3000) {
            writing = false;
            const auto to = vrx::log::raw::take(0, "", [](const char *, const char *, std::string &) {
                writing = true, lines++, std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }, false);
            if (to.data) vrx::log::raw::give(to);
            for (int k = 0; !writing && !stop_ && k < 20; k++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }) {}
    ~SlowDisk() { stop_ = true, thread_.join(); }
    static inline std::atomic<int> lines{0};

private:
    static inline std::atomic<bool> writing;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

struct Folder {
    // Cyrillic folder and file names here are on purpose: users' folders often have non-ASCII names
    fs::path path = fs::temp_directory_path() / u8"vrx-журнал-test";
    Folder() { fs::remove_all(path); }
    ~Folder() {
        vrx::log::close();
        fs::remove_all(path);
    }
    std::string name(const char8_t *file = u8"") const {
        const std::u8string all = (path / file).u8string();
        return {all.begin(), all.end()};
    }
};
}  // namespace

TEST("U6: MAC addresses, serial numbers and the home folder path disappear") {
    // A Cyrillic user name on purpose: the filter must recognize a home folder that is not ASCII
    const std::string win = "C:\\Users\\Олена Ко", unix = "/home/olena";
    const struct {
        const char *in, *out;
        const std::string &home;
    } all[] = {
        {"MAC 00:e0:4c:81:92:aB up", "MAC <hidden> up", win},
        {"mac=00-E0-4C-81-92-AB.", "mac=<hidden>.", win},
        {"efuse 29 81 00 7c 01 88 07 00 end", "efuse <hidden> end", win},
        {"adapter 00e04c8192ab ready", "adapter <hidden> ready", win},
        {"serial=123456, bus 1", "serial=<hidden>, bus 1", win},
        {"Serial number: \"00E04C0001\" ok", "Serial number: \"<hidden>\" ok", win},
        {"file C:\\Users\\Олена Ко\\Videos\\a.mp4", "file ~\\Videos\\a.mp4", win},
        {"file c:/users/Олена Ко/Videos/a.mp4", "file ~/Videos/a.mp4", win},
        {"file:///C:/Users/other/x.qml:12", "file:///C:/Users/<user>/x.qml:12", win},
        {"/home/olena/Videos and /home/petro/x", "~/Videos and /home/<user>/x", unix},
        {"/home/olenaka/x", "/home/<user>/x", unix},
    };
    for (const auto &c : all) {
        const std::string got = clean(c.in, c.home);
        if (got != c.out) std::printf("  \"%s\" → \"%s\"\n", c.in, got.c_str());
        CHECK(got == c.out);
    }
}

TEST("U6: the filter does not touch what is needed to find failures") {
    for (const char *text : {"adapter: from 1-1 to 1-13, USB 3", "stream: 40 MS/s, 5917.0 MHz, banks 123456789012345", "r294 0x00e04c8192ab state 3", "2026-12-25 18:40:31.023  signal: PAL",
                             "USB 2357:0138", "SNR 24.1 dB, age 0.5 / 1.2 ms", "a7 3f 00", "Qt 6.12.1, driver 32.0.15.9186", "deadbeef"})
        CHECK(clean(text, "/home/olena") == text);
}

TEST("U6: two files, together no more than two limits, the newest is always there") {
    Folder f;
    CHECK(vrx::log::open(f.name(), 20'000));
    many_lines(2000, "line %d");
    CHECK(fs::file_size(f.path / "vrx.log") <= 20'000 && fs::file_size(f.path / "vrx.1.log") <= 20'000);
    CHECK(text_of(f.path / "vrx.log").ends_with("line 1999\n"));
    CHECK(fs::file_size(f.path / "vrx.1.log") > 19'000);  // and no sooner than needed
    // The next run appends instead of starting over
    vrx::log::close();
    const auto before = fs::file_size(f.path / "vrx.log");
    CHECK(vrx::log::open(f.name(), 20'000));
    vrx::log::line("second run");
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
    CHECK(fs::file_size(f.path / "vrx.log") > before);

    CHECK(vrx::log::save(f.name(u8"звіт.txt"), "VRX 0.1.0\nMAC 00:e0:4c:81:92:ab"));
    CHECK(vrx::log::save(f.name(u8"звіт.txt"), "VRX 0.1.0\nMAC 00:e0:4c:81:92:ab"));  // over an existing one
    const std::string all = text_of(f.path / u8"звіт.txt");
    CHECK(all.starts_with("VRX 0.1.0\nMAC <hidden>\n") && all.ends_with("second run\n"));
    CHECK(count(all, "line 1999\n") == 1);
    const size_t first = all.find("line "), last = all.rfind("line ");
    CHECK(std::atoi(all.c_str() + first + 5) < std::atoi(all.c_str() + last + 5));  // from old to new
    CHECK(!vrx::log::save(f.name(u8"немає/звіт.txt"), "x"));
    CHECK(!fs::exists(f.path / u8"звіт.txt.part"));
}

TEST("U6: what the previous run left also counts towards the limit") {
    Folder f;
    for (int run = 0; run < 3; run++) {
        CHECK(vrx::log::open(f.name(), 20'000));
        many_lines(300, "line %d");  // about 10 KB
        vrx::log::close();
        CHECK(fs::file_size(f.path / "vrx.log") <= 20'000);
    }
}

TEST("a folder that cannot be made: open() tells, and nothing breaks") {
    Folder f;
    fs::create_directories(f.path);
    std::ofstream(f.path / "file") << "not a folder";
    CHECK(!vrx::log::open(f.name(u8"file/log")));
    vrx::log::add("nowhere %d", 1);
    vrx::log::tick();
    CHECK(vrx::log::flush(std::chrono::seconds(1)));
    vrx::log::begin("0.1.0");
    CHECK(vrx::log::open(f.name()));
    vrx::log::line("somewhere");
    CHECK(text_of(f.path / "vrx.log").ends_with("  somewhere\n") && count(text_of(f.path / "vrx.log"), "\n") == 1);
}

#ifndef _WIN32
// As if there were no space: the file may grow only by this much
class NoSpace {
public:
    NoSpace(const fs::path &file, size_t more) : signal_(std::signal(SIGXFSZ, SIG_IGN)) {
        CHECK(getrlimit(RLIMIT_FSIZE, &usual_) == 0);
        const rlimit little{static_cast<rlim_t>(fs::file_size(file) + more), usual_.rlim_max};
        CHECK(setrlimit(RLIMIT_FSIZE, &little) == 0);
    }
    ~NoSpace() { setrlimit(RLIMIT_FSIZE, &usual_), std::signal(SIGXFSZ, signal_); }

private:
    void (*signal_)(int);
    rlimit usual_{};
};

TEST("the file does not take lines: a repeated one is there whole later, and one that is there does not count as lost") {
    Folder f;
    const fs::path file = f.path / "vrx.log";
    CHECK(vrx::log::open(f.name()));
    vrx::log::line("before");
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
    {
        const NoSpace none(file, 0);
        for (int k = 0; k < 5; k++) vrx::log::line("record: cannot write"), vrx::log::flush(std::chrono::seconds(5));
    }
    vrx::log::line("record: cannot write");
    vrx::log::line("after");
    std::string all = text_of(file);
    CHECK(count(all, "  log: 5 lines lost, the file did not take them\n") == 1 && count(all, "more of the same") == 0);
    CHECK(count(all, "  record: cannot write\n") == 1 && all.ends_with("  after\n"));

    const size_t lines = count(all, "\n");
    {
        const Stop stop;
        for (int k = 10; k < 90; k++) vrx::log::add("line %d", k);  // 33 bytes each, all go to the file at once
        const NoSpace none(file, 33 * 50 + 5);
        stop.over(), vrx::log::flush(std::chrono::seconds(5));
    }
    vrx::log::line("the end");
    all = text_of(file);
    CHECK(count(all, "  log: 30 lines lost, the file did not take them\n") == 1 && all.find("  line 59\n") != std::string::npos);
    CHECK(count(all, "\n") == lines + 50 + 3);  // a part of the 51st, the note, the end
}

TEST("the file does not take lines: the log says how many as soon as it does, and flush() does not say that they are there") {
    Folder f;
    const fs::path file = f.path / "vrx.log";
    CHECK(vrx::log::open(f.name()));
    vrx::log::line("before");
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
    {
        const NoSpace none(file, 30);  // half a line more
        for (int k = 0; k < 3; k++) vrx::log::add("lost %d", k), vrx::log::flush(std::chrono::seconds(5));
        CHECK(!vrx::log::flush(std::chrono::seconds(5)));
    }
    vrx::log::line("after");
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
    const std::string all = text_of(file);
    CHECK(count(all, "  log: 3 lines lost, the file did not take them\n") == 1 && all.ends_with("  after\n") && count(all, "\n") == 4);
    CHECK(count(all, "lost 1") == 0 && count(all, "  before\n") == 1);
}

TEST("flush() does not say that a refused line is there, also when the log has already told about it") {
    Folder f;
    const fs::path file = f.path / "vrx.log";
    CHECK(vrx::log::open(f.name()));
    vrx::log::line("before");
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
    {
        const NoSpace none(file, 0);
        vrx::log::line("important");
        std::thread([] { vrx::log::flush(std::chrono::seconds(5)); }).join();
    }
    std::thread([] {
        vrx::log::line("someone else's");
        CHECK(vrx::log::flush(std::chrono::seconds(5)));  // this one is there
    }).join();
    CHECK(count(left_in(file), "  log: 1 line lost, the file did not take them\n") == 1 && count(left_in(file), "important") == 0);
    CHECK(!vrx::log::flush(std::chrono::seconds(5)));
    vrx::log::line("important");
    CHECK(vrx::log::flush(std::chrono::seconds(5)) && count(left_in(file), "  important\n") == 1);
}

TEST("flush() that ran out of time: the next one still knows that the line was refused") {
    Folder f;
    const fs::path file = f.path / "vrx.log";
    CHECK(vrx::log::open(f.name()));
    vrx::log::line("before");
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
    {
        const Stop stop;
        vrx::log::line("important");
        CHECK(!vrx::log::flush(std::chrono::milliseconds(0)));
        const NoSpace none(file, 0);
        stop.over(), std::thread([] { vrx::log::flush(std::chrono::seconds(5)); }).join();
    }
    std::thread([] { vrx::log::line("someone else's"), vrx::log::flush(std::chrono::seconds(5)); }).join();
    CHECK(count(left_in(file), "  someone else's\n") == 1 && count(left_in(file), "important") == 0);
    CHECK(!vrx::log::flush(std::chrono::seconds(5)) && vrx::log::flush(std::chrono::seconds(5)));  // tells once
}

TEST("the file does not take lines that tell about others: these others count too") {
    Folder f;
    const fs::path file = f.path / "vrx.log";
    const auto lost = [&] {  // how many the log says since the last time
        static size_t at = 0;
        const std::string all = text_of(file);
        size_t sum = 0;
        for (at = at > all.size() ? 0 : at; (at = all.find("  log: ", at)) != std::string::npos; at++) sum += static_cast<size_t>(std::atoi(&all[at + 7]));
        at = all.size();
        return sum;
    };
    CHECK(vrx::log::open(f.name()));
    for (int k = 0; k < 501; k++) vrx::log::line("same");
    CHECK(vrx::log::flush(std::chrono::seconds(5)) && lost() == 0);  // one is there, 500 are only counted
    {
        const NoSpace none(file, 0);
        vrx::log::line("other");
        vrx::log::flush(std::chrono::seconds(5));
    }
    vrx::log::line("the end");
    CHECK(lost() == 501);
    {
        const Stop stop;
        for (int k = 0; k < 5; k++) vrx::log::line("same");  // here the counter is not a line yet
        const NoSpace none(file, 0);
        stop.over(), vrx::log::flush(std::chrono::seconds(5));
    }
    vrx::log::line("the end");
    CHECK(lost() == 5);
    {
        const Stop stop;
        for (int k = 0; k < 3000; k++) vrx::log::add("line %d", k);  // more than the queue holds
        const NoSpace none(file, 0);
        stop.over(), vrx::log::flush(std::chrono::seconds(5));
    }
    vrx::log::line("the end");
    CHECK(lost() == 3000);
    {
        const Stop stop;
        for (int k = 0; k < 5; k++) vrx::log::line("same");
        vrx::log::line("other");
        const NoSpace none(file, 2 * 33 + 40);  // "same" and the counter fit, "other" does not
        stop.over(), vrx::log::flush(std::chrono::seconds(5));
    }
    vrx::log::line("the end");
    CHECK(lost() == 1 && count(left_in(file), "  ... and 4 more of the same\n") == 1);
}

TEST("the next file cannot be opened: later the log goes on and says how many lines there were") {
    Folder f;
    const fs::path file = f.path / "vrx.log";
    CHECK(vrx::log::open(f.name(), 2000));
    vrx::log::line("before");
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
    fs::remove_all(f.path);
    std::ofstream(f.path) << "in the way";  // the folder cannot be made either
    for (int k = 0; k < 100; k++) vrx::log::add("a line that makes the file full, number %d", k);
    CHECK(!vrx::log::flush(std::chrono::seconds(5)));
    fs::remove(f.path);
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));  // it does not try more often than once a second
    vrx::log::line("after");
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
    const std::string all = text_of(file);
    CHECK(count(all, " lines lost, the file did not take them\n") == 1 && all.ends_with("  after\n") && count(all, "\n") == 3);
}

// Instead of vrx.log there is a pipe. It opens only when somebody reads it, and when it is full, it takes nothing until it is
// read: a disk that keeps the log waiting for as long as we want
class SlowFile {
public:
    explicit SlowFile(const fs::path &folder) : path_(folder / "vrx.log") {
        fs::remove(path_);
        fs::create_directories(folder / "vrx.1.log" / "taken");  // renaming fails, so the log opens what is there
        CHECK(mkfifo(path_.c_str(), 0600) == 0);
    }
    ~SlowFile() { ::close(out_); }
    void open() { out_ = ::open(path_.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC); }
    // Until this is there, so many times
    bool gets(const std::string &what, size_t times = 1) {
        char some[4096];
        for (const auto from = std::chrono::steady_clock::now(); count(text, what) < times && passed(from) < 3000;) {
            if (const ssize_t n = ::read(out_, some, sizeof some); n > 0) text.append(some, static_cast<size_t>(n)), text.erase(std::remove(text.begin(), text.end(), '\0'), text.end());
            else std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return count(text, what) >= times;
    }
    // A line that waits for this long
    bool late(const char *line, int ms) {
        const int in = ::open(path_.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        for (const char zeros[512] = ""; ::write(in, zeros, sizeof zeros) > 0;) {}
        while (::write(in, "", 1) > 0) {}
        ::close(in);
        given = false;
        const auto to = vrx::log::raw::take(std::strlen(line) + 1, "", [](const char *, const char *data, std::string &out) { out = data, given = true; }, false);
        std::strcpy(to.data, line), vrx::log::raw::give(to);
        while (!given) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        return gets(std::string("  ") + line + "\n");
    }
    std::string text;

private:
    static inline std::atomic<bool> given;
    const fs::path path_;
    int out_ = -1;
};

TEST("the disk is slow: the log says so itself, at once, and then not more often than once a minute") {
    Folder f;
    CHECK(vrx::log::open(f.name(), 2000));
    vrx::log::line("before");
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
    {
        SlowFile disk(f.path);
        vrx::log::line(std::string(2000, 'x'));  // the next file is needed
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        disk.open();
        CHECK(disk.gets("  log: slow disk: 1 wait over 200 ms, the longest ") && disk.gets(" ms at "));  // nobody asked for it
        vrx::log::line("soon");
        CHECK(disk.gets("  soon\n"));
        const auto longest = [&](const char *note) { return std::atoi(&disk.text[disk.text.find("longest ", disk.text.find(note)) + 8]); };
        CHECK(longest("1 wait ") > 200 && longest("1 wait ") < 3000 && disk.text.find("xxx\n") < disk.text.find("1 wait "));
        CHECK(disk.late("second", 300) && disk.late("third", 1000) && disk.late("fourth", 300));
        vrx::log::line("fifth");
        CHECK(disk.gets("  fifth\n") && count(disk.text, "slow disk") == 1);
        vrx::log::finish();
        CHECK(disk.gets("  core: stopped\n") && disk.gets("  log: slow disk: 3 waits over 200 ms, the longest "));
        CHECK(disk.text.find("3 waits ") < disk.text.find("core: stopped") && longest("3 waits ") > 800);
        const auto ms = [&](size_t at) {  // 12:30:45.678
            return ((std::atoi(&disk.text[at]) * 60 + std::atoi(&disk.text[at + 3])) * 60 + std::atoi(&disk.text[at + 6])) * 1000 + std::atoi(&disk.text[at + 9]);
        };
        const size_t began = disk.text.find(" ms at ", disk.text.find("3 waits ")) + 7;
        const int after = (ms(began) - ms(disk.text.find("  third\n") - 12) + 86'400'000) % 86'400'000;
        CHECK(after < 700 && disk.text[began + 12] == '\n');  // when it began, not when it was over
        CHECK(disk.late("sixth", 300));
        vrx::log::close();
        CHECK(disk.gets("  log: slow disk: 1 wait over 200 ms, the longest ", 2) && count(disk.text, "slow disk") == 3);
        disk.text.erase(0, disk.text.find("  sixth\n"));
        CHECK(longest("1 wait ") > 200 && longest("1 wait ") < 800);  // since the previous note
    }
    // Another log: what was there before does not matter. And the ordinary waiting of an ordinary disk is nothing to tell about
    fs::remove_all(f.path);
    CHECK(vrx::log::open(f.name(), 2000));
    vrx::log::line("before");
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
    {
        SlowFile disk(f.path);
        vrx::log::line(std::string(2000, 'x'));
        disk.open();
        CHECK(disk.gets("xxx\n"));
        const auto from = std::chrono::steady_clock::now();
        CHECK(disk.late("a little late", 50));
        const double most = passed(from);
        vrx::log::line("next");
        CHECK(disk.gets("  next\n") && (most > 200 || count(disk.text, "slow disk") == 0));
        CHECK(disk.late("late", 300) && disk.gets("  log: slow disk: 1 wait over 200 ms, the longest "));  // the minute of the previous one is not for us
        vrx::log::close();
    }
}

TEST("there is no file: every line of a text counts, and the driver's details are kept and forgotten as always") {
    const auto wait = [] { std::thread([] { vrx::log::flush(std::chrono::seconds(5)); }).join(); };  // not ours: ours comes at the end
    Folder f;
    const fs::path file = f.path / "vrx.log";
    CHECK(vrx::log::open(f.name(), 1000));
    vrx::log::line("before");
    vrx::log::raw::send(true, "devourer [I] the first adapter\n");
    CHECK(vrx::log::flush(std::chrono::seconds(5)));
    fs::remove_all(f.path);
    std::ofstream(f.path) << "in the way";
    vrx::log::line(std::string(1000, 'x'));  // the next file is needed
    wait();
    vrx::log::line("one\ntwo\n\nthree\nfour");
    vrx::log::raw::send(true, "\x01-\n");  // details(false), but not through the pipe: it opened well
    vrx::log::raw::send(true, "devourer [I] the second adapter\n");
    wait();
    fs::remove(f.path);
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    std::thread([] {
        vrx::log::line("after");
        vrx::log::raw::send(true, "\x01+\n");  // details(true): it did not
        CHECK(vrx::log::flush(std::chrono::seconds(5)));
    }).join();
    const std::string all = left_in(file);
    CHECK(count(all, "  log: 5 lines lost, the file did not take them\n") == 1 && count(all, "  after\n") == 1);
    CHECK(count(all, "details: the last 1:\n") == 1 && count(all, "the second adapter\n") == 1 && count(all, "the first adapter") == 0);
    CHECK(!vrx::log::flush(std::chrono::seconds(5)));  // although everyone else's line is there
}
#endif

TEST("saving: the last lines are there, and a failure leaves the user's previous file as it was") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    std::fprintf(vrx_driver_log(), "stream: bank 9 dropped (1 this run): lost in an overrun\nstream: stray bank 1\nreceiver: ready\n");
    CHECK(appears(f.path / "vrx.log", "receiver: ready\n"));
    for (int k = 0; k < 4; k++) vrx::log::line("again");
    lose();
    vrx::log::tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::thread([] { vrx::platform::set_priority(vrx::platform::Priority::High), vrx::log::add("urgent"); }).join();  // wakes nobody
    const fs::path file = f.path / "report.txt";
    const std::string to = f.name(u8"report.txt");
    CHECK(vrx::log::save(to, "about") && count(left_in(file), "  urgent\n") == 1 && count(left_in(file), "  stream: lost 2 banks in 2 runs: broken 2, stray packets 1, since ") == 1);
    for (int k = 0; k < 4; k++) vrx::log::line("once more");
    CHECK(vrx::log::save(to, "about") && left_in(file).ends_with("  ... and 3 more of the same\n"));
    lose();
    CHECK(vrx::log::save(to, "about"));
    const std::string good = left_in(file);
    CHECK(count(good, "  ... and 3 more of the same\n") == 2 && count(good, "stream: lost 1 bank in 1 run") == 1 && good.rfind("  stream: lost") > good.rfind("more of the same"));

    fs::create_directories(f.path / "report.txt.part" / "taken");  // the new one cannot be made
    CHECK(!vrx::log::save(to, "other") && left_in(file) == good);
    fs::create_directories(f.path / "folder" / "taken");  // cannot be put in its place
    CHECK(!vrx::log::save(f.name(u8"folder"), "other") && !fs::exists(f.path / "folder.part"));
    // vrx-log hangs with the file in its hands
    bad_line(very_long_time);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const auto from = std::chrono::steady_clock::now();
    CHECK(!vrx::log::save(f.name(u8"late.txt"), "x") && passed(from) < 1400);
}

TEST("the disk is slower than the lines come: saving and a new start do not wait for a pause in them") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    vrx::log::begin("0.1.0");
    const SlowDisk slow;
    // Usually one line passes meanwhile. Whoever only waits lets hundreds of them by
    const auto soon = [&](const auto &what) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));  // vrx-log is at work again
        const int before = slow.lines;
        return what() && slow.lines - before < 30;
    };
    CHECK(soon([&] { return vrx::log::save(f.name(u8"report.txt"), "about"); }));
    CHECK(soon([] { return vrx::log::begin("0.1.0"), true; }));
    CHECK(soon([&] { return vrx::log::open(f.name()); }));
    CHECK(soon([] { return vrx::log::close(), true; }));
}

TEST("what is written is in the file at once, without anyone asking for it") {
    Folder f;
    const fs::path file = f.path / "vrx.log";
    CHECK(vrx::log::open(f.name()));
    vrx::log::begin("0.1.0");
    CHECK(left_in(file).ends_with("core: started\n"));
    vrx::log::finish();
    CHECK(left_in(file).ends_with("core: stopped\n"));
    // A line comes at the very moment when vrx-log has looked at the queue and is falling asleep. flush(0) wakes nobody
    const auto taken = [] {
        for (const auto from = std::chrono::steady_clock::now(); passed(from) < 2000;)
            if (vrx::log::flush(std::chrono::milliseconds(0))) return true;
        return false;
    };
    bool good = true;
    const auto began = std::chrono::steady_clock::now();
    for (int k = 0; k < 10'000 && passed(began) < 1000 && good; k++) {
        vrx::log::add("first %d", k);
        good = taken();
        for (const auto from = std::chrono::steady_clock::now(); std::chrono::steady_clock::now() - from < std::chrono::nanoseconds(k % 100 * 10);) {}
        vrx::log::add("second %d", k);
        good = good && taken();
    }
    CHECK(good);
    // flush() answers for the file and not for the queue: a lot of text takes a while to write
    const std::string big(4000, 'x');
    for (int k = 0; k < 10; k++) {
        for (int n = 0; n < 500; n++) vrx::log::add("%d %d %s", k, n, big.c_str());
        vrx::log::add("end %d", k);
        CHECK(vrx::log::flush(std::chrono::seconds(5)) && left_in(file).ends_with("  end " + std::to_string(k) + "\n"));
    }
}

TEST("identical lines in a row: one, and how many there were") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    for (int k = 0; k < 1000; k++) vrx::log::line("stream: too late");
    vrx::log::line("signal: PAL");
    vrx::log::line("stream: too late");
    const std::string text = text_of(f.path / "vrx.log");
    CHECK(count(text, "too late\n") == 2 && count(text, "... and 999 more of the same\n") == 1 && count(text, "\n") == 4);
    for (int k = 0; k < 5; k++) vrx::log::line("stream: too late");
    vrx::log::close();
    CHECK(text_of(f.path / "vrx.log").ends_with("... and 5 more of the same\n"));
    CHECK(vrx::log::open(f.name()));
    vrx::log::line("stream: too late");  // a new beginning
    CHECK(count(text_of(f.path / "vrx.log"), "too late\n") == 3);
}

TEST("the log is opened again: what was waiting in memory goes to the previous file") {
    Folder f;
    CHECK(vrx::log::open(f.name(u8"one")));
    for (int k = 0; k < 6; k++) vrx::log::line("again");
    CHECK(vrx::log::open(f.name(u8"two")));
    CHECK(text_of(f.path / "one" / "vrx.log").ends_with("  ... and 5 more of the same\n") && text_of(f.path / "two" / "vrx.log").empty());
}

TEST("the same line twice: both whole, each with its own time") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    vrx::log::line("adapter: restarting");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    vrx::log::line("adapter: restarting");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    vrx::log::line("adapter: running");
    const std::string text = text_of(f.path / "vrx.log");
    CHECK(count(text, "  adapter: restarting\n") == 2 && count(text, "more of the same") == 0 && count(text, "\n") == 3);
    const std::string first = text.substr(0, 23), second = text.substr(text.find('\n') + 1, 23), third = text.substr(text.rfind('\n', text.size() - 2) + 1, 23);
    CHECK(first < second && second < third);
}

TEST("start and end of work: the next run says the previous one did not finish") {
    const char *const lost = "the previous run did not finish";
    Folder f;
    const auto run = [&](bool whole) {
        CHECK(vrx::log::open(f.name(), 20'000));
        vrx::log::begin("VRX 0.1.0 (fcae7c9)\nSystem: test");
        if (whole) vrx::log::finish();
        vrx::log::line("setup: ready");  // after the core ends the window still writes
        vrx::log::close();
        return count(text_of(f.path / "vrx.log"), lost);
    };
    CHECK(run(true) == 0 && run(true) == 0 && run(false) == 0);
    CHECK(run(true) == 1 && run(false) == 1);  // once about each
    CHECK(count(text_of(f.path / "vrx.log"), "core: started\n") == 5);
    // Under a line of dashes what is running comes first at every start, also before the words about the previous run
    std::string all;
    std::istringstream lines(text_of(f.path / "vrx.log"));
    for (std::string one; std::getline(lines, one);) all += (one == kLine ? one : one.substr(25)) + "\n";
    const std::string about = kLine + "\nVRX 0.1.0 (fcae7c9)\nSystem: test\n", ready = "setup: ready\n";
    CHECK(all.starts_with(about + "core: started\ncore: stopped\n" + ready + about + "core: started\n"));
    CHECK(count(all, (ready + about + "core: the previous run did not finish").c_str()) == 1 && count(all, about.c_str()) == 5);
    // The start is already in the previous file
    CHECK(vrx::log::open(f.name(), 20'000));
    vrx::log::begin("0.1.0");
    for (int k = 0; !fs::exists(f.path / "vrx.1.log"); k++) vrx::log::add("line %d", k), vrx::log::flush(std::chrono::seconds(5));
    vrx::log::close();
    CHECK(count(text_of(f.path / "vrx.log"), "core: started") == 0);
    CHECK(run(true) == 1);
    // It is in neither: a very long run
    CHECK(vrx::log::open(f.name(), 2000));
    vrx::log::begin("0.1.0");
    for (int k = 0; k < 200; k++) vrx::log::add("line %d", k);
    vrx::log::close();
    CHECK(count(text_of(f.path / "vrx.1.log") + text_of(f.path / "vrx.log"), "core: started") == 0);
    CHECK(run(true) == 1);
    // The last line is cut: there was no space for it
    std::ofstream(f.path / "vrx.log", std::ios::app) << "2026-01-01 00:00:00.000  core: st";
    CHECK(vrx::log::open(f.name(), 20'000));
    vrx::log::line("qt: early");  // another thread, before begin()
    vrx::log::close();
    CHECK(count(text_of(f.path / "vrx.log"), "  core: st\n") == 1 && text_of(f.path / "vrx.log").ends_with("  qt: early\n"));
    CHECK(run(true) == 1);  // that one was about the run before
    // The process was killed when the file had just been changed: there is nothing in the new one yet
    std::ofstream(f.path / "vrx.1.log") << "2026-01-01 00:00:00.000  a line of a very long run\n";
    std::ofstream(f.path / "vrx.log") << "";
    CHECK(run(true) == 1);
    CHECK(run(true) == 1);  // and only once
    fs::remove_all(f.path);
    CHECK(run(false) == 0);  // the very first one
}

TEST("the line above a start is in the same file as the version, and it separates a saved log from the words above it") {
    Folder f;
    const auto now = [&] { return text_of(f.path / "vrx.log"); };
    const auto saved = [&] {
        CHECK(vrx::log::save(f.name(u8"saved.txt"), "VRX 0.1.0\nstutters: none"));
        return text_of(f.path / "saved.txt");
    };
    // There is room for the line in the full file, and for the version there is not
    const int64_t limit = 3000;
    for (size_t room = 10; room < 200; room += 10) {
        fs::create_directories(f.path);
        std::ofstream(f.path / "vrx.log", std::ios::binary) << std::string(static_cast<size_t>(limit) - room - 1, 'x') << "\n";
        CHECK(vrx::log::open(f.name(), limit));
        vrx::log::begin("VRX 0.1.0");
        CHECK(count(now(), (kLine + "\n").c_str()) == 1 && now().find("  VRX 0.1.0\n") == now().find(kLine + "\n") + kLine.size() + 1 + 23);
        vrx::log::close();
        fs::remove_all(f.path);
    }
    CHECK(vrx::log::open(f.name(), limit));
    vrx::log::begin("VRX 0.1.0");
    vrx::log::line("a line");
    std::string all = saved();
    CHECK(all.starts_with("VRX 0.1.0\nstutters: none\n" + kLine + "\n2") && count(all, kLine.c_str()) == 1);
    // A long run: its start is not in the files any more
    many_lines(300, "line %d");
    CHECK(count(now(), kLine.c_str()) == 0);
    all = saved();
    CHECK(all.starts_with("VRX 0.1.0\nstutters: none\n" + kLine + "\n2") && count(all, kLine.c_str()) == 1);
}

TEST("a line is the same as printf would make it, whatever its length") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    const std::string big(5000, 'x'), name = "R1";
    enum Kind : uint8_t { kSome = 7 };
    vrx::log::add("numbers: %d %u %lld %llu %zu %x %5.1f %.0f %c %%", -1, 4'000'000'000u, -(1LL << 40), ~0ull, sizeof big, 0xbeefu, 2.25f, 3.5, 'z');
    vrx::log::add("texts: %s, %s, %d, %s", name.c_str(), static_cast<const char *>(nullptr), kSome, "end");
    vrx::log::add("error: %s", vrx::log::Error{ENOENT});
    vrx::log::add("long: %s, end", big.c_str());
    vrx::log::add("no arguments");
    vrx::log::line("ready: 100 % " + big);
    char expected[200];
    std::snprintf(expected, sizeof expected, "numbers: %d %u %lld %llu %zu %x %5.1f %.0f %c %%\n", -1, 4'000'000'000u, -(1LL << 40), ~0ull, sizeof big, 0xbeefu, 2.25, 3.5, 'z');
    const std::string text = text_of(f.path / "vrx.log");
    for (const std::string &one : {std::string(expected), std::string("texts: R1, (null), 7, end\n"), "error: " + vrx::platform::error_text(ENOENT) + "\n",
                                   "long: " + big + ", end\n", std::string("  no arguments\n"), "ready: 100 % " + big + "\n"})
        CHECK(count(text, one) == 1);
    CHECK(count(text, "\n") == 6);
}

template <size_t N>
struct Text {
    char all[N];
    consteval Text(const char (&text)[N]) {
        for (size_t k = 0; k < N; k++) all[k] = text[k];
    }
};
template <Text kText, class... A>
concept Fits = requires { typename std::bool_constant<(vrx::log::Format<A...>(kText.all), true)>; };
static_assert(Fits<"%d %s %5.1f %%", int, const char *, float> && Fits<"%llu", unsigned long long> && Fits<"%s", vrx::log::Error> && Fits<"text">);
static_assert(!Fits<"%d"> && !Fits<"%d", int, int> && !Fits<"text", int> && !Fits<"100 %">);                       // the number of arguments
static_assert(!Fits<"%s", int> && !Fits<"%d", const char *> && !Fits<"%d", double> && !Fits<"%f", int>);           // their type
static_assert(!Fits<"%ls", const char *> && !Fits<"%llld", long long> && !Fits<"%lzu", size_t> && !Fits<"%lc", int> && Fits<"%c", char>);
static_assert(!Fits<"%llf", double> && !Fits<"%zf", double> && Fits<"%.3f", double>);
static_assert(!Fits<"%d", long long> && !Fits<"%lld", int> && !Fits<"%d", vrx::log::Error> && !Fits<"%*d", int>);  // their size

TEST("a text of several lines: each has its own time, empty ones and spaces at the end disappear") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    vrx::log::line("first \r\n\n  \n  second\t\n");
    const std::string text = text_of(f.path / "vrx.log");
    CHECK(count(text, "\n") == 2 && count(text, "  first\n") == 1 && count(text, "    second\n") == 1 && text[text.find('\n') + 1] == '2');
}

TEST("vrx-log is busy: nobody waits, the time in the log is that of the event, the driver's lines are not lost") {
    Folder f;
    const fs::path file = f.path / "vrx.log";
    CHECK(vrx::log::open(f.name()));
    std::fprintf(vrx_driver_log(), "receiver: ready\n");
    CHECK(appears(file, "receiver: ready\n"));
    bad_line(long_time);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const auto from = std::chrono::steady_clock::now();
    std::fprintf(vrx_driver_log(), "receiver: early\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    for (int k = 0; k < 3000; k++) vrx::log::add("line %d", k);
    CHECK(!vrx::log::flush(std::chrono::milliseconds(50)));
    std::fprintf(vrx_driver_log(), "receiver: no room\n");
    const double took = passed(from);
    if (took >= 400) std::printf("  %.0f ms\n", took);
    CHECK(took < 400);
    CHECK(appears(file, "receiver: no room\n"));
    const std::string text = text_of(file);
    CHECK(count(text, "  line ") >= 1000 && count(text, "  line ") < 1024 && count(text, " lines lost, the queue was full\n") == 1);
    const auto ms = [&](const char *what) {  // of the minute
        const size_t at = text.rfind('\n', text.find(what)) + 1;
        return std::atoi(&text[at + 17]) * 1000 + std::atoi(&text[at + 20]);
    };
    const auto after = [&](const char *what) { return (ms("lines lost") - ms(what) + 60'000) % 60'000; };  // that one is written when vrx-log is free again
    CHECK(after("line 5\n") > 300 && after("receiver: early") > 300);
}

TEST("nobody waits for the log: a full queue loses lines and tells how many") {
    Folder f;
    vrx::log::add("before the log is open");
    CHECK(vrx::log::open(f.name()));
    for (int k = 0; k < 20'000; k++) vrx::log::add("line %d", k);
    std::string text = text_of(f.path / "vrx.log");
    vrx::log::add("after");  // the loss is told together with the next lines, if there was no time before
    text = text_of(f.path / "vrx.log");
    size_t lost = 0;
    for (size_t at = 0; (at = text.find("  log: ", at)) != std::string::npos; at++) lost += static_cast<size_t>(std::atoi(&text[at + 7]));
    CHECK(count(text, "  line ") + lost == 20'000 && count(text, "  line ") >= 1024);
    vrx::log::close();
    vrx::log::add("after the log is closed");
    CHECK(vrx::log::open(f.name()));
    text = text_of(f.path / "vrx.log");
    CHECK(count(text, "before the log") == 0 && count(text, "log is closed") == 0 && count(text, "  after\n") == 1);
}

TEST("the queue is full just before the end: flush() tells that the line is not there, and the last line waits for a place") {
    const auto fill = [] {
        std::thread([] {  // the loss is not ours
            for (int k = 0; k < 1024; k++) vrx::log::add("line %d", k);
        }).join();
    };
    Folder f;
    CHECK(vrx::log::open(f.name()));
    vrx::log::begin("0.1.0");
    {
        const Stop stop;
        fill();
        CHECK(!vrx::log::flush(std::chrono::milliseconds(0)));  // no time
        stop.over();
        CHECK(vrx::log::flush(std::chrono::seconds(5)));  // others lost their lines, not we
    }
    {
        const Stop stop;
        fill();
        vrx::log::line("important");
        CHECK(!vrx::log::flush(std::chrono::milliseconds(0)));  // no time, so the next one has to tell
        stop.over();
        CHECK(!vrx::log::flush(std::chrono::seconds(5)) && vrx::log::flush(std::chrono::seconds(5)));  // tells once
        CHECK(count(text_of(f.path / "vrx.log"), "important") == 0);
    }
    {
        const Stop stop;
        fill();
        std::thread later([&] { std::this_thread::sleep_for(std::chrono::milliseconds(20)), stop.over(); });
        vrx::log::finish();
        later.join();
        CHECK(count(text_of(f.path / "vrx.log"), "core: stopped\n") == 1);
    }
    {
        const Stop stop;
        fill();
        const auto from = std::chrono::steady_clock::now();
        vrx::log::finish();  // it does not wait forever
        CHECK(passed(from) >= 200 && passed(from) < 1000);
    }
    CHECK(count(text_of(f.path / "vrx.log"), "core: stopped\n") == 1);
    vrx::log::close();
}

#ifndef _WIN32
TEST("a thread that ends does not leave its signal stack behind: the memory under it is already free") {
    static std::atomic<int> left{0};
    std::thread([] {
        stack_t now{};
        if (sigaltstack(nullptr, &now) != 0 || !(now.ss_flags & SS_DISABLE)) return;  // someone else's, as on Android
        struct Last {
            ~Last() {
                stack_t now{};
                left = sigaltstack(nullptr, &now) != 0 || !(now.ss_flags & SS_DISABLE);
            }
        };
        thread_local const Last last;  // made before the stack, so it goes after it
        (void)last;
        vrx::platform::prepare_for_crash();
        CHECK(sigaltstack(nullptr, &now) == 0 && !(now.ss_flags & SS_DISABLE) && now.ss_size >= 131072);
    }).join();
    CHECK(left == 0);
}
#endif

TEST("an urgent thread wakes nobody while there are ticks: its line waits for the next one or for someone else's") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    const auto now = [&] {  // without flush()
        std::string all;
        vrx::platform::read_file(f.name(u8"vrx.log"), all);
        return all;
    };
    const auto urgent = [](const char *what) {
        std::thread([what] {
            vrx::platform::name_thread("vrx-demod", vrx::platform::Priority::High);
            CHECK(vrx::platform::urgent());
            vrx::log::add("urgent: %s", what);
        }).join();
    };
    const auto appears = [&](const char *what) {
        for (int k = 0; k < 750 && count(now(), what) == 0; k++) std::this_thread::sleep_for(std::chrono::milliseconds(4));
        return count(now(), what) == 1;
    };
    CHECK(!vrx::platform::urgent());
    const auto ticked = std::chrono::steady_clock::now();
    vrx::log::tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(30));  // vrx-log has fallen asleep
    urgent("first");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const bool waits = count(now(), "first") == 0;
    CHECK(waits || passed(ticked) > 140);  // more if the computer is busy
    vrx::log::tick();
    CHECK(appears("urgent: first\n"));
    urgent("second");
    vrx::log::add("usual");
    CHECK(appears("usual\n") && now().find("second") < now().find("usual"));
    // A long burst does not wait for the tick
    vrx::log::tick();
    std::thread([] {
        vrx::platform::set_priority(vrx::platform::Priority::High);
        for (int k = 0; k < 700; k++) vrx::log::add("burst %d.", k);
    }).join();
    CHECK(appears("burst 500.\n"));
    vrx::log::tick();
    CHECK(appears("burst 699.\n"));
    // flush() while an urgent thread is halfway through its line
    std::thread([&] {
        vrx::platform::set_priority(vrx::platform::Priority::High);
        const auto place = vrx::log::raw::take(0, "halfway", vrx::log::raw::print<>, false);
        bool good = false;
        double took = 0;
        std::thread waits([&] {
            const auto from = std::chrono::steady_clock::now();
            good = vrx::log::flush(std::chrono::seconds(4)), took = passed(from);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        vrx::log::tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        vrx::log::raw::give(place);
        waits.join();
        CHECK(good && took < 1000);
        vrx::platform::set_priority(vrx::platform::Priority::Normal);
        CHECK(!vrx::platform::urgent());
    }).join();
    // The ticks end: what has come since the last one is not forgotten, and later lines do not wait for them
    vrx::log::tick();
    urgent("third");
    vrx::log::tick(true);
    CHECK(appears("urgent: third\n"));
    urgent("fourth");
    CHECK(appears("urgent: fourth\n"));
    // Whoever ticks is stuck
    vrx::log::tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    urgent("fifth");
    CHECK(appears("urgent: fifth\n"));
    // It is stuck since just now, the line still counts on it, and there is nothing after the line. Before that nobody ticked at all
    vrx::log::tick(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    vrx::log::tick();
    urgent("sixth");
    CHECK(appears("urgent: sixth\n"));
    vrx::log::tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    vrx::log::tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    urgent("seventh");
    CHECK(appears("urgent: seventh\n"));
}

TEST("whoever has to wake vrx-log does it at once: the clock would do it too, but only 150 ms after the last tick") {
    using namespace std::chrono_literals;
    Folder f;
    CHECK(vrx::log::open(f.name()));
    const auto urgent = [](auto &&what) { std::thread([&] { vrx::platform::set_priority(vrx::platform::Priority::High), what(); }).join(); };
    // Is the line usually in the file by then? The middle one of five: the computer may be busy
    const auto within = [&](double most, const char *name, auto &&act) {
        double all[5];
        for (int k = 0; k < 5; k++) {
            vrx::log::tick();
            std::this_thread::sleep_for(20ms);  // vrx-log has fallen asleep until the promised tick
            const std::string line = name + (" " + std::to_string(k)) + ".";
            act(line.c_str());
            const auto from = std::chrono::steady_clock::now();
            CHECK(appears(f.path / "vrx.log", line));
            all[k] = passed(from);
        }
        std::sort(all, all + 5);
        if (all[2] >= most) std::printf("  %s: %.0f ms\n", name, all[2]);
        return all[2] < most;
    };
    CHECK(within(90, "tick", [&](const char *line) { urgent([&] { vrx::log::add("%s", line); }), vrx::log::tick(); }));
    CHECK(within(90, "last tick", [&](const char *line) { urgent([&] { vrx::log::add("%s", line); }), vrx::log::tick(true); }));
    CHECK(within(90, "half of the queue", [&](const char *line) {
        urgent([&] {
            for (int k = 0; k < 600; k++) vrx::log::add("%s", k ? "more" : line);
        });
    }));
    double waited[5];  // flush() itself: Android gives it 50 ms
    int k = 0;
    CHECK(within(90, "flush", [&](const char *line) {
        urgent([&] { vrx::log::add("%s", line); });
        const auto from = std::chrono::steady_clock::now();
        CHECK(vrx::log::flush(5s));
        waited[k++] = passed(from);
    }));
    std::sort(waited, waited + 5);
    CHECK(waited[2] < 50);
    k = 0;
    CHECK(within(90, "flush, halfway", [&](const char *line) {  // it has rung already when the line is ready
        urgent([&] {
            const auto place = vrx::log::raw::take(std::strlen(line), nullptr, nullptr, false);
            std::memcpy(place.data, line, std::strlen(line));
            std::thread waits([&] {
                CHECK(vrx::log::flush(5s));
            });
            std::this_thread::sleep_for(20ms);
            vrx::log::tick();
            std::this_thread::sleep_for(5ms);
            const auto from = std::chrono::steady_clock::now();
            vrx::log::raw::give(place);
            waits.join();
            waited[k++] = passed(from);
        });
    }));
    std::sort(waited, waited + 5);
    CHECK(waited[2] < 90);
    // Nobody: only the clock is left, and it does not take long either
    CHECK(within(1000, "clock", [&](const char *line) { vrx::log::tick(), urgent([&] { vrx::log::add("%s", line); }); }));
}

// The crash has to happen in a separate process: this same program with the VRX_CRASH variable
namespace {
[[gnu::noinline]] int deeper(int k) {
    volatile char room[4096];
    room[k % 4096] = static_cast<char>(k);
    return k < 0 ? 0 : deeper(k + 1) + room[k % 4096];
}

// The check for undefined behavior would stop here before the signal comes
__attribute__((noinline, no_sanitize("undefined"))) void write_nowhere() {
    volatile int *volatile nowhere = nullptr;
    *nowhere = 1;
}

void fault(const char *, const char *, std::string &) { write_nowhere(); }
std::atomic<bool> falling{false};
void fault_together(const char *, const char *, std::string &) { falling = true, write_nowhere(); }

thread_local bool no_memory = false;

#ifdef __linux__
// The system refuses getppid() the way Android refuses calls that apps may not make
void forbidden() {
    sock_filter rules[] = {BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getppid, 0, 1),
                           BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)};
    const sock_fprog all{std::size(rules), rules};
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &all) == 0) syscall(SYS_getppid);
    std::exit(1);  // it goes on: the handler has to end the program
}

// The system gives no threads, so there is no vrx-log. Only here, in a new process: in the others it is already there
void without_threads(const fs::path &folder, bool fault) {
    rlimit usual{};
    getrlimit(RLIMIT_NPROC, &usual);
    const rlimit none{0, usual.rlim_max};
    setrlimit(RLIMIT_NPROC, &none);
    const fs::path file = folder / "vrx.log", next = folder / "next";
    CHECK(vrx::log::open(folder.string()));
    vrx::log::begin("0.1.0");
    CHECK(left_in(file).ends_with("  core: started\n"));
    vrx::log::watch_crashes();
    vrx::log::add("does not start: %s", "no threads");
    CHECK(left_in(file).ends_with("  does not start: no threads\n"));  // without flush() too
    if (fault) write_nowhere();
    CHECK(vrx::log::flush(std::chrono::seconds(1)));
    CHECK(vrx::log::save((folder / "report").string(), "about") && left_in(folder / "report").ends_with("  does not start: no threads\n"));
    vrx::platform::set_priority(vrx::platform::Priority::High);
    vrx::log::tick();
    vrx::log::line("urgent");
    vrx::log::tick();
    CHECK(left_in(file).ends_with("  urgent\n"));
    vrx::log::finish();
    CHECK(left_in(file).ends_with("  core: stopped\n"));
    // Now there are threads, and a new start has everything as usual
    setrlimit(RLIMIT_NPROC, &usual);
    CHECK(vrx::log::open(next.string()));
    std::thread([&] {
        vrx::log::line("from now on vrx-log writes");
        CHECK(appears(next / "vrx.log", "  from now on vrx-log writes\n"));
        const auto from = std::chrono::steady_clock::now();
        bad_line(long_time);  // and nobody waits for it
        CHECK(passed(from) < 300);
    }).join();
    std::fflush(stdout);
    std::_Exit(check::failures ? 43 : 42);
}
#endif

const bool crashed = [] {
    const char *const how = std::getenv("VRX_CRASH"), *const where = std::getenv("VRX_CRASH_LOG");
    if (!how || !where) return false;
#ifdef _WIN32
    // Without the Windows error report: it takes seconds and stays in the system
    _set_abort_behavior(0, _CALL_REPORTFAULT | _WRITE_ABORT_MSG);
    static LPTOP_LEVEL_EXCEPTION_FILTER usual = SetUnhandledExceptionFilter([](EXCEPTION_POINTERS *info) -> LONG {
        if ((info->ExceptionRecord->ExceptionCode & 0x20ffffff) != 0x20474343) TerminateProcess(GetCurrentProcess(), 3);
        return usual(info);  // a C++ exception: std::terminate follows
    });
#else
    for (const int one : {SIGSEGV, SIGBUS, SIGTRAP, SIGFPE, SIGILL}) std::signal(one, SIG_DFL);  // the checks of tests/sanitize.py would end it their own way
#endif
#ifdef __linux__
    prctl(PR_SET_DUMPABLE, 0);  // likewise: Ubuntu's report takes two seconds
#endif
#ifdef __linux__
    if (std::strncmp(how, "no threads", 10) == 0) without_threads(where, std::strcmp(how, "no threads, fault") == 0);
#endif
#ifndef _WIN32
    if (std::strcmp(how, "late, own handler") == 0) {
        struct sigaction own{};
        own.sa_flags = SA_SIGINFO, own.sa_sigaction = [](int, siginfo_t *info, void *) { _exit(info->si_code == 8 ? 43 : 44); };
        sigaction(SIGSEGV, &own, nullptr);
    }
    if (std::strcmp(how, "own handler") == 0) std::signal(SIGSEGV, [](int) { _exit(42); });
    if (std::strcmp(how, "rotate later") == 0 || std::strcmp(how, "log and save") == 0) std::signal(SIGSEGV, [](int) { sleep(1), _exit(42); });  // Android's report takes time too
#endif
    vrx::log::open(where, std::strncmp(how, "rotate", 6) == 0 ? 500 : std::strncmp(how, "between", 7) == 0 ? 6000 : vrx::log::kFileBytes);
    vrx::log::begin("0.1.0");
    vrx::log::watch_crashes();
    vrx::log::watch_crashes();  // the core may be created more than once
    if (std::strcmp(how, "repeats") != 0 && std::strcmp(how, "no space") != 0) std::fprintf(vrx_driver_log(), "devourer [I] powering on\n");
    std::fprintf(vrx_driver_log(), "receiver: ready\n");
    for (int k = 0; k < 500 && count(text_of(fs::path(where) / "vrx.log"), "receiver: ready") == 0; k++) std::this_thread::sleep_for(std::chrono::milliseconds(4));
    std::thread([how = std::string(how)] {
        vrx::platform::name_thread("vrx-demod");
        if (how == "halfway") vrx::log::raw::take(8, "", fault, false);  // a thread that never finishes its line
        for (int k = 0; k < 100; k++) vrx::log::add("line %d.", k);  // they must not be lost
        if (how.starts_with("log")) {
            vrx::log::flush(std::chrono::seconds(5));
            if (how != "log") vrx::platform::set_priority(vrx::platform::Priority::High);  // vrx-log sees the line only when we crash
#ifndef _WIN32
            if (how == "log, slow and no files") {  // the process may not open any more of them: only the one that is open is left
                const rlimit none{0, 0};
                setrlimit(RLIMIT_NOFILE, &none);
            }
            if (how == "log, slow and no number") {  // under the number that the log knows there is another file, and it does not take anything
                struct stat ours{}, one{};
                stat((std::string(std::getenv("VRX_CRASH_LOG")) + "/vrx.log").c_str(), &ours);
                for (int k = 3; k < 256; k++)
                    if (fstat(k, &one) == 0 && one.st_ino == ours.st_ino && one.st_dev == ours.st_dev) dup2(::open("/dev/null", O_RDONLY), k);
            }
#endif
#ifdef _WIN32
            if (how == "log, slow and no heap") {  // another thread stopped inside malloc
                static std::atomic<bool> held{false};
                std::thread([] {
                    HeapLock(GetProcessHeap()), held = true;
                    Sleep(10'000), TerminateProcess(GetCurrentProcess(), 0);  // nobody else will end it if we hang too
                }).detach();
                while (!held) Sleep(1);
            }
#endif
            if (how == "log and save") {  // the queue is still full when we crash, and the window saves the log before the system has ended us
                const Stop stop;
                for (int k = 0; k < 5; k++) vrx::log::add("late %d", k);
                std::thread([to = std::string(std::getenv("VRX_CRASH_LOG")) + "/report"] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(20)), Stop::over();
                    std::this_thread::sleep_for(std::chrono::milliseconds(300)), vrx::log::save(to, "about");
                }).detach();
                write_nowhere();
            }
            bad_line(how.find("slow") != std::string::npos ? long_time : fault);
            if (how == "log") std::this_thread::sleep_for(std::chrono::seconds(5));
        }
#ifndef _WIN32
        if (how.starts_with("between")) {  // the full file is closed, and the next one is not open yet
            const fs::path folder = std::getenv("VRX_CRASH_LOG"), next = folder / "vrx.log";
            fs::remove_all(folder);
            std::ofstream(folder) << "in the way";
            for (int k = 0; k < 200; k++) vrx::log::add("another line, so that the file has to be changed: %d", k);
            vrx::log::flush(std::chrono::seconds(5));
            if (how == "between and back") {  // it can be opened again, and the usual second has not passed yet
                fs::remove(folder), fs::create_directories(folder);
                write_nowhere();
            }
            if (how == "between and late") {  // it can be opened only after the crash
                std::thread([folder] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                    fs::remove(folder), fs::create_directories(folder);
                }).detach();
                write_nowhere();
            }
            fs::remove(folder), fs::create_directories(folder);
            mkfifo(next.c_str(), 0600);  // vrx-log hangs in it: such a file opens only when somebody reads it
            // It hangs when nobody takes lines from the full queue for half a second
            for (int full = 0; full < 50; full++, std::this_thread::sleep_for(std::chrono::milliseconds(10))) {
                for (auto to = vrx::log::raw::take(0, "", long_time, false); to.data; to = vrx::log::raw::take(0, "", long_time, false)) vrx::log::raw::give(to), full = 0;
            }
            fs::remove(next);
        }
#endif
        if (how == "rotate later") {  // vrx-log goes on when the reason is already in the file, and the process has not ended yet
            vrx::log::flush(std::chrono::seconds(5));
            bad_line(long_time);
            for (int k = 0; k < 100; k++) vrx::log::add("another line, so that the file has to be changed: %d", k);
        }
        if (how == "rotate") {  // vrx-log spends most of its time renaming files
            std::thread([] {
                for (int k = 1;; k++) {
                    vrx::log::add("another line, so that the file has to be changed again and again: %d", k);
                    if (k % 200 == 0) vrx::log::flush(std::chrono::seconds(1));
                }
            }).detach();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (how.starts_with("together")) {  // vrx-log and we, a little later each time
            const std::chrono::nanoseconds later(std::atoi(&how[8]));
            bad_line(fault_together);
            while (!falling) {}
            for (const auto from = std::chrono::steady_clock::now(); std::chrono::steady_clock::now() - from < later;) {}
        }
        if (how == "exception") throw std::runtime_error("no such band");
        if (how == "personal") throw std::runtime_error("cannot open /home/olena/x, mac 00:e0:4c:81:92:ab, " + std::string(300, 'x') + " end");
        if (how == "number") throw 1;
        if (how == "terminate") std::terminate();
        if (how == "two" || how == "log, slow and two") {  // at the same time
            std::atomic<int> ready{0};
            const auto both = [&] {
                for (ready++; ready < 2;) {}
                write_nowhere();
            };
            std::thread other(both);
            both();
        }
        if (how == "pending") lose();
        if (how == "busy") bad_line([](const char *, const char *, std::string &) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); });
#ifndef _WIN32
        if (how == "no space") {  // and then there is, but nothing more is written until we crash
            vrx::log::flush(std::chrono::seconds(5));
            const NoSpace none(fs::path(std::getenv("VRX_CRASH_LOG")) / "vrx.log", 30);  // half a line
            for (int k = 0; k < 3; k++) vrx::log::add("lost %d", k);
            vrx::log::flush(std::chrono::seconds(5));
        }
#endif
        if (how == "repeats") {
            for (int k = 0; k < 4; k++) vrx::log::line("again");
        }
        if (how == "text") vrx::log::add("%s", reinterpret_cast<const char *>(16));
        if (how == "abort") std::abort();
        if (how == "no memory") no_memory = true;                // and then a fault
        if (how == "no memory, abort") no_memory = true, std::abort();
        if (how == "stack") std::exit(deeper(0));
#ifndef _WIN32
        if (how == "sent") return void(raise(SIGSEGV));
        if (how == "waiting for the files") {  // while vrx-log lets us have them
            const Stop stop;
            std::thread([we = pthread_self()] {
                std::this_thread::sleep_for(std::chrono::milliseconds(20)), pthread_kill(we, SIGSEGV);
                std::this_thread::sleep_for(std::chrono::milliseconds(20)), Stop::over();
            }).detach();
            vrx::log::save(std::string(std::getenv("VRX_CRASH_LOG")) + "/report", "about");
        }
        if (how.starts_with("signal ")) return void(raise(std::atoi(&how[7])));
#ifdef __linux__
        if (how == "forbidden") forbidden();
        if (how == "memory module") {  // it found the damage before anyone used it
            siginfo_t info{};
            info.si_signo = SIGBUS, info.si_code = 5, info.si_addr = reinterpret_cast<void *>(0x7f0012345000);  // BUS_MCEERR_AO
            return void(syscall(SYS_rt_tgsigqueueinfo, getpid(), syscall(SYS_gettid), SIGBUS, &info));
        }
        if (how.starts_with("late")) {  // as Android tells about bad memory with tags: later, and the instruction does not repeat
            siginfo_t info{};
            info.si_signo = SIGSEGV, info.si_code = 8;  // SEGV_MTEAERR
            return void(syscall(SYS_rt_tgsigqueueinfo, getpid(), syscall(SYS_gettid), SIGSEGV, &info));
        }
#endif
#ifdef __x86_64__
        if (how == "wild") *reinterpret_cast<volatile int *>(0xdeadbeefdeadbee8) = 1;  // aligned, or the check for undefined behavior stops here
        if (how == "trap") __asm__ volatile("int3");
#elif defined(__aarch64__)
        if (how == "trap") __asm__ volatile("brk #0xf000");
#endif
#endif
        write_nowhere();
    }).join();
    std::_Exit(0);  // it did not crash. All the tests from the beginning are not needed here
}();

#ifndef _WIN32
std::string this_program() {
#ifdef __APPLE__
    char path[4096];
    uint32_t size = sizeof path;
    return _NSGetExecutablePath(path, &size) == 0 ? path : "";
#else
    return fs::read_symlink("/proc/self/exe").string();
#endif
}
#endif

// The signal that ended it, on Windows the exit code. 0: it did not crash
int crash(const char *how, const fs::path &folder) {
#ifdef _WIN32
    _putenv_s("VRX_CRASH", how), _putenv_s("VRX_CRASH_LOG", folder.string().c_str());
    const int code = std::system(("\"\"" + std::string(__argv[0]) + "\" 2>nul\"").c_str());
    _putenv_s("VRX_CRASH", "");
    return code;
#else
    setenv("VRX_CRASH", how, 1), setenv("VRX_CRASH_LOG", folder.c_str(), 1);
#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
    const char *const quiet = "";  // what they find in the child has to be seen
#else
    const char *const quiet = " 2>/dev/null";
#endif
    const int code = std::system(("exec '" + this_program() + "'" + quiet).c_str());
    unsetenv("VRX_CRASH");
    return WIFSIGNALED(code) ? WTERMSIG(code) : -WEXITSTATUS(code);  // below zero: ended in its own way
#endif
}
}  // namespace

void *operator new(size_t size) {
    if (no_memory) write_nowhere();
    if (void *p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
// Inlined, they make GCC warn that free() does not go with new
__attribute__((noinline)) void operator delete(void *p) noexcept { std::free(p); }
__attribute__((noinline)) void operator delete(void *p, size_t) noexcept { std::free(p); }

#ifdef _WIN32
constexpr const char *kAbort = "  crash: abort, thread", *kStack = "  crash: code c00000fd at ";
#else
constexpr const char *kAbort = "  crash: SIGABRT, thread", *kStack = "  crash: SIG";
#endif

TEST("crash: the reason, the thread and the driver details are already in the log") {
    (void)crashed;
    const fs::path folder = fs::temp_directory_path() / "vrx-crash-test";
    int ended = 0;
    const auto text = [&](const char *how) {
        fs::remove_all(folder);
        ended = crash(how, folder);
        const std::string all = text_of(folder / "vrx.log");
        // Everything that was said before, then the reason, once, and nothing after it
        const bool good = ended && count(all, "crash: ") == 1 && all.ends_with(", thread vrx-demod\n") && count(all, "  line ") == 100 &&
                          all.find("  line 99.\n") < all.find("devourer [I] powering on\n") && all.find("devourer [I]") < all.find("  crash: ");
        if (!good) std::printf("  %s, ended with %d:\n%s", how, ended, all.c_str());
        CHECK(good);
        return all;
    };
    const std::string thrown = text("exception");
    CHECK(thrown.ends_with("  crash: exception: no such band, thread vrx-demod\n"));
    CHECK(text("personal").ends_with("  crash: exception: cannot open /home/<user>/x, mac <hidden>, " + std::string(300, 'x') + " end, thread vrx-demod\n"));
    CHECK(text("number").ends_with("  crash: unknown exception, thread vrx-demod\n"));
    CHECK(text("terminate").ends_with("  crash: std::terminate, thread vrx-demod\n"));
    text("busy");  // vrx-log gets the time it needs
    CHECK(count(text("pending"), "stream: lost 1 bank in 1 run: broken 1, since ") == 1);
    fs::remove_all(folder);
    CHECK(crash("repeats", folder) != 0);  // without the driver's messages: before them the counter is written anyway
    const std::string again = text_of(folder / "vrx.log");
    CHECK(count(again, "... and 3 more of the same\n") == 1 && again.find("more of the same") < again.find("  crash: "));
    fs::remove_all(folder);
    CHECK(crash("two", folder) != 0);
    CHECK(count(text_of(folder / "vrx.log"), "crash: ") == 1);
    fs::remove_all(folder);
    crash("exception", folder);
    CHECK(vrx::log::open((folder).string()));
    vrx::log::begin("0.1.0");
    vrx::log::close();
    CHECK(count(text_of(folder / "vrx.log"), "the previous run did not finish") == 1);
    CHECK(text("text").find("crash: ") != std::string::npos);
    CHECK(text("abort").find(kAbort) != std::string::npos);
    CHECK(text("stack").find(kStack) != std::string::npos);
    CHECK(text("no memory, abort").find(kAbort) != std::string::npos);  // the handlers do not ask for any
    CHECK(text("no memory").find("  crash: ") != std::string::npos);
#ifndef _WIN32
    CHECK(text("fault").find(", address 0x0, thread") != std::string::npos);
    CHECK(ended == SIGSEGV || ended == SIGBUS);
    CHECK(text("sent").find("  crash: SIGSEGV, thread") != std::string::npos && ended == SIGSEGV);
    CHECK(text("number").find("  crash: unknown exception") != std::string::npos && ended == SIGABRT);  // so the system makes its report too
    for (const auto &[number, name] : {std::pair(SIGBUS, "SIGBUS"), {SIGILL, "SIGILL"}, {SIGFPE, "SIGFPE"}, {SIGTRAP, "SIGTRAP"}, {SIGABRT, "SIGABRT"}, {SIGSYS, "SIGSYS"}})
        CHECK(text(("signal " + std::to_string(number)).c_str()).find(std::string("  crash: ") + name + ", thread") != std::string::npos && ended == number);
    CHECK(text("waiting for the files").ends_with("  crash: SIGSEGV, thread vrx-demod\n"));  // vrx-log goes on without us
    CHECK(text("own handler").find("  crash: SIGSEGV, address 0x0") != std::string::npos && ended == -42);  // of the system, as on Android
    CHECK(text("trap").find("  crash: SIGTRAP, thread") != std::string::npos && ended == SIGTRAP);  // on x86 it does not repeat
#ifdef __linux__
    CHECK(text("late").find("  crash: SIGSEGV, address unknown, thread") != std::string::npos && ended == SIGSEGV);  // the program does not go on
    text("late, own handler");
    CHECK(ended == -43);  // the system learns the same as we did
    CHECK(text("memory module").find("  crash: SIGBUS, address 0x7f0012345000, thread") != std::string::npos && ended == SIGBUS);  // also late, but the address is known
    CHECK(text("forbidden").find("  crash: SIGSYS, thread") != std::string::npos && ended == SIGSYS);  // likewise
#ifdef __x86_64__
    CHECK(text("wild").find("  crash: SIGSEGV, address unknown, thread") != std::string::npos);  // not 0x0
#endif
#endif
#else
    const std::string fault = text("fault");
    // mutants.py puts something before the name of the program
    const bool good = count(fault, "crash: code c0000005 at ") == 1 && count(fault, "log_test.exe+0x") == 1 && fault.ends_with(", writing 0x0, thread vrx-demod\n");
    if (!good) std::printf("%s", fault.c_str());
    CHECK(good);
#endif
    fs::remove_all(folder);
}

#ifdef __linux__
TEST("the system gives no thread for vrx-log: the log is there anyway, and so is the reason of a crash") {
    if (geteuid() == 0) return;  // the limit does not apply to root
    const fs::path folder = fs::temp_directory_path() / "vrx-log-none";
    fs::remove_all(folder);
    CHECK(crash("no threads", folder) == -42);
    fs::remove_all(folder);
    CHECK(crash("no threads, fault", folder) == SIGSEGV);
    CHECK(text_of(folder / "vrx.log").find("crash: SIGSEGV, address 0x0") != std::string::npos);
    fs::remove_all(folder);
}
#endif

TEST("crash: the reason is there even if vrx-log cannot do its work") {
    const fs::path folder = fs::temp_directory_path() / "vrx-crash-bad";
#ifdef _WIN32
    const std::string reason = "crash: code c0000005";
#else
    const std::string reason = "crash: SIGSEGV, address 0x0";
#endif
    // It crashed itself; it crashed over what the crashed thread had left; it is still busy after 0.2 s
#ifdef _WIN32
    for (const char *how : {"log", "log and we", "log and slow", "log, slow and two", "log, slow and no heap"}) {
#else
    for (const char *how : {"log", "log and we", "log and slow", "log, slow and two", "log, slow and no files", "log, slow and no number"}) {
#endif
        fs::remove_all(folder);
        const int ended = crash(how, folder);
        const std::string all = text_of(folder / "vrx.log");
        const bool good = ended && count(all, "  line ") == 100 && count(all, "crash: ") == 1 && all.ends_with("\n" + reason + "\n");
        if (!good) std::printf("  %s, ended with %d:\n%s", how, ended, all.c_str());
        CHECK(good);
    }
    fs::remove_all(folder);
    CHECK(crash("halfway", folder) != 0);
    std::string all = text_of(folder / "vrx.log");
    CHECK(count(all, "  line ") == 100 && count(all, "crash: ") == 1 && all.ends_with(", thread vrx-demod\n"));
#ifndef _WIN32
    fs::remove_all(folder);
    CHECK(crash("log and save", folder) == -42);
    all = text_of(folder / "vrx.log");
    CHECK(count(all, "  late ") == 5 && count(all, "crash: ") == 1 && all.ends_with(", thread vrx-demod\n") && fs::exists(folder / "report"));
    fs::remove_all(folder);
    CHECK(crash("no space", folder) != 0);
    all = text_of(folder / "vrx.log");
    CHECK(count(all, "  log: 3 lines lost, the file did not take them\n") == 1 && count(all, "crash: ") == 1 && all.ends_with(", thread vrx-demod\n"));
#endif
    // Both at the same moment: whoever is second must not end the process while the first is still putting the reason together
    for (int k = 0; k < 20; k++) {
        fs::remove_all(folder);
        CHECK(crash(("together" + std::to_string(k * 100)).c_str(), folder) != 0);
        CHECK(count(text_of(folder / "vrx.log"), "crash: ") == 1);
    }
    fs::remove_all(folder);
}

TEST("crash: the reason is there even if the files are being changed at that moment") {
    const fs::path folder = fs::temp_directory_path() / "vrx-crash-rotate";
#ifndef _WIN32
    fs::remove_all(folder);
    CHECK(crash("between", folder) != 0);
    CHECK(text_of(folder / "vrx.log") == "crash: SIGSEGV, address 0x0\n");
    fs::remove_all(folder);
    CHECK(crash("between and late", folder) != 0);
    CHECK(count(text_of(folder / "vrx.log"), "crash: SIGSEGV, address 0x0") == 1);
    fs::remove_all(folder);
    CHECK(crash("between and back", folder) != 0);
    CHECK(count(text_of(folder / "vrx.log"), " lines lost, the file did not take them\n") == 1 && text_of(folder / "vrx.log").ends_with("  crash: SIGSEGV, address 0x0, thread vrx-demod\n"));
    fs::remove_all(folder);
    CHECK(crash("rotate later", folder) == -42);
    CHECK(count(text_of(folder / "vrx.log"), "crash: SIGSEGV, address 0x0") == 1);
#endif
    for (int k = 0; k < 10; k++) {  // it is a matter of chance whether the crash comes at that moment
        fs::remove_all(folder);
        CHECK(crash("rotate", folder) != 0);
        CHECK(count(text_of(folder / "vrx.1.log") + text_of(folder / "vrx.log"), "crash: ") == 1);
    }
    fs::remove_all(folder);
}

TEST("a long Qt message becomes one line") {
    CHECK(one_line("Failed to compile shader: 0:16: L0002: Undeclared variable 'gl_VertexID'\n0:17: L0002: x\nSource was:\n#version 100\n\n{\n") ==
          "Failed to compile shader: 0:16: L0002: Undeclared variable 'gl_VertexID' (+4 lines)");
    CHECK(one_line("Failed to link shader program:\r\n  error C1\nend\n") == "Failed to link shader program: error C1 (+1 line)");
    CHECK(one_line("qrc:/Main.qml:37: loop") == "qrc:/Main.qml:37: loop" && one_line("").empty() && one_line("\n \n").empty());
    // a two-byte UTF-8 letter right at the cut
    const std::string cut = one_line(std::string(399, 'x') + "їжак", 400);
    CHECK(cut == std::string(399, 'x') + "...");
}

TEST("many threads write the log: every line is whole") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    std::vector<std::thread> all;
    for (int t = 0; t < 8; t++)
        all.emplace_back([t] {
            for (int k = 0; k < 500; k++) {
                vrx::log::add("thread %d, line %d finish", t, k);
                if (k % 100 == 99) vrx::log::flush(std::chrono::seconds(5));  // the queue holds 1024 lines
            }
        });
    for (auto &t : all) t.join();
    const std::string text = text_of(f.path / "vrx.log");
    CHECK(count(text, "\n") == 4000 && count(text, " finish\n") == 4000);
}

TEST("driver messages go to the same log, through the same filter") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    std::fprintf(vrx_driver_log(), "devourer [W] mac 00:e0:4c:81:92:ab\n");
    std::fprintf(vrx_driver_log(), "stream: the chip skipped %u bank(s)\n", 3u);
    std::string text;
    for (int k = 0; k < 500 && count(text, "\n") < 2; k++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        text = text_of(f.path / "vrx.log");
    }
    CHECK(text.find("devourer [W] mac <hidden>\n") != std::string::npos);
    CHECK(text.find("stream: the chip skipped 3 bank(s)\n") != std::string::npos);
}

TEST("driver details wait in memory: a successful start forgets them, a failed one shows them") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    const auto until = [&](const char *what) {
        for (int k = 0; k < 750 && count(text_of(f.path / "vrx.log"), what) == 0; k++) std::this_thread::sleep_for(std::chrono::milliseconds(4));
        return text_of(f.path / "vrx.log");
    };
    const auto start = [](int n, const char *name) {
        for (int k = 0; k < n; k++) std::fprintf(vrx_driver_log(), "devourer [I] %s %d, mac 00:e0:4c:81:92:ab\n", name, k);
    };
    start(60, "good");
    vrx::log::details(false);
    std::fprintf(vrx_driver_log(), "devourer [W] outside the range\n");
    CHECK(count(until("outside"), "\n") == 1);  // a warning is always written

    start(3, "bad");
    vrx::log::details(true);
    std::fprintf(vrx_driver_log(), "receiver: next\n");
    std::string text = until("next");
    CHECK(count(text, "good") == 0 && count(text, "details: the last 3:\n") == 1 && count(text, "mac <hidden>\n") == 3);
    CHECK(text.find("the last 3:") < text.find("bad 0") && text.find("bad 2") < text.find("next"));
    // A warning that every attempt repeats is written once a minute, and the other times it stays a detail
    for (int k = 0; k < 20; k++) std::fprintf(vrx_driver_log(), "devourer [E] chip not found\ndevourer [I] try %d\n", k);
    vrx::log::details(true);
    std::fprintf(vrx_driver_log(), "receiver: again\n");
    text = until("again");
    CHECK(count(text, "details: the last 39:\n") == 1 && text.find("chip not found") < text.find("the last 39:"));
    // Already shown: nothing the second time. Memory is finite
    vrx::log::details(true);
    start(1000, "many");
    vrx::log::details(true);
    std::fprintf(vrx_driver_log(), "receiver: end\n");
    text = until("end");
    CHECK(count(text, "details: ") == 3 && count(text, "many") == 200 && count(text, "many 999,") == 1);
}

TEST("details: our own steps and what the driver says every time, without the firmware pieces that went well") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    const auto say = [] {
        vrx::log::detail("adapter: link: 100 %, mac 00:e0:4c:81:92:ab");
        vrx::log::raw::send(true, "devourer [W] USB adapter lock unavailable (cannot open lock file) - proceeding without exclusive access\n");
        vrx::log::raw::send(true, "devourer [W] channel %d (central %d) is outside the characterized range - TX power extrapolated\n", 181, 183);
        vrx::log::raw::send(true, "receiver: RX-DMA stall; from the next start the chip frees it itself (an RX DMA pulse after 100 us)\n");
        vrx::log::raw::send(true, "devourer [I] bulk_send EP 5 OK 4144 bytes\n");
    };
    say();
    vrx::log::raw::send(true, "\x01-\n");  // details(false), but not through the pipe
    vrx::log::line("well");
    CHECK(count(text_of(f.path / "vrx.log"), "\n") == 1);
    say();
    vrx::log::raw::send(true, "devourer [E] bulk_send EP 5 SHORT 80/4144 bytes\n");  // an error is not a detail
    vrx::log::raw::send(true, "\x01+\n");
    vrx::log::line("badly");
    const std::string text = text_of(f.path / "vrx.log");
    CHECK(count(text, "\n") == 8 && count(text, "  details: the last 4:\n") == 1 && count(text, "bulk_send") == 1);
    CHECK(text.find("SHORT 80/4144") < text.find("  details: ") && text.find("  details: ") < text.find("  adapter: link: 100 %, mac <hidden>\n"));
}

TEST("driver messages: one without an end does not grow in memory, a warning is not forgotten forever") {
    Folder f;
    const fs::path file = f.path / "vrx.log";
    CHECK(vrx::log::open(f.name()));
    std::fputs(("receiver: " + std::string(10'000, 'x')).c_str(), vrx_driver_log());
    CHECK(appears(file, "receiver: xxx"));
    std::fputs("\n", vrx_driver_log());
    std::fprintf(vrx_driver_log(), "devourer [W] first\n");
    for (int k = 0; k < 60; k++) std::fprintf(vrx_driver_log(), "devourer [W] other %d\n", k);
    std::fprintf(vrx_driver_log(), "devourer [W] first\nreceiver: end\n");
    CHECK(appears(file, "receiver: end\n") && count(left_in(file), "  devourer [W] first\n") == 2);
    // Our own line does not hurry the losses before it. Closed and opened again: nothing is left of the previous one
    vrx::log::raw::send(true, "devourer [I] old\ndevourer [W] again\n");
    lose();
    vrx::log::line("own");
    CHECK(text_of(file).ends_with("  own\n"));
    vrx::log::close();
    CHECK(count(left_in(file), "  stream: lost 1 bank in 1 run: broken 1, since ") == 1);
    CHECK(vrx::log::open(f.name()));
    vrx::log::details(true);
    std::fprintf(vrx_driver_log(), "devourer [W] again\nreceiver: new\n");
    CHECK(appears(file, "receiver: new\n") && count(left_in(file), "devourer [I] old") == 0 && count(left_in(file), "  devourer [W] again\n") == 2);
}

TEST("losses: the summary also counts what the driver did not print") {
    vrx::log::Losses l;
    const auto drop = [&](unsigned n, const char *why) { return l.take("stream: bank 7 dropped (" + std::to_string(n) + " this run): " + why); };
    CHECK(l.empty());
    // The first run: four lines, then only every hundredth
    for (unsigned n = 1; n <= 4; n++) CHECK(drop(n, "skipped by the chip (it would have started too late)"));
    CHECK(drop(100, "deadline: bank 7 part 1 late, ended 963.600000 us after due"));
    // The second: the chip skipped 56 at once, there are no separate lines about them
    CHECK(drop(1, "framing: bank 26 part 3 len 192 desc 00 (the trailer after 3 of 4 data parts)"));
    CHECK(l.take("stream: the chip skipped 56 bank(s) before bank 396, too late for them (56 this run)"));
    CHECK(l.take("stream: stray bank 26 part 3 len 57: 00 11 22"));
    CHECK(l.tell() == "stream: lost 156 banks in 2 runs: skipped 4, late 1, broken 1, stray packets 1");
    CHECK(l.empty());
    // The same run continues: only 100 new ones
    CHECK(drop(100, "lost in an overrun") && drop(156, "lost in an overrun"));
    CHECK(l.tell() == "stream: lost 100 banks in 1 run: broken 2");
    CHECK(l.take("stream: stray bank 1 part 0 len 9:") && l.tell() == "stream: stray packets 1");
    for (const char *other : {"stream: 40 MS/s", "stream: no first packet in 50 ms, starting again", "devourer [I] Jaguar3: channel set"})
        CHECK(!l.take(other));
    CHECK(l.empty());
    // Not losses, but there may be one a minute for hours. Every third one and then every 200th is printed
    const auto pulse = [&](unsigned n) { return l.take("stream: bank 9: the chip pulsed its RX DMA to free a stalled packet (" + std::to_string(n) + " this run, 0 packets put back together)"); };
    CHECK(pulse(1) && pulse(2) && !l.empty() && l.tell() == "stream: RX DMA pulses 2");
    CHECK(pulse(3) && pulse(200) && pulse(1) && drop(1, "lost in an overrun") && l.tell() == "stream: lost 1 bank in 1 run: broken 1, RX DMA pulses 199");
    CHECK(l.empty());
}

TEST("losses: hundreds of driver lines become one, and while the source is open there is one a minute") {
    Folder f;
    const fs::path file = f.path / "vrx.log";
    CHECK(vrx::log::open(f.name()));
    const auto watch = [&](int ms, size_t lines) {  // as `control` does while a source is open. false: there have not been so many
        for (const auto from = std::chrono::steady_clock::now(); passed(from) < ms; std::this_thread::sleep_for(std::chrono::milliseconds(4))) {
            vrx::log::tick();
            if (count(left_in(file), "  stream: lost ") == lines) return true;
        }
        return false;
    };
    vrx::log::tick();
    const std::string before = vrx::log::time_of_day(std::chrono::steady_clock::now());
    for (unsigned run = 0; run < 100; run++)
        for (unsigned n = 1; n <= 4; n++) std::fprintf(vrx_driver_log(), "stream: bank %u dropped (%u this run): lost in an overrun\n", n, n);
    std::fprintf(vrx_driver_log(), "receiver: after\n");
    CHECK(watch(3000, 1));  // the first one does not wait for the minute
    const std::string text = left_in(file), start = "  stream: lost 400 banks in 100 runs: broken 400, since ";
    CHECK(count(text, "\n") == 2 && count(text, start) == 1 && text.find("receiver: after\n") < text.find(start));
    const std::string since = text.substr(text.find(start) + start.size(), 12), written = text.substr(text.rfind('\n', text.size() - 2) + 12, 12);
    CHECK(before <= since && since < written);  // not at midnight
    // The next ones add up: the source is open, and the minute is not over
    lose(1);
    CHECK(!watch(1500, 2));
    lose(2);
    vrx::log::tick(true);  // it is closed: nothing more will come
    CHECK(appears(file, "  stream: lost 2 banks in 1 run: broken 2, since "));
    lose(1);  // nobody ticks: in a second
    CHECK(appears(file, "  stream: lost 1 bank in 1 run: broken 1, since ", 2000));
    // The end of the work does not wait for anything
    vrx::log::tick();
    lose(1), vrx::log::finish();
    CHECK(text_of(file).ends_with("  core: stopped\n") && count(left_in(file), "  stream: lost ") == 4);
}

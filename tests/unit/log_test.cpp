// SPDX-License-Identifier: GPL-2.0-only
// U6: the log as one file without personal data
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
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
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

using vrx::log::clean;
namespace fs = std::filesystem;

std::FILE *vrx_driver_log();

namespace {
std::string text_of(const fs::path &path) {
    std::string all;
    const std::u8string name = path.u8string();
    vrx::platform::read_file({name.begin(), name.end()}, all);
    return all;
}
size_t count(const std::string &text, const std::string &what) {
    size_t n = 0;
    for (size_t at = 0; (at = text.find(what, at)) != std::string::npos; at += what.size()) n++;
    return n;
}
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
    for (int k = 0; k < 2000; k++) vrx::log::add("line %d", k);
    CHECK(fs::file_size(f.path / "vrx.log") <= 20'000 && fs::file_size(f.path / "vrx.1.log") <= 20'000);
    CHECK(text_of(f.path / "vrx.log").ends_with("line 1999\n"));
    // The next run appends instead of starting over
    vrx::log::close();
    const auto before = fs::file_size(f.path / "vrx.log");
    CHECK(vrx::log::open(f.name(), 20'000));
    vrx::log::line("second run");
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

TEST("identical lines in a row: one, and how many there were") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    for (int k = 0; k < 1000; k++) vrx::log::line("stream: too late");
    vrx::log::line("signal: PAL");
    vrx::log::line("stream: too late");
    const std::string text = text_of(f.path / "vrx.log");
    CHECK(count(text, "too late\n") == 2 && count(text, "... and 999 more of the same\n") == 1 && count(text, "\n") == 4);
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
        vrx::log::begin("0.1.0");
        if (whole) vrx::log::finish();
        vrx::log::line("setup: ready");  // after the core ends the window still writes
        vrx::log::close();
        return count(text_of(f.path / "vrx.log"), lost);
    };
    CHECK(run(true) == 0 && run(true) == 0 && run(false) == 0);
    CHECK(run(true) == 1 && run(false) == 1);  // once about each
    CHECK(count(text_of(f.path / "vrx.log"), "core: started, 0.1.0\n") == 5);
    // The start is already in the previous file
    CHECK(vrx::log::open(f.name(), 20'000));
    vrx::log::begin("0.1.0");
    for (int k = 0; !fs::exists(f.path / "vrx.1.log"); k++) vrx::log::add("line %d", k);
    vrx::log::close();
    CHECK(count(text_of(f.path / "vrx.log"), "core: started") == 0);
    CHECK(run(true) == 1);
}

// The crash has to happen in a separate process: this same program with the VRX_CRASH variable
namespace {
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
#endif
    vrx::log::open(where);
    vrx::log::begin("0.1.0");
    vrx::log::watch_crashes();
    std::fprintf(vrx_driver_log(), "devourer [I] powering on\nreceiver: ready\n");
    for (int k = 0; k < 500 && count(text_of(fs::path(where) / "vrx.log"), "receiver: ready") == 0; k++) std::this_thread::sleep_for(std::chrono::milliseconds(4));
    std::thread([how = std::string(how)] {
        vrx::platform::name_thread("vrx-demod");
        if (how == "exception") throw std::runtime_error("no such band");
        volatile int *volatile nowhere = nullptr;
        *nowhere = 1;
    }).join();
    return true;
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

void crash(const char *how, const fs::path &folder) {
#ifdef _WIN32
    _putenv_s("VRX_CRASH", how), _putenv_s("VRX_CRASH_LOG", folder.string().c_str());
    std::system(("\"\"" + std::string(__argv[0]) + "\" 2>nul\"").c_str());
    _putenv_s("VRX_CRASH", "");
#else
    setenv("VRX_CRASH", how, 1), setenv("VRX_CRASH_LOG", folder.c_str(), 1);
    [[maybe_unused]] const int code = std::system(("'" + this_program() + "' 2>/dev/null").c_str());
    unsetenv("VRX_CRASH");
#endif
}
}  // namespace

TEST("crash: the reason, the thread and the driver details are already in the log") {
    (void)crashed;
    const fs::path folder = fs::temp_directory_path() / "vrx-crash-test";
    const auto text = [&](const char *how) {
        fs::remove_all(folder);
        crash(how, folder);
        return text_of(folder / "vrx.log");
    };
    const std::string thrown = text("exception");
    CHECK(thrown.find("  devourer [I] powering on\n") < thrown.find("  crash: exception: no such band, thread vrx-demod\n"));
    CHECK(thrown.ends_with("thread vrx-demod\n") && count(thrown, "crash: ") == 1);
    CHECK(vrx::log::open((folder).string()));
    vrx::log::begin("0.1.0");
    vrx::log::close();
    CHECK(count(text_of(folder / "vrx.log"), "the previous run did not finish") == 1);
#ifdef _WIN32
    const std::string fault = text("fault");
    if (count(fault, "crash: code c0000005 at log_test.exe+0x") != 1 || !fault.ends_with(", writing 0x0, thread vrx-demod\n")) std::printf("%s", fault.c_str());
    CHECK(count(fault, "crash: code c0000005 at log_test.exe+0x") == 1 && fault.ends_with(", writing 0x0, thread vrx-demod\n"));
#endif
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
            for (int k = 0; k < 500; k++) vrx::log::add("thread %d, line %d finish", t, k);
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
    CHECK(count(text, "good") == 0 && count(text, "driver: its last 3 messages:\n") == 1 && count(text, "mac <hidden>\n") == 3);
    CHECK(text.find("its last 3") < text.find("bad 0") && text.find("bad 2") < text.find("next"));
    // A warning that every attempt repeats is written once a minute, and the other times it stays a detail
    for (int k = 0; k < 20; k++) std::fprintf(vrx_driver_log(), "devourer [E] chip not found\ndevourer [I] try %d\n", k);
    vrx::log::details(true);
    std::fprintf(vrx_driver_log(), "receiver: again\n");
    text = until("again");
    CHECK(count(text, "driver: its last 39 messages:\n") == 1 && text.find("chip not found") < text.find("its last 39"));
    // Already shown: nothing the second time. Memory is finite
    vrx::log::details(true);
    start(1000, "many");
    vrx::log::details(true);
    std::fprintf(vrx_driver_log(), "receiver: end\n");
    text = until("end");
    CHECK(count(text, "messages:\n") == 3 && count(text, "many") == 200 && count(text, "many 999,") == 1);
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
    for (const char *other : {"stream: 40 MS/s", "stream: no first packet in 50 ms, starting again", "devourer [I] Jaguar3: channel set",
                              "stream: bank 9: the chip pulsed its RX DMA to free a stalled packet (1 this run, 0 packets put back together)"})
        CHECK(!l.take(other));
    CHECK(l.empty());
}

TEST("losses: hundreds of driver lines become one, the order with the rest stays") {
    Folder f;
    CHECK(vrx::log::open(f.name()));
    const auto wait_for = [&](const char *what) {
        std::string text;
        for (int k = 0; k < 750 && text.find(what) == std::string::npos; k++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
            vrx::log::tick();
            text = text_of(f.path / "vrx.log");
        }
        return text;
    };
    for (unsigned run = 0; run < 100; run++)
        for (unsigned n = 1; n <= 4; n++) std::fprintf(vrx_driver_log(), "stream: bank %u dropped (%u this run): lost in an overrun\n", n, n);
    std::fprintf(vrx_driver_log(), "receiver: after\n");
    std::string text = wait_for("after\n");
    CHECK(count(text, "after\n") == 1 && count(text, "this run") == 0 && count(text, "stream: lost ") <= 2);
    CHECK(text.rfind("stream: lost ") < text.find("after\n"));
    // Nothing else is written: the summary appears by itself within a second
    std::fprintf(vrx_driver_log(), "stream: bank 9 dropped (1 this run): lost in an overrun\n");
    text = wait_for("lost 1 bank in 1 run");
    CHECK(text.find("lost 1 bank in 1 run: broken 1\n") != std::string::npos);
}

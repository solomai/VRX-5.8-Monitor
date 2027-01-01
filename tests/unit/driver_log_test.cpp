// SPDX-License-Identifier: GPL-2.0-only
// The driver's own fprintf(stderr, ...) on its way to the log. CMakeLists.txt adds driver_log.h to the driver the same way
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>

#include "check.h"
#include "platform/threads.h"
#include "test_log.h"

#include "../../third_party/config/driver_log.h"

namespace {
void stray(unsigned bank, const uint8_t *data, int size) {  // as in stream88xx.cpp
    std::fprintf(stderr, "stream: stray bank %u part %d len %d:", bank, 1, size);
    for (int i = 0; i < size; i++) std::fprintf(stderr, " %02x", data[i]);
    std::fprintf(stderr, "\n");
}
void slow(const char *, const char *, std::string &out) { std::this_thread::sleep_for(std::chrono::milliseconds(300)), out = "slow"; }
}  // namespace

TEST("the driver's lines: whole ones and those printed in parts") {
    TestLog log("driver");
    const std::string why = "adapter 00:e0:4c:81:92:ab";
    std::fprintf(stderr, "receiver: %s, %u of %zu\n", why.c_str(), 2u, sizeof(uint64_t));
    fprintf(stderr, "receiver: %5.1f dB, 100 %%\n", 2.5);
    const uint8_t data[24] = {0x0a, 0xff};
    stray(7, data, 24);
    std::fprintf(stderr, "receiver: ");
    std::fprintf(stderr, "%s", std::string(1000, 'x').c_str());
    std::fprintf(stderr, " in parts\n");
    std::fprintf(stderr, "receiver: whole\n");
    CHECK(log.gets("  stream: stray packets 1, since "));  // in a second
    for (const char *one : {"  receiver: adapter <hidden>, 2 of 8\n", "  receiver:   2.5 dB, 100 %\n", "x in parts\n", "  receiver: whole\n"})
        CHECK(log.count(one) == 1);
    CHECK(log.count("\n") == 5);  // the 26 parts are one line
}

TEST("the driver waits for nobody: with a full queue its lines are lost, while the pipe would keep it waiting") {
    TestLog log("driver");
    vrx::log::raw::give(vrx::log::raw::take(0, "", slow, false));  // vrx-log is busy for a while
    for (int k = 0; k < 3000; k++) std::fprintf(stderr, "receiver: line %d\n", k);
    CHECK(log.count(" lines lost, the queue was full\n") == 1);
}

TEST("losses from the USB thread add up to one line") {
    TestLog log("driver");
    double longest = 0;
    vrx::log::tick();  // as while something is being received
    std::thread([&] {
        vrx::platform::name_thread("vrx-usb", vrx::platform::Priority::Highest);
        for (unsigned n = 1; n <= 400; n++) {
            const auto from = std::chrono::steady_clock::now();
            std::fprintf(stderr, "stream: bank %u dropped (%u this run): %s\n", n, n, "lost in an overrun");
            longest = std::max(longest, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from).count());
        }
    }).join();
    std::fprintf(stderr, "receiver: after\n");
    CHECK(log.gets("  stream: lost 400 banks in 1 run: broken 400, since ") && log.count("this run") == 0 && log.count("\n") == 2);
    std::printf("  the longest of 400: %.1f us\n", longest);
}

TEST("a FILE* that is not the log gets everything as usual") {
    TestLog log("driver");
    std::FILE *const file = std::tmpfile();
    CHECK(file != nullptr);
    if (!file) return;
    std::fprintf(file, "cmd=%-2d ", 5);
    std::fprintf(file, "end\n");
    std::rewind(file);
    char text[40] = "";
    CHECK(std::fgets(text, sizeof text, file) && std::string(text) == "cmd=5  end\n");
    std::fclose(file);
    CHECK(log.text().empty());
}

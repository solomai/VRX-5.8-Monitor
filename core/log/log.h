// SPDX-License-Identifier: GPL-2.0-only
// One log per process: 2 files of 5 MB, in English. Every line passes a filter that removes MAC addresses, serial
// numbers, the user name and the path to the user's folder. Can be written from any thread; before open() lines go nowhere.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace vrx::log {

constexpr int64_t kFileBytes = 5'000'000;

// A UTF-8 folder, it will be created. Files: vrx.log and the previous vrx.1.log
bool open(const std::string &folder, int64_t file_bytes = kFileBytes);
void close();

// Start and end of the core's work. If the previous end is missing from the log, begin() says the program did not exit last time
void begin(const char *version);
void finish();
// The program is about to crash: appends text and the driver details. Does not wait long for someone else's lock
void last_words(std::string_view text);

void line(std::string_view text);  // several lines in one text are fine too
void tick();                       // call several times a second: appends the loss summary when it is ready
[[gnu::format(printf, 1, 2)]] void add(const char *format, ...);

// One UTF-8 file: about, the previous log, the current one. Replaces an existing file
bool save(const std::string &path, std::string_view about);

// home: home folder; empty: only the general rules
std::string clean(std::string_view text, std::string_view home);

// Third-party libraries that can only write to a FILE* write here. Their lines go to the same log, and losses get
// one summary per second (losses.h). Details, "devourer [I]", wait in memory: there are 60 per adapter open.
// A warning already seen within the last minute goes there too
std::FILE *stream();
// How what these details are about ended. needed: write them, otherwise forget. Applies to everything already in stream()
void details(bool needed);

}  // namespace vrx::log

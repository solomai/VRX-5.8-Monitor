// SPDX-License-Identifier: GPL-2.0-only
// One log per process: 2 files of 5 MB, in English. Every line passes a filter that removes MAC addresses, serial
// numbers, the user name and the path to the user's folder. Can be written from any thread; before open() lines go nowhere.
//
// Whoever writes only puts the line into a queue (queue.h) and never waits for the disk. Everything else, from the text to
// the file, is done by the vrx-log thread. If the queue is full, the line is lost, and the log says how many were.
#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

#include "log/arguments.h"

namespace vrx::log {

constexpr int64_t kFileBytes = 5'000'000;

// A UTF-8 folder, it will be created. Files: vrx.log and the previous vrx.1.log
bool open(const std::string &folder, int64_t file_bytes = kFileBytes);
void close();

// Until the lines given before are in the file, but not longer than this. false: the disk did not make it or refuses, or lines
// were lost: of this thread to a full queue, or anyone's to the disk after this thread gave its first one. This is told once; a
// flush() that ran out of time has not told it yet. Call it where the process may end right after: the threads that write do not
// wait
bool flush(std::chrono::milliseconds most);

// Start and end of the core's work. about: the version and the rest of what is running, these lines come first, under a line of dashes. If the previous
// end is missing from the log, begin() says the program did not exit last time
void begin(std::string_view about);
void finish();
// The program is about to crash: what is in the queue, the driver details and then text go to the file. Waits for this, but
// not longer than 0.2 s, or 0.4 s if vrx-log is writing text just then or the file does not open at once. If the disk itself
// hangs, this may take longer: there is no way to limit a write here. If vrx-log does not answer, brief goes to the file, as it
// is and without the filter, so there must be nothing personal in it. May be called from a signal handler. Only the first crash
// of the process gets here
void last_words(const char *text, const char *brief);

void line(std::string_view text);  // several lines in one text are fine too
// Several times a second while something is being received: urgent threads (platform::urgent) then do not wake vrx-log, and
// their lines wait for this. So does the loss summary, and while the ticks come there is one a minute. last: no more for now. After that, or if the ticks just stop coming,
// urgent threads wake it themselves, and what came before that vrx-log finds by the clock: a line waits 0.15 s at most
void tick(bool last = false);
// printf. The compiler checks the arguments. %s takes a C string or log::Error{errno}
template <class... A>
void add(Format<std::type_identity_t<A>...> format, const A &...args) {
    raw::send(false, format.text, args...);
}

// The time of day as the lines have it: "12:30:45.678"
std::string time_of_day(std::chrono::steady_clock::time_point when);
// Grows when the log goes on in a new file: what every file should have has to be written again
uint32_t files();

// One UTF-8 file: about, under a line of dashes the previous log and the current one. Replaces an existing file
bool save(const std::string &path, std::string_view about);

// home: home folder; empty: only the general rules
std::string clean(std::string_view text, std::string_view home);

// Third-party libraries that can only write to a FILE* write here; for their fprintf there is a way without the FILE*,
// third_party/config/driver_log.h. Their lines go to the same log, and losses get
// one summary a minute (losses.h). Details, "devourer [I]", wait in memory: there are 60 per adapter open.
// A warning already seen within the last minute goes there too, and so does what the driver says at every start
std::FILE *stream();
// Our own detail, one line: a step that nobody needs if everything ends well. Ready text, so not from an urgent thread
void detail(std::string_view text);
// How what the details are about ended. needed: write them, otherwise forget. Applies to everything already in stream()
void details(bool needed);

}  // namespace vrx::log

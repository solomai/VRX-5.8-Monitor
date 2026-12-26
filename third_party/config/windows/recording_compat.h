// recording.cpp from wifi-sdr is written for Linux. Here is what it lacks on Windows.
#pragma once
#include <cstdint>
#include <ctime>
#include <fcntl.h>
#include <io.h>
#include <sys/types.h>

#define O_CLOEXEC (_O_NOINHERIT | _O_BINARY)   // without _O_BINARY the data would be corrupted at every 0x0A byte
#define O_DIRECTORY 0
#define SYNC_FILE_RANGE_WAIT_BEFORE 0
#define SYNC_FILE_RANGE_WRITE 0
#define SYNC_FILE_RANGE_WAIT_AFTER 0
#define POSIX_FADV_DONTNEED 0

inline int fsync(int fd) { return _commit(fd); }
inline std::tm *gmtime_r(const std::time_t *t, std::tm *out) { return gmtime_s(out, t) == 0 ? out : nullptr; }
// Windows handles the order of writes to disk itself
inline int sync_file_range(int, off_t, std::uint64_t, unsigned) { return 0; }
inline int posix_fadvise(int, off_t, off_t, int) { return 0; }

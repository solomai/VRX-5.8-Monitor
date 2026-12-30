// recording.cpp from wifi-sdr is written for Linux. Here is what it lacks on macOS: the system handles the order of writes
// to disk itself.
#pragma once
#include <cstdint>
#include <sys/types.h>

#define SYNC_FILE_RANGE_WAIT_BEFORE 0
#define SYNC_FILE_RANGE_WRITE 0
#define SYNC_FILE_RANGE_WAIT_AFTER 0
#define POSIX_FADV_DONTNEED 0

inline int sync_file_range(int, off_t, std::uint64_t, unsigned) { return 0; }
inline int posix_fadvise(int, off_t, off_t, int) { return 0; }

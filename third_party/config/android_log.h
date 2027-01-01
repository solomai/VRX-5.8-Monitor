// On Android devourer writes not to the FILE* it was given but to the system log: the user does not see it and cannot pass
// it to us. We do not change the driver code, so CMakeLists.txt adds this file wherever logger.h goes, and the lines go
// to the core log in the same form as on PC: "devourer [W] ...".
// In brackets, so that fprintf of driver_log.h stays out of it: not every file that gets this one has that, and
// log::details() relies on these lines going through the FILE*.
#pragma once
#ifdef __cplusplus
#include <android/log.h>

#include <cstdio>

std::FILE *vrx_driver_log();  // core/source/wifi_radio.cpp

inline int vrx_android_log(int priority, const char *tag, const char *text) {
    const char letter = priority >= ANDROID_LOG_VERBOSE && priority <= ANDROID_LOG_FATAL ? "VDIWEF"[priority - ANDROID_LOG_VERBOSE] : '?';
    return (std::fprintf)(vrx_driver_log(), "%s [%c] %s\n", tag, letter, text);
}
#define __android_log_write vrx_android_log
#endif

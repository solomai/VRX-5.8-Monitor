// SPDX-License-Identifier: GPL-2.0-only
#include "log/crash.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>

#include "log/log.h"
#include "platform/threads.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace vrx::log {
namespace {

std::string reason() {
    const std::exception_ptr thrown = std::current_exception();
    if (!thrown) return "std::terminate";
    try {
        std::rethrow_exception(thrown);
    } catch (const std::exception &e) {
        return std::string("exception: ") + e.what();
    } catch (...) {
        return "unknown exception";
    }
}

[[noreturn]] void ended() {
    const std::string text = "crash: " + reason() + ", thread " + platform::thread_name();
    last_words(text);
    std::fprintf(stderr, "%s\n", text.c_str());
    std::abort();
}

#ifdef _WIN32
LPTOP_LEVEL_EXCEPTION_FILTER before = nullptr;

LONG WINAPI failed(EXCEPTION_POINTERS *info) {
    const EXCEPTION_RECORD &r = *info->ExceptionRecord;
    // mingw throws C++ exceptions the same way. std::terminate follows, and it has the text
    if ((r.ExceptionCode & 0x20ffffff) != 0x20474343) {
        char text[300], file[MAX_PATH] = "";
        HMODULE module = nullptr;
        const auto at = reinterpret_cast<uintptr_t>(r.ExceptionAddress);
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char *>(r.ExceptionAddress), &module))
            GetModuleFileNameA(module, file, sizeof file);
        const std::string path = file;
        int length = std::snprintf(text, sizeof text, "crash: code %08lx at %s+0x%llx", r.ExceptionCode, module ? path.substr(path.rfind('\\') + 1).c_str() : "?",
                                   static_cast<unsigned long long>(at - reinterpret_cast<uintptr_t>(module)));
        if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2)
            std::snprintf(text + length, sizeof text - static_cast<size_t>(length), ", %s 0x%llx",
                          r.ExceptionInformation[0] == 0 ? "reading" : r.ExceptionInformation[0] == 1 ? "writing" : "running", static_cast<unsigned long long>(r.ExceptionInformation[1]));
        last_words(std::string(text) + ", thread " + platform::thread_name());
    }
    return before ? before(info) : EXCEPTION_CONTINUE_SEARCH;
}
#endif

}  // namespace

void watch_crashes() {
    std::set_terminate(ended);
#ifdef _WIN32
    static const bool once = [] { return before = SetUnhandledExceptionFilter(failed), true; }();
    (void)once;
#endif
}

}  // namespace vrx::log

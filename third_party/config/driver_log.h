// devourer and wifi-sdr write messages to stderr, and in a windowed app nobody sees it. We do not change the driver
// code, so CMakeLists.txt adds this file to each of its sources: the lines go to the core log.
//
// fprintf is ours too. The driver reports lost banks from the very thread that takes them from USB, just when it has no time
// to spare, and a write to a pipe may have to wait. So here, as in log::add(), the arguments are only copied.
#pragma once
#include <cstdio>
#include <string>
#include <string_view>
#include <type_traits>

#include "../../core/log/arguments.h"

std::FILE *vrx_driver_log();  // core/source/wifi_radio.cpp

// Some lines are printed in parts, a byte at a time: they are put together here. One for all types of arguments
inline std::string &vrx_driver_begun() {
    thread_local std::string line;
    return line;
}

template <class... A>
int vrx_driver_print(std::FILE *to, vrx::log::Format<std::type_identity_t<A>...> format, const A &...args) {
    using namespace vrx::log;
    std::string &begun = vrx_driver_begun();
    if (!raw::ours(to)) {
        std::string text;
        raw::append(text, format.text, args...);
        std::fputs(text.c_str(), to);
    } else if (begun.empty() && std::string_view(format.text).ends_with('\n')) {
        raw::send(true, format.text, args...);
    } else {
        raw::append(begun, format.text, args...);
        if (begun.ends_with('\n')) raw::send(true, "%s", begun.c_str()), begun.clear();
    }
    return 0;
}
namespace std {
using ::vrx_driver_print;  // the driver writes std::fprintf, and a macro does not see what stands before the name
}

#undef stderr
#define stderr vrx_driver_log()
#define fprintf(...) vrx_driver_print(__VA_ARGS__)

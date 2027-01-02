// SPDX-License-Identifier: GPL-2.0-only
#include "platform/device.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <thread>
#include <utility>

#include "platform/files.h"
#ifdef __ANDROID__
#include <dlfcn.h>
#endif
#ifdef __APPLE__
#include <notify.h>
#include <sys/sysctl.h>
#endif

namespace vrx::platform {

namespace {

// The system slows the processor down when it is hot
std::string heat() {
#ifdef __ANDROID__  // since Android 11
    static void *const library = dlopen("libandroid.so", RTLD_NOW);
    const auto function = [](const char *name) { return library ? dlsym(library, name) : nullptr; };
    static void *const manager = [&] {
        const auto get = reinterpret_cast<void *(*)()>(function("AThermal_acquireManager"));
        return get ? get() : nullptr;
    }();
    static const auto status = reinterpret_cast<int (*)(void *)>(function("AThermal_getCurrentThermalStatus"));
    static constexpr const char *kNames[] = {"none", "light", "moderate", "severe", "critical", "emergency", "shutdown"};
    const int now = manager && status ? status(manager) : -1;
    return now >= 0 && now < 7 ? kNames[now] : "";
#elif defined(__APPLE__)
    static const int token = [] {
        int t = -1;
        return notify_register_check("com.apple.system.thermalpressurelevel", &t) == NOTIFY_STATUS_OK ? t : -1;
    }();
    static constexpr const char *kNames[] = {"none", "moderate", "heavy", "trapping", "sleeping"};
    uint64_t now = 0;
    return token >= 0 && notify_get_state(token, &now) == NOTIFY_STATUS_OK && now < 5 ? kNames[now] : "";
#else
    return "";
#endif
}

}  // namespace

std::string cores(const std::string &folder) {
#ifdef __APPLE__
    (void)folder;
    std::string text;
    for (const auto &[key, name] : {std::pair("hw.perflevel0.logicalcpu", "fast"), std::pair("hw.perflevel1.logicalcpu", "saving")}) {
        int count = 0;
        size_t size = sizeof count;
        if (sysctlbyname(key, &count, &size, nullptr, 0) == 0 && count > 0) text += (text.empty() ? "cores " : " + ") + std::to_string(count) + " " + name;
    }
    return text;
#else
    struct Kind {
        int count = 0;
        double now = 0;  // the lowest limit among them
    };
    std::map<double, Kind> kinds;  // by the highest frequency, GHz
    for (unsigned k = 0; k < std::max(1u, std::thread::hardware_concurrency()); k++) {
        const auto ghz = [&](const char *name) {
            std::string text;
            double khz = 0;
            return read_file(folder + "/cpu" + std::to_string(k) + "/cpufreq/" + name, text) && std::sscanf(text.c_str(), "%lf", &khz) == 1 ? khz / 1e6 : 0;
        };
        const double most = ghz("cpuinfo_max_freq");
        if (most <= 0) continue;  // turned off, or the system does not tell
        const double limit = ghz("scaling_max_freq"), now = limit > 0 ? std::min(limit, most) : most;
        Kind &kind = kinds[most];
        kind.now = kind.count++ ? std::min(kind.now, now) : now;
    }
    if (kinds.empty()) return "";
    std::string all, held;
    bool slower = false;
    for (const auto &[most, kind] : kinds) {
        char text[40];
        std::snprintf(text, sizeof text, "%s%d x %.2f", all.empty() ? "" : " + ", kind.count, most);
        all += text;
        std::snprintf(text, sizeof text, "%s%.2f", held.empty() ? "" : " + ", kind.now);
        held += text;
        slower |= kind.now < 0.97 * most;
    }
    return "cores " + all + " GHz" + (slower ? ", held at " + held + " GHz" : "");
#endif
}

std::string device() {
    std::string text = cores();
    if (const std::string now = heat(); !now.empty()) text += (text.empty() ? "heat " : ", heat ") + now;
    return text;
}

}  // namespace vrx::platform

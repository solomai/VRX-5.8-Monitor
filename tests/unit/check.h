// SPDX-License-Identifier: GPL-2.0-only
// The minimum for tests without third-party libraries: TEST describes a case, CHECK checks a condition.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace check {

struct Case {
    const char *name;
    std::function<void()> body;
};
inline std::vector<Case> &cases() {
    static std::vector<Case> all;
    return all;
}
inline int failures = 0;
struct Add {
    Add(const char *name, std::function<void()> body) { cases().push_back({name, std::move(body)}); }
};

// Our own temporary folder: two runs at once, say from two copies of the project, do not erase each other's files
struct OwnTemp {
#ifdef _WIN32
    const std::filesystem::path path = std::filesystem::temp_directory_path() / ("vrx-test-" + std::to_string(_getpid()));
#else
    const std::filesystem::path path = std::filesystem::temp_directory_path() / ("vrx-test-" + std::to_string(getpid()));
#endif
    OwnTemp() {
        remove();
        std::filesystem::create_directories(path);
#ifdef _WIN32
        _wputenv_s(L"TMP", path.c_str());
#else
        setenv("TMPDIR", path.c_str(), 1);
#endif
    }
    ~OwnTemp() { remove(); }
    void remove() const {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

}  // namespace check

#define CHECK_JOIN2(a, b) a##b
#define CHECK_JOIN(a, b) CHECK_JOIN2(a, b)
#define TEST(name)                                                                       \
    static void CHECK_JOIN(test_, __LINE__)();                                           \
    static const check::Add CHECK_JOIN(add_, __LINE__)(name, CHECK_JOIN(test_, __LINE__)); \
    static void CHECK_JOIN(test_, __LINE__)()
#define CHECK(condition)                                                                 \
    do {                                                                                 \
        if (!(condition)) {                                                              \
            check::failures++;                                                           \
            std::printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition);         \
        }                                                                                \
    } while (false)

// An error against an upper limit, 0 is ideal. The number is printed, so a slow drift towards the limit is visible too
[[maybe_unused]] static void within(const char *what, double error, double limit) {
    std::printf("  %-52s %7.3f, limit %.3f\n", what, error, limit);
    CHECK(error <= limit);  // false for NaN too
}

// Argument: only the cases whose name contains this text (Latin letters and digits: on Windows arguments are not UTF-8)
int main(int argc, char **argv) {
    const check::OwnTemp temp;
    for (const auto &c : check::cases()) {
        if (argc > 1 && !std::strstr(c.name, argv[1])) continue;
        const int before = check::failures;
        c.body();
        std::printf("%s  %s\n", check::failures == before ? "ok  " : "FAIL", c.name);
        std::fflush(stdout);
    }
    return check::failures ? 1 : 0;
}

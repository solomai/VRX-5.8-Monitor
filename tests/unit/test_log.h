// SPDX-License-Identifier: GPL-2.0-only
// The log in a temporary folder: what exactly the core parts write there
#pragma once
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

#include "log/log.h"
#include "platform/files.h"

class TestLog {
public:
    // name: its own for each program, since ctest runs them concurrently
    explicit TestLog(const char *name) : folder_(std::filesystem::temp_directory_path() / (std::string("vrx-log-") + name)) {
        std::filesystem::remove_all(folder_);
        const std::u8string path = folder_.u8string();
        vrx::log::open({path.begin(), path.end()});
    }
    ~TestLog() {
        vrx::log::close();
        std::error_code error;
        std::filesystem::remove_all(folder_, error);
    }
    std::string text() const {
        std::string all;
        vrx::log::flush(std::chrono::seconds(5));
        const std::u8string path = (folder_ / "vrx.log").u8string();
        vrx::platform::read_file({path.begin(), path.end()}, all);
        return all;
    }
    bool has(const std::string &what) const { return text().find(what) != std::string::npos; }
    int count(const std::string &what) const {
        const std::string all = text();
        int n = 0;
        for (size_t at = 0; (at = all.find(what, at)) != std::string::npos; at += what.size()) n++;
        return n;
    }
    // Other threads write, so we wait
    bool gets(const std::string &what, std::chrono::milliseconds most = std::chrono::seconds(3)) const {
        for (const auto end = std::chrono::steady_clock::now() + most; std::chrono::steady_clock::now() < end; std::this_thread::sleep_for(std::chrono::milliseconds(5)))
            if (has(what)) return true;
        std::printf("  no \"%s\" in the log:\n%s", what.c_str(), text().c_str());
        return false;
    }

private:
    std::filesystem::path folder_;
};

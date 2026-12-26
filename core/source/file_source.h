// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <filesystem>

#include "source/threaded_source.h"

namespace vrx {

// An IQ recording in wifi-sdr formats: PREFIX.u64 (bank words, both receivers) or PREFIX.cs16 (one receiver),
// stream parameters in PREFIX.json.
class FileSource final : public ThreadedSource {
public:
    struct Options {
        bool loop = false;
        bool paced = true;  // false: no waiting, for tests
    };
    FileSource(std::filesystem::path path, Options options) : path_(std::move(path)), options_(options) {}
    ~FileSource() override { stop(); }

private:
    void run() override;

    const std::filesystem::path path_;
    const Options options_;
};

}  // namespace vrx

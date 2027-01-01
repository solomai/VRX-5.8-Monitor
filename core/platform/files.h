// SPDX-License-Identifier: GPL-2.0-only
// Files for which the standard library is not enough: UTF-8 paths on Windows, writing to disk now, free space.
#pragma once
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

#include "vrx/core.h"

namespace vrx::platform {

// content:// folders on Android: the app creates files in them. Call before the first write
void use_folders(const vrx_folder_host &host);
bool by_address(const std::string &path);  // content://, not a path

class File {
public:
    File() = default;
    File(File &&other) noexcept { *this = std::move(other); }
    File &operator=(File &&other) noexcept {
        std::swap(file_, other.file_), std::swap(lent_, other.lent_), std::swap(path_, other.path_);
        return *this;
    }
    ~File() { close(); }

    static File create(const std::string &path);  // only a new one: does not touch someone else's file
    static File append(const std::string &path);  // append to the end; if missing, create
    explicit operator bool() const { return file_; }
    const std::string &path() const { return path_; }  // after create(): in a content:// folder the file's address differs from the one requested
    bool write(const void *data, size_t size) { return write_some(data, size) == size; }
    size_t write_some(const void *data, size_t size) { return std::fwrite(data, 1, size, file_); }  // how much of it got there
    bool seek(int64_t at);
    int64_t size();  // and moves to the end
    bool sync();     // data on disk, not just in OS memory
    bool close();
    int number() const;  // of the open file, for write_now(). -1: there is none

private:
    static File create_by_address(const std::string &path);

    std::FILE *file_ = nullptr;
    int32_t lent_ = -1;  // the app's descriptor
    std::string path_;
};

// Straight to the open file, without memory and locks: a crash handler may do only this
bool write_now(int number, const char *data, size_t size);
// The same by the path: to the end of the file, or to a new one. The path has to be ready beforehand: that takes memory
struct ReadyPath {
    std::filesystem::path::value_type text[1024] = {};  // empty: longer than this
    void set(const std::string &path);
};
bool append_now(const ReadyPath &path, const char *data, size_t size);

bool make_folder(const std::string &path);  // together with the parents; already exists: also fine
void remove_file(const std::string &path);
bool replace_file(const std::string &from, const std::string &to);  // rename over an existing one
bool read_file(const std::string &path, std::string &out);
// errno in words and as a number: "No space left on device (28)". On Linux the words are in the system language
std::string error_text(int code);
std::string home_folder();  // UTF-8; empty: unknown

// A pipe: what is written to in is read by read_pipe. The read end is deliberately not a FILE: exit() in glibc waits for the
// lock of every FILE, and the thread that is reading would hold it, so the process would never exit.
struct Pipe {
    std::FILE *in = nullptr;
    int out = -1;
};
Pipe make_pipe();
int read_pipe(int out, char *data, unsigned size);  // waits for data; 0 or less: the end
std::optional<uint64_t> free_bytes(const std::string &folder);  // the folder may not exist yet: count for the nearest existing one
std::tm local_time(std::time_t time);

}  // namespace vrx::platform

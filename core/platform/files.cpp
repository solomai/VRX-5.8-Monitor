// SPDX-License-Identifier: GPL-2.0-only
#include "platform/files.h"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace vrx::platform {
namespace {
std::filesystem::path path_of(const std::string &utf8) { return std::u8string(utf8.begin(), utf8.end()); }

std::FILE *open_file(const std::string &path, const char *mode) {
#ifdef _WIN32
    return _wfopen(path_of(path).c_str(), std::wstring(mode, mode + std::char_traits<char>::length(mode)).c_str());
#else
    return std::fopen(path.c_str(), (std::string(mode) + "e").c_str());
#endif
}

vrx_folder_host folders{};

// Our own FILE on someone else's descriptor: whoever opened it closes it
std::FILE *open_copy(int fd) {
#ifdef _WIN32
    const int own = _dup(fd);
    std::FILE *const file = own < 0 ? nullptr : _fdopen(own, "wb");
    if (!file && own >= 0) _close(own);
#else
    const int own = fcntl(fd, F_DUPFD_CLOEXEC, 0);
    std::FILE *const file = own < 0 ? nullptr : fdopen(own, "wb");
    if (!file && own >= 0) ::close(own);
#endif
    return file;
}

bool usual_file(int fd) {
#ifdef _WIN32
    struct _stat64 about{};
    return _fstat64(fd, &about) == 0 && (about.st_mode & _S_IFMT) == _S_IFREG;
#else
    struct stat about{};
    return fstat(fd, &about) == 0 && S_ISREG(about.st_mode);
#endif
}
}  // namespace

void use_folders(const vrx_folder_host &host) { folders = host; }
bool by_address(const std::string &path) { return path.starts_with("content://"); }

File File::create(const std::string &path) {
    File out;
    if (by_address(path)) {
        out = create_by_address(path);
    } else {
        out.file_ = open_file(path, "wbx");
        out.path_ = path;
    }
    if (out.file_) std::setvbuf(out.file_, nullptr, _IONBF, 0);  // we write in large chunks anyway
    return out;
}

File File::create_by_address(const std::string &path) {
    File out;
    const size_t slash = path.rfind('/');
    std::vector<char> made(VRX_PATH);
    const int32_t fd = folders.create ? folders.create(folders.user, path.substr(0, slash).c_str(), path.c_str() + slash + 1, made.data(), VRX_PATH) : -ENOENT;
    if (fd < 0) return errno = -fd, File{};
    out.path_ = made.data();
    // The program that gave the folder may also give a pipe, and an MP4 cannot be finished without seeking back
    const bool usual = usual_file(fd);
    if (usual && (out.file_ = open_copy(fd))) {
        out.lent_ = fd;
        return out;
    }
    const int why = usual ? errno : ESPIPE;
    folders.close(folders.user, fd);
    folders.remove(folders.user, out.path_.c_str());
    return errno = why, File{};
}

File File::append(const std::string &path) {
    File out;
    out.file_ = open_file(path, "ab");
    if (out.file_) std::setvbuf(out.file_, nullptr, _IONBF, 0);  // after a crash the last line is already in the file
    return out;
}

bool File::seek(int64_t at) {
#ifdef _WIN32
    return _fseeki64(file_, at, SEEK_SET) == 0;
#else
    return fseeko(file_, static_cast<off_t>(at), SEEK_SET) == 0;
#endif
}

int64_t File::size() {
#ifdef _WIN32
    return _fseeki64(file_, 0, SEEK_END) == 0 ? _ftelli64(file_) : -1;
#else
    return fseeko(file_, 0, SEEK_END) == 0 ? static_cast<int64_t>(ftello(file_)) : -1;
#endif
}

bool File::sync() {
#ifdef _WIN32
    return std::fflush(file_) == 0 && FlushFileBuffers(reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file_))));
#elif defined(__APPLE__)
    // fsync here leaves the data in the drive's own memory. Network drives do not know F_FULLFSYNC
    return std::fflush(file_) == 0 && (fcntl(fileno(file_), F_FULLFSYNC) == 0 || fsync(fileno(file_)) == 0);
#else
    return std::fflush(file_) == 0 && fdatasync(fileno(file_)) == 0;
#endif
}

bool File::close() {
    if (!file_) return true;
    const bool good = std::fclose(std::exchange(file_, nullptr)) == 0;
    if (lent_ >= 0) folders.close(folders.user, std::exchange(lent_, -1));
    return good;
}

int File::number() const {
#ifdef _WIN32
    return file_ ? _fileno(file_) : -1;
#else
    return file_ ? fileno(file_) : -1;
#endif
}

bool write_now(int number, const char *data, size_t size) {
#ifdef _WIN32
    return _write(number, data, static_cast<unsigned>(size)) == static_cast<int>(size);
#else
    return ::write(number, data, size) == static_cast<ssize_t>(size);
#endif
}

void ReadyPath::set(const std::string &path) {
#ifdef _WIN32
    const std::wstring whole = path_of(path).native();
#else
    const std::string &whole = path;
#endif
    text[whole.size() < std::size(text) ? whole.copy(text, std::size(text) - 1) : 0] = 0;
}
bool append_now(const ReadyPath &path, const char *data, size_t size) {
    if (!path.text[0]) return false;
#ifdef _WIN32
    const HANDLE file = CreateFileW(path.text, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool good = WriteFile(file, data, static_cast<DWORD>(size), &written, nullptr) && written == size;
    CloseHandle(file);
#else
    const int file = ::open(path.text, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0666);
    if (file < 0) return false;
    const bool good = write_now(file, data, size);
    ::close(file);
#endif
    return good;
}

bool make_folder(const std::string &path) {
    if (by_address(path)) return folders.create != nullptr;  // the user picked it, and whether it still exists create() will tell
    std::error_code error;
    std::filesystem::create_directories(path_of(path), error);
    return std::filesystem::is_directory(path_of(path), error);
}

void remove_file(const std::string &path) {
    if (by_address(path)) return folders.remove ? folders.remove(folders.user, path.c_str()) : void();
    std::error_code error;
    std::filesystem::remove(path_of(path), error);
}

bool replace_file(const std::string &from, const std::string &to) {
    std::error_code error;
    std::filesystem::rename(path_of(from), path_of(to), error);
    return !error;
}

bool read_file(const std::string &path, std::string &out) {
    std::FILE *const file = open_file(path, "rb");
    if (!file) return false;
    out.clear();
    char some[65536];
    for (size_t n; (n = std::fread(some, 1, sizeof some, file)) > 0;) out.append(some, n);
    const bool good = !std::ferror(file);
    std::fclose(file);
    return good;
}

std::string error_text(int code) { return std::generic_category().message(code) + " (" + std::to_string(code) + ")"; }

std::string home_folder() {
#ifdef _WIN32
    const wchar_t *const home = _wgetenv(L"USERPROFILE");
    if (!home) return {};
    const std::u8string text = std::filesystem::path(home).u8string();
    return {text.begin(), text.end()};
#else
    if (const char *const home = std::getenv("HOME")) return home;
    const passwd *const user = getpwuid(getuid());
    return user && user->pw_dir ? user->pw_dir : "";
#endif
}

Pipe make_pipe() {
    int ends[2];
#ifdef _WIN32
    if (_pipe(ends, 65536, _O_BINARY | _O_NOINHERIT) != 0) return {};
    return {.in = _fdopen(ends[1], "wb"), .out = ends[0]};
#else
#ifdef __APPLE__  // pipe2 exists only since macOS 27
    if (pipe(ends) != 0) return {};
    for (const int end : ends) fcntl(end, F_SETFD, FD_CLOEXEC);
#else
    if (pipe2(ends, O_CLOEXEC) != 0) return {};
#endif
    return {.in = fdopen(ends[1], "wb"), .out = ends[0]};
#endif
}

int read_pipe(int out, char *data, unsigned size) {
#ifdef _WIN32
    return _read(out, data, size);
#else
    for (;;)
        if (const ssize_t got = read(out, data, size); got >= 0 || errno != EINTR) return static_cast<int>(got);
#endif
}

std::optional<uint64_t> free_bytes(const std::string &folder) {
    if (by_address(folder)) {
        const int64_t left = folders.free_bytes ? folders.free_bytes(folders.user, folder.c_str()) : -1;
        return left < 0 ? std::nullopt : std::optional<uint64_t>(left);
    }
    std::error_code error;
    for (std::filesystem::path at = path_of(folder); !at.empty(); at = at.parent_path()) {
        const auto space = std::filesystem::space(at, error);
        if (!error) return space.available;
        if (at == at.parent_path()) break;
    }
    return {};
}

std::tm local_time(std::time_t time) {
    std::tm out{};
#ifdef _WIN32
    localtime_s(&out, &time);
#else
    localtime_r(&time, &out);
#endif
    return out;
}

}  // namespace vrx::platform

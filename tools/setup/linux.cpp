// SPDX-License-Identifier: GPL-2.0-only
// Ubuntu. The udev rule from the .deb gives the device permissions. Only install, after the user's consent, pushes the Wi-Fi
// driver aside from RTL8812BU adapters. The same kernel modules serve other adapters too; this does not affect them (I3).
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "setup.h"

namespace fs = std::filesystem;

namespace vrx::setup {
namespace {

// Tests substitute another folder for the root, only in the development build
fs::path at(const char *path) {
#ifdef VRX_DEV
    if (const char *const root = std::getenv("VRX_SETUP_ROOT"); root && geteuid() == getuid()) return fs::path(root) / (path + 1);
#endif
    return path;
}
bool testing() { return at("/") != "/"; }

constexpr const char *kRule = "/etc/modprobe.d/vrx.conf";
// Modules that take our adapters. They also work with RTL8822BU and with adapters that are not on our list
constexpr const char *kModules[] = {"rtw88_8822bu", "88x2bu"};

std::string first_line(const fs::path &path) {
    std::ifstream file(path);
    std::string line;
    std::getline(file, line);
    return line;
}

struct Device {
    fs::path path;                      // /sys/bus/usb/devices/2-1
    std::vector<fs::path> interfaces;   // the ones the Wi-Fi driver has taken
    bool network = false;
    bool writable = true;
};

// Ours, and with others all other USB devices
std::vector<Device> devices(bool others = false) {
    std::vector<Device> all;
    std::error_code error;
    for (const auto &entry : fs::directory_iterator(at("/sys/bus/usb/devices"), error)) {
        const std::string vid = first_line(entry.path() / "idVendor"), pid = first_line(entry.path() / "idProduct");
        if (vid.empty()) continue;
        const unsigned long v = std::strtoul(vid.c_str(), nullptr, 16), p = std::strtoul(pid.c_str(), nullptr, 16);
        bool ours = false;
        for (const UsbId &id : kAdapters) ours |= id.vid == v && id.pid == p;
        if (ours == others) continue;
        Device d{entry.path(), {}, false, true};
        for (const auto &part : fs::directory_iterator(entry.path(), error)) {
            if (part.path().filename().string().rfind(entry.path().filename().string() + ":", 0) != 0) continue;
            const fs::path driver = fs::read_symlink(part.path() / "driver", error);
            if (error || driver.filename() == "usbfs") continue;  // free, or the app already works with it
            d.interfaces.push_back(part.path());
            for (const auto &net : fs::directory_iterator(part.path() / "net", error)) d.network |= first_line(net.path() / "operstate") == "up";
        }
        char node[64];
        std::snprintf(node, sizeof node, "/dev/bus/usb/%03d/%03d", std::atoi(first_line(entry.path() / "busnum").c_str()), std::atoi(first_line(entry.path() / "devnum").c_str()));
        d.writable = access(at(node).c_str(), R_OK | W_OK) == 0;
        all.push_back(std::move(d));
    }
    return all;
}

bool run(std::initializer_list<const char *> command) {
    if (testing()) return true;
    std::vector<char *> args;
    for (const char *a : command) args.push_back(const_cast<char *>(a));
    args.push_back(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        execv(args[0], args.data());
        _exit(127);
    }
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// A device can be taken from the driver even when the module is busy with another adapter
bool put(const fs::path &path, const std::string &text) {
    const int file = open(path.c_str(), O_WRONLY | O_CLOEXEC);
    if (file < 0) return false;
    const bool good = write(file, text.data(), text.size()) == static_cast<ssize_t>(text.size());
    close(file);
    return good;
}

bool allowed() { return geteuid() == 0 || testing(); }

// The driver name does not always match the module name: the third-party 88x2bu calls it rtl88x2bu
bool serves_others(const std::string &module) {
    std::error_code error;
    for (const Device &d : devices(true))
        for (const fs::path &interface : d.interfaces)
            if (fs::read_symlink(interface / "driver" / "module", error).filename() == module) return true;
    return false;
}

bool free_ours() {
    bool freed = true;
    for (const Device &d : devices())
        for (const fs::path &interface : d.interfaces) {
            const bool good = put(interface / "driver" / "unbind", interface.filename().string());
            say("setup: %s %s", interface.filename().c_str(), good ? "released" : "still busy");
            freed &= good;
        }
    return freed;
}

}  // namespace

Result check() {
    const auto all = devices();
    bool taken = false, network = false, closed = false;
    for (const Device &d : all) taken |= !d.interfaces.empty(), network |= d.network, closed |= !d.writable;
    std::error_code error;
    const bool rule = fs::exists(at(kRule), error);
    const bool ready = all.empty() ? rule : !taken && !closed;
    say("setup: %zu adapters, wi-fi driver %s, access %s, rule %s, network %s", all.size(), taken ? "in use" : "none", closed ? "denied" : "ok", rule ? "yes" : "no", network ? "yes" : "no");
    return ready ? kDone : network ? kNeededNetwork : kNeeded;
}

Result install() {
    if (!allowed()) return kNoRights;
    const fs::path rule = at(kRule);
    {
        std::ofstream file(rule, std::ios::trunc);
        file << "# VRX: the RTL8812BU/8822B adapter receives video instead of Wi-Fi.\n# To undo: vrx-setup remove, or remove the vrx package.\n";
        // Not blacklist: it would disable the module for other adapters too. There is no off module, so for our IDs the kernel loads nothing
        for (const UsbId &id : kAdapters) {
            char alias[48];
            std::snprintf(alias, sizeof alias, "alias usb:v%04Xp%04X* off\n", id.vid, id.pid);
            file << alias;
        }
        file.flush();
        if (!file) {
            say("setup: cannot write %s: %s", kRule, std::strerror(errno));
            return kFailed;
        }
    }
    say("setup: %s written", kRule);
    const bool freed = free_ours();
    // A loaded module would take the adapter again after every reconnect
    for (const char *module : kModules) {
        if (serves_others(module)) {
            say("setup: %s stays: another adapter works through it", module);  // then release frees ours every time
            continue;
        }
        const long result = testing() ? 0 : syscall(SYS_delete_module, module, O_NONBLOCK);
        if (result == 0) say("setup: %s unloaded", module);
        else if (errno != ENOENT) say("setup: %s: %s", module, std::strerror(errno));
    }
    // Permissions for an adapter already plugged in: the rule may have appeared later than it
    run({"/usr/bin/udevadm", "control", "--reload"});
    run({"/usr/bin/udevadm", "trigger", "--subsystem-match=usb"});
    run({"/usr/bin/udevadm", "settle", "--timeout=5"});
    return freed ? kDone : kReplug;
}

Result release() {
    if (!allowed()) return kNoRights;
    std::error_code error;
    if (!fs::exists(at(kRule), error)) return kDone;  // there was no consent: the adapter works as Wi-Fi
    return free_ours() ? kDone : kReplug;
}

Result remove() {
    if (!allowed()) return kNoRights;
    std::error_code error;
    const bool was = fs::remove(at(kRule), error);
    if (error) {
        say("setup: cannot remove %s: %s", kRule, error.message().c_str());
        return kFailed;
    }
    say("setup: %s %s", kRule, was ? "removed" : "was not there");
    if (was) {
        for (const char *module : kModules) run({"/usr/sbin/modprobe", "--quiet", "--use-blacklist", module});
        // The driver that is allowed again will pick up the free devices
        for (const Device &d : devices())
            if (d.interfaces.empty()) put(at("/sys/bus/usb/drivers_probe"), d.path.filename().string() + ":1.0");
    }
    return kDone;
}

}  // namespace vrx::setup

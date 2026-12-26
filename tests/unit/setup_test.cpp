// SPDX-License-Identifier: GPL-2.0-only
// vrx-setup for Ubuntu on a substitute file system: the test does not touch real modules and devices
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "check.h"
#include "codes.h"

namespace fs = std::filesystem;
using namespace vrx::setup;

namespace {
struct Pc {
    fs::path root = fs::temp_directory_path() / ("vrx-setup-" + std::to_string(getpid()));
    Pc() {
        fs::remove_all(root);
        fs::create_directories(root / "etc/modprobe.d");
        fs::create_directories(root / "sys/bus/usb/devices");
        put("sys/bus/usb/drivers_probe", "");
    }
    ~Pc() { fs::remove_all(root); }
    void put(const fs::path &path, const std::string &text) const {
        fs::create_directories((root / path).parent_path());
        std::ofstream(root / path) << text;
    }
    std::string get(const fs::path &path) const {
        std::ostringstream all;
        all << std::ifstream(root / path).rdbuf();
        return all.str();
    }
    bool said(const std::string &text) const { return get("said").find(text) != std::string::npos; }  // the last run
    // A USB device; driver empty: the interface is free
    void plug(const std::string &place, const std::string &vid, const std::string &pid, const std::string &driver, const std::string &network, int number) const {
        const fs::path device = fs::path("sys/bus/usb/devices") / place, part = device / (place + ":1.0");
        put(device / "idVendor", vid + "\n"), put(device / "idProduct", pid + "\n");
        put(device / "busnum", "1\n"), put(device / "devnum", std::to_string(number) + "\n");
        char node[32];
        std::snprintf(node, sizeof node, "dev/bus/usb/001/%03d", number);
        put(node, "");
        fs::create_directories(root / part);
        if (driver.empty()) return;
        put(fs::path("sys/bus/usb/drivers") / driver / "unbind", "");
        // The third-party 88x2bu module names its driver differently
        const std::string module = driver == "rtl88x2bu" ? "88x2bu" : driver;
        fs::create_directories(root / "sys/module" / module);
        std::error_code there;
        fs::create_directory_symlink(root / "sys/module" / module, root / "sys/bus/usb/drivers" / driver / "module", there);
        fs::create_directory_symlink(root / "sys/bus/usb/drivers" / driver, root / part / "driver");
        if (!network.empty()) put(part / "net/wlan7/operstate", network + "\n");
    }
    int run(const char *what) const {
        const std::string line = "VRX_SETUP_ROOT='" + root.string() + "' '" VRX_SETUP "' " + what + " > '" + (root / "said").string() + "' 2>&1";
        const int status = std::system(line.c_str());
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
};
}  // namespace

TEST("A4: access is there, is not, and whether the network goes through the adapter") {
    Pc pc;
    CHECK(pc.run("check") == kNeeded);  // there is no adapter yet, the module is not forbidden
    pc.plug("1-1", "0bda", "b812", "", "", 5);
    CHECK(pc.run("check") == kDone);
    pc.plug("1-2", "2357", "0138", "rtw88_8822bu", "down", 6);
    CHECK(pc.run("check") == kNeeded);
    pc.put("sys/bus/usb/devices/1-2/1-2:1.0/net/wlan7/operstate", "up\n");
    CHECK(pc.run("check") == kNeededNetwork);
    CHECK(pc.run("") == kUsage && pc.run("check now") == kUsage && pc.run("format") == kUsage);
}

TEST("I3: other adapters are not seen and not touched") {
    Pc pc;
    pc.plug("1-3", "0bda", "8812", "rtw88_8812au", "up", 7);
    pc.plug("1-4", "0bda", "b82c", "rtw88_8822bu", "up", 8);  // RTL8822BU with Bluetooth: not ours
    CHECK(pc.run("check") == kNeeded);
    CHECK(pc.run("install") == kDone);
    CHECK(pc.get("sys/bus/usb/drivers/rtw88_8812au/unbind").empty() && pc.get("sys/bus/usb/drivers/rtw88_8822bu/unbind").empty());
    // The module works for another adapter: it stays both now and after a reboot
    CHECK(pc.said("rtw88_8822bu stays") && pc.said("88x2bu unloaded"));
    CHECK(pc.get("etc/modprobe.d/vrx.conf").find("blacklist") == std::string::npos);
    CHECK(pc.run("check") == kDone);
}

TEST("I3: a module shared with another adapter: ours is taken back after every connection, but only with consent") {
    Pc pc;
    const fs::path unbind = "sys/bus/usb/drivers/rtl88x2bu/unbind";
    pc.plug("1-4", "0bda", "b82c", "rtl88x2bu", "up", 8);
    pc.plug("2-1", "2357", "0138", "rtl88x2bu", "down", 9);
    CHECK(pc.run("release") == kDone && pc.get(unbind).empty());
    CHECK(pc.run("install") == kDone && pc.get(unbind) == "2-1:1.0");
    CHECK(pc.said("88x2bu stays") && pc.said("rtw88_8822bu unloaded"));
    pc.put(unbind, "");  // the adapter switched to USB 3, the module took it again
    CHECK(pc.run("release") == kDone && pc.get(unbind) == "2-1:1.0");
}

TEST("I2, I4: installation takes the adapter from Wi-Fi, removal gives it back") {
    Pc pc;
    pc.plug("2-1", "2357", "0138", "rtw88_8822bu", "up", 9);
    CHECK(pc.run("install") == kDone);
    const std::string rule = pc.get("etc/modprobe.d/vrx.conf");
    CHECK(rule.find("\nalias usb:v2357p0138* off\n") != std::string::npos && rule.find("\nalias usb:v0BDApB812* off\n") != std::string::npos);
    CHECK(pc.said("rtw88_8822bu unloaded"));
    CHECK(pc.get("sys/bus/usb/drivers/rtw88_8822bu/unbind") == "2-1:1.0");
    fs::remove(pc.root / "sys/bus/usb/devices/2-1/2-1:1.0/driver");  // the kernel would do this
    CHECK(pc.run("check") == kDone);
    CHECK(pc.run("remove") == kDone);
    CHECK(!fs::exists(pc.root / "etc/modprobe.d/vrx.conf"));
    CHECK(pc.get("sys/bus/usb/drivers_probe") == "2-1:1.0");
    CHECK(pc.run("remove") == kDone);  // the second time is fine too
}

TEST("no permission for the device or nowhere to write") {
    Pc pc;
    pc.plug("1-1", "0bda", "b812", "", "", 5);
    if (geteuid() != 0) {
        chmod((pc.root / "dev/bus/usb/001/005").c_str(), 0);
        CHECK(pc.run("check") == kNeeded);
    }
    fs::remove_all(pc.root / "etc");
    CHECK(pc.run("install") == kFailed);
}

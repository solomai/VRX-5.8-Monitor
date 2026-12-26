// SPDX-License-Identifier: GPL-2.0-only
// The adapter as AdapterSource sees it. The real one works through wifi-sdr (wifi_radio.cpp), a substitute in tests.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "source/bank_source.h"

namespace vrx {

struct UsbAdapter {
    int bus = 0;
    std::string port;
    bool usb3 = false;
    std::string place() const { return std::to_string(bus) + "-" + port; }
};

class Radio {
public:
    virtual ~Radio() = default;
    // Connected adapters by the USB ID list. open() checks the chip.
    virtual std::vector<UsbAdapter> list() = 0;
    // Whether it can be opened: driver, permissions, another program
    virtual vrx_error check(const UsbAdapter &adapter) = 0;
    // USB 2 → 3, attempt number attempt, from 0: each one differs from the previous
    enum class Usb3 {
        Left,    // the adapter is about to disappear and reconnect
        Stayed,  // nothing changed, we can keep trying
        Over     // no more ways left
    };
    virtual Usb3 to_usb3(const UsbAdapter &adapter, int attempt) = 0;
    // Takes seconds
    virtual vrx_error open(const UsbAdapter &adapter, const RadioSettings &settings) = 0;
    virtual void close() = 0;
    // sink is called from the USB thread
    virtual void start(BankSink sink) = 0;
    virtual void set(const RadioSettings &settings) = 0;
    struct Status {
        bool gone = false;      // will not recover by itself: gone or does not start
        uint32_t restarts = 0;  // since opening
        std::string fault;      // why the last restart happened, and if gone, why it stopped for good
    };
    virtual Status status() = 0;
};

// Writing banks to disk in the format FileSource reads. push() only copies.
class IqWriter {
public:
    virtual ~IqWriter() = default;  // finishes the file
    virtual void push(const uint64_t *words, size_t count, const BankInfo &info) = 0;
};

// What needs the hardware
struct Hardware {
    std::function<std::unique_ptr<Radio>()> radio;
    std::function<std::unique_ptr<IqWriter>(const std::string &prefix, const BankInfo &first)> writer;
};
Hardware wifi_hardware(const vrx_usb_host *usb = nullptr);  // usb: the app gives the devices (Android)

}  // namespace vrx

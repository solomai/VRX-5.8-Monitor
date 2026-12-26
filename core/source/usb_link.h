// SPDX-License-Identifier: GPL-2.0-only
// The USB connection itself: at what speed, what the chip says about it, and whether a port reset can bring it up
#pragma once
#include <optional>
#include <string>

struct libusb_device_handle;

namespace vrx {

struct UsbLink {
    std::string text;         // for the log
    bool usb3 = false;
    std::optional<int> mode;  // the chip's USB23_SW_MODE. 2: it was asked to switch to USB 3, and power has not gone since then
};

// fd: a usbfs descriptor, through it the real port is visible too. -1: none
UsbLink usb_link(libusb_device_handle *handle, int fd);

// Port reset. A USB 3 device running at USB 2 speed should look for USB 3 again after it.
// true: the adapter disappeared from this port, so it will reconnect now
bool reset_port(libusb_device_handle *handle);

}  // namespace vrx

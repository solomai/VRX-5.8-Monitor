// SPDX-License-Identifier: GPL-2.0-only
#include "source/usb_link.h"

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <thread>

#include <libusb.h>
#ifdef __linux__
#include <linux/usbdevice_fs.h>
#include <sys/ioctl.h>
#endif

#include "log/log.h"
#include "rtlreg.h"

namespace vrx {
namespace {

using namespace std::chrono_literals;

constexpr uint16_t kSysCfg2 = 0xff;    // 0x20: the chip runs on USB 3
constexpr uint16_t kPadCtrl2 = 0xc4;   // USB23_SW_MODE: bits 18 and 19

const char *speed_name(int speed) {
    switch (speed) {
    case LIBUSB_SPEED_LOW: return "1.5 Mbit/s";
    case LIBUSB_SPEED_FULL: return "12 Mbit/s";
    case LIBUSB_SPEED_HIGH: return "480 Mbit/s";
    case LIBUSB_SPEED_SUPER: return "5 Gbit/s";
    case LIBUSB_SPEED_SUPER_PLUS: return "10 Gbit/s";
    default: return "unknown speed";
    }
}

[[gnu::format(printf, 2, 3)]] void add(std::string &text, const char *format, ...) {
    char part[120];
    va_list args;
    va_start(args, format);
    std::vsnprintf(part, sizeof part, format, args);
    va_end(args);
    text += part;
}

// The port from the system kernel itself: UsbManager does not tell it
void add_port(std::string &text, int fd) {
#if defined(__linux__) && defined(USBDEVFS_CONNINFO_EX)
    usbdevfs_conninfo_ex info{};
    if (fd < 0 || ioctl(fd, USBDEVFS_CONNINFO_EX(sizeof info), &info) < 0) return;
    add(text, "bus %u, port ", info.busnum);
    for (int k = 0; k < info.num_ports && k < 7; k++) add(text, "%s%d", k ? "." : "", info.ports[k]);
    if (!info.num_ports) text += "?";
    text += ", ";
#else
    (void)text, (void)fd;
#endif
}

void add_descriptors(std::string &text, libusb_device_handle *handle) {
    libusb_device *const device = libusb_get_device(handle);
    libusb_device_descriptor d{};
    if (libusb_get_device_descriptor(device, &d) == 0) add(text, ", descriptor USB %x.%02x", d.bcdUSB >> 8, d.bcdUSB & 0xff);
    libusb_config_descriptor *config = nullptr;
    if (libusb_get_active_config_descriptor(device, &config) == 0) {
        add(text, ", %d mA", config->MaxPower * (libusb_get_device_speed(device) >= LIBUSB_SPEED_SUPER ? 8 : 2));
        libusb_free_config_descriptor(config);
    }
    libusb_bos_descriptor *bos = nullptr;
    bool offers = false;
    if (libusb_get_bos_descriptor(handle, &bos) == 0) {
        for (int k = 0; k < bos->bNumDeviceCaps; k++) offers |= bos->dev_capability[k]->bDevCapabilityType == LIBUSB_BT_SS_USB_DEVICE_CAPABILITY;
        libusb_free_bos_descriptor(bos);
    }
    text += offers ? ", offers USB 3" : ", does not offer USB 3";
}

}  // namespace

UsbLink usb_link(libusb_device_handle *handle, int fd) {
    UsbLink link;
    const int speed = libusb_get_device_speed(libusb_get_device(handle));
    link.usb3 = speed >= LIBUSB_SPEED_SUPER;
    add_port(link.text, fd);
    link.text += speed_name(speed);
    add_descriptors(link.text, handle);
    try {
        wsdr::Reg r(handle, link.usb3);
        const uint8_t runs = r.r8(kSysCfg2);
        const uint32_t pad = r.r32(kPadCtrl2);
        link.mode = static_cast<int>(pad >> 18 & 3);
        add(link.text, "; chip: %02x, pad %08x, mode %d", runs, pad, *link.mode);
    } catch (const std::exception &e) {
        add(link.text, "; chip: %s", e.what());
    }
    return link;
}

bool reset_port(libusb_device_handle *handle) {
    const int result = libusb_reset_device(handle);
    log::detail(std::string("adapter: port reset: ") + (result == 0 ? "done" : libusb_error_name(result)));
    if (result != 0) return result == LIBUSB_ERROR_NOT_FOUND || result == LIBUSB_ERROR_NO_DEVICE;
    // The system may not have noticed yet that it is gone
    std::this_thread::sleep_for(300ms);
    try {
        wsdr::Reg(handle, false).r8(kSysCfg2);
        return false;
    } catch (const std::exception &) {
        return true;
    }
}

}  // namespace vrx

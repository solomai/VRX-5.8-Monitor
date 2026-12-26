// WinUSB RAW_IO mode for the stream. Without it Windows cannot submit transfers fast enough, and 40 MS/s does not work.
// wifi-sdr does not turn it on, and we do not change its code: at build time its libusb_open and libusb_submit_transfer
// are renamed to these functions (CMakeLists.txt).
#include <algorithm>
#include <cstdio>
#include <mutex>
#include <vector>

#undef libusb_open  // the real ones are needed here
#undef libusb_submit_transfer
#include <libusb.h>

namespace {
std::mutex guard;
std::vector<libusb_device_handle *> ready;  // where the mode is already on
}  // namespace

extern "C" int LIBUSB_CALL vrx_usb_open(libusb_device *device, libusb_device_handle **handle) {
    const int result = libusb_open(device, handle);
    if (result == 0) {  // the address may be left over from a closed device
        std::lock_guard lock(guard);
        std::erase(ready, *handle);
    }
    return result;
}

// The mode can be changed only before the first transfer and after the interface is claimed, that is right here
extern "C" int LIBUSB_CALL vrx_usb_submit(libusb_transfer *transfer) {
    {
        std::lock_guard lock(guard);
        if (std::find(ready.begin(), ready.end(), transfer->dev_handle) == ready.end()) {
            ready.push_back(transfer->dev_handle);
            if (const int result = libusb_endpoint_set_raw_io(transfer->dev_handle, transfer->endpoint, 1); result != 0)
                std::fprintf(stderr, "RAW_IO not enabled: %s\n", libusb_error_name(result));
        }
    }
    return libusb_submit_transfer(transfer);
}

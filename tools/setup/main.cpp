// SPDX-License-Identifier: GPL-2.0-only
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "setup.h"
#include "usb_ids.h"

namespace vrx::setup {

const std::vector<UsbId> kAdapters{VRX_USB_IDS};

void say(const char *format, ...) {
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::printf("\n");
    std::fflush(stdout);
}

}  // namespace vrx::setup

int main(int argc, char **argv) {
    using namespace vrx::setup;
    const struct {
        const char *name;
        Result (*run)();
    } all[] = {{"check", check}, {"install", install}, {"remove", remove},
#ifndef _WIN32
               {"release", release},
#endif
    };
    if (argc == 2)
        for (const auto &one : all)
            if (!std::strcmp(argv[1], one.name)) return one.run();
    std::fprintf(stderr,
                 "vrx-setup check | install | remove\n\n"
                 "Access of VRX to RTL8812BU/8822B adapters. install and remove need administrator rights\n"
                 "and affect all RTL8812BU/8822B adapters of this PC: after install they no longer work as Wi-Fi.\n");
    return kUsage;
}

// devourer and wifi-sdr write messages to stderr, and in a windowed app nobody sees it. We do not change the driver
// code, so CMakeLists.txt adds this file to each of its sources: the lines go to the core log.
#pragma once
#include <cstdio>

std::FILE *vrx_driver_log();  // core/source/wifi_radio.cpp

#undef stderr
#define stderr vrx_driver_log()

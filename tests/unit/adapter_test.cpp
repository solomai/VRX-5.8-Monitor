// SPDX-License-Identifier: GPL-2.0-only
// wifi-sdr together with devourer and libusb build, link and work here without an adapter.
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include <libusb.h>

#include "check.h"
#include "receiver.h"
#include "recording.h"
#include "session.h"
#include "source/bank.h"
#include "source/bank_clock.h"
#include "source/file_source.h"
#include "source/radio.h"
#include "source/sim_signal.h"
#include "stream88xx.h"
#include "test_log.h"

extern unsigned int stream8822b_bin_len;  // defined in stream88xx.cpp

TEST("libusb: a version with RAW_IO, the device list is read") {
    const libusb_version *v = libusb_get_version();
    CHECK(v->major == 1 && v->minor == 0 && v->micro >= 30);
    libusb_context *context = nullptr;
    CHECK(libusb_init(&context) == 0);
    if (!context) return;
    libusb_device **list = nullptr;
    const auto count = libusb_get_device_list(context, &list);
    CHECK(count >= 0);
    std::printf("  USB devices: %d\n", static_cast<int>(count));
    if (count >= 0) libusb_free_device_list(list, 1);
    libusb_exit(context);
}

#ifdef _WIN32
void vrx_exact_sleep(std::chrono::nanoseconds time);
TEST("driver pause: 1 µs lasts microseconds, not 15.6 ms") {
    const auto average_ms = [](std::chrono::nanoseconds time, int n) {
        const auto start = std::chrono::steady_clock::now();
        for (int k = 0; k < n; k++) vrx_exact_sleep(time);
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / n;
    };
    const double shortest = average_ms(std::chrono::microseconds(1), 2000), middle = average_ms(std::chrono::microseconds(500), 40),
                 longest = average_ms(std::chrono::milliseconds(5), 10);
    std::printf("  1 µs: %.4f ms, 0.5 ms: %.2f ms, 5 ms: %.2f ms\n", shortest, middle, longest);
    CHECK(shortest >= 0.001 && shortest < 0.05);
    CHECK(middle >= 0.45 && middle < 3);
    CHECK(longest >= 4.9 && longest < 8);
}
#endif

TEST("the chip program from firmware/ made it into the build") { CHECK(stream8822b_bin_len == VRX_CHIP_PROGRAM_SIZE); }

TEST("the receiver is created and without an adapter honestly says it is absent") {
    wsdr::Receiver receiver(std::make_shared<Logger>());
    CHECK(!receiver.is_open());
    bool refused = false;
    try {
        receiver.open(0xB812, {}, 250);  // there is no such USB bus, so a real adapter will not be touched
    } catch (const std::exception &) {
        refused = true;
    }
    CHECK(refused && !receiver.is_open());
}

TEST("bank words: our packing matches wifi-sdr") {
    const uint64_t w = vrx::pack_word(-2048, 2047, -1, 1234);
    CHECK(wsdr::la_i(w) == -2048 && wsdr::la_q(w) == 2047);
    CHECK(wsdr::la_i(w >> 24) == -1 && wsdr::la_q(w >> 24) == 1234);
}

TEST("bank time: after a host pause every bank gets its own arrival time, not a shared one") {
    using namespace std::chrono_literals;
    vrx::BankClock clock;
    const double bank = vrx::kBankSamples / 40e6;
    const vrx::Time start = vrx::Clock::now();
    wsdr::BankMeta meta;
    meta.fs = 40e6, meta.gen = 1;
    const auto age = [&](int k, double late, uint32_t gap = 0) {  // bank k ended at k * bank, arrived late by late
        meta.gap = gap;
        const vrx::Time ended = start + vrx::seconds(k * bank);
        return std::chrono::duration<double, std::milli>(clock.captured(ended + vrx::seconds(late), meta, bank) - ended).count();
    };
    int k = 0;
    for (; k < 5000; k++) CHECK(std::abs(age(k, 0.0002)) < 0.5);
    for (int behind = 40; behind >= 0; behind--, k++)  // an 8 ms pause: 40 banks came together
        CHECK(std::abs(age(k, 0.0002 + behind * bank)) < 1);
    k += 100;
    CHECK(std::abs(age(k, 0.0002, 100)) < 1);  // 100 lost
    meta.gen = 2, k += 3000;
    CHECK(std::abs(age(k, 0.0002)) < 0.5);
}

TEST("recording what was received: FileSource sees the same words, losses and a new start") {
    const auto prefix = (std::filesystem::temp_directory_path() / "vrx-iq-test").string();
    std::vector<uint64_t> bank(vrx::kBankSamples);
    vrx::BankInfo info{.sample_rate = 40e6, .centre_hz = 5917e6, .shift_hz = 0, .run = 7, .paths = 2, .gain_db = 20};
    {
        const auto writer = vrx::wifi_hardware().writer(prefix, info);
        for (uint32_t k = 0; k < 6; k++) {
            std::fill(bank.begin(), bank.end(), vrx::pack_word(int(k), -int(k), 1, 2));
            info.lost = k == 3 ? 5 : 0, info.run = k < 5 ? 7 : 8;
            writer->push(bank.data(), bank.size(), info);
        }
        vrx::BankInfo other = info;
        other.centre_hz = 5658e6;  // another channel does not get into the file
        writer->push(bank.data(), bank.size(), other);
    }
    std::vector<int> first, lost, run;
    std::atomic<bool> over{false};
    vrx::FileSource source(prefix + ".u64", {.paced = false});
    source.start(
        [&](const uint64_t *w, size_t, const vrx::BankInfo &i) {
            first.push_back(wsdr::la_i(w[0])), lost.push_back(int(i.lost)), run.push_back(int(i.run));
        },
        [&] {
            if (source.status().link >= VRX_LINK_ENDED) over = true;
        });
    while (!over) std::this_thread::yield();
    source.stop();
    CHECK((first == std::vector<int>{0, 1, 2, 3, 4, 5}));
    CHECK((lost == std::vector<int>{0, 0, 0, 5, 0, 0}));
    CHECK(run.size() == 6 && run[4] == run[0] && run[5] == run[0] + 1);
    for (const char *end : {".u64", ".json", ".banks"}) CHECK(std::filesystem::remove(prefix + end));
}

TEST("FileSource reads a RecFile recording word for word") {
    const auto prefix = std::filesystem::temp_directory_path() / "vrx-adapter-test";
    std::vector<uint64_t> written(4 * vrx::kBankSamples), read;
    vrx::SimSignal(false).next(written.data(), written.size(), {.snr_db = 20});
    wsdr::RecOpts o;
    o.format = wsdr::RecFormat::u64;
    o.prefix = prefix.string();
    o.paths = 2, o.fs = 40e6, o.centre_hz = 5800e6;
    for (int again = 0; again < 2; again++) {  // the second time over a ready file
        wsdr::RecFile file;
        file.open(o);
        for (size_t b = 0; b < 4; b++) CHECK(file.write(reinterpret_cast<const uint8_t *>(&written[b * vrx::kBankSamples])));
        CHECK(file.close());
    }
    vrx::BankInfo last;
    std::atomic<bool> over{false};
    vrx::FileSource source(prefix.string() + ".u64", {.paced = false});
    source.start(
        [&](const uint64_t *w, size_t n, const vrx::BankInfo &i) {
            read.insert(read.end(), w, w + n);
            last = i;
        },
        [&] {
            if (source.status().link >= VRX_LINK_ENDED) over = true;
        });
    while (!over) std::this_thread::yield();
    CHECK(source.status().link == VRX_LINK_ENDED);
    source.stop();
    CHECK(read == written);
    CHECK(last.paths == 2 && last.sample_rate == 40e6 && last.centre_hz == 5800e6);
    std::filesystem::remove(prefix.string() + ".u64");
    std::filesystem::remove(prefix.string() + ".json");
}

TEST("one USB ID list: ours matches the one wifi-sdr knows") {
    std::ifstream file(VRX_ADAPTERS);
    std::set<std::pair<unsigned, unsigned>> ours;
    for (std::string line; std::getline(file, line);) {
        unsigned vid = 0, pid = 0;
        if (std::sscanf(line.c_str(), "%4x %4x ", &vid, &pid) == 2) ours.emplace(vid, pid);
    }
    std::set<std::pair<unsigned, unsigned>> theirs{{wsdr::kRealtekVid, wsdr::kPid8812bu}};
    for (const wsdr::UsbAlias &a : wsdr::kUsbAliases)
        if (a.rtl_pid == wsdr::kPid8812bu) theirs.emplace(a.vid, a.pid);
    CHECK(ours == theirs);
}

namespace {
// The Android system as the app shows it: devices, permission, open descriptors
struct Phone {
    std::vector<vrx_usb_device> devices;
    bool allowed = true;
    std::vector<std::string> asked;
    int open = 0;
    vrx_usb_host host{this,
                      [](void *self, vrx_usb_device *out, uint32_t n) {
                          const auto &all = static_cast<Phone *>(self)->devices;
                          const auto count = std::min<size_t>(n, all.size());
                          std::copy_n(all.begin(), count, out);
                          return static_cast<uint32_t>(count);
                      },
                      [](void *self, const char *name) -> int32_t {
                          Phone &p = *static_cast<Phone *>(self);
                          p.asked.push_back(name);
                          if (!p.allowed) return VRX_USB_DENIED;
                          if (std::none_of(p.devices.begin(), p.devices.end(), [&](const vrx_usb_device &d) { return name == std::string(d.name); })) return VRX_USB_GONE;
                          return p.open++, 1000;  // there is no such descriptor, so the driver will then honestly refuse
                      },
                      [](void *self, int32_t fd) {
                          CHECK(fd == 1000);
                          static_cast<Phone *>(self)->open--;
                      }};
};
}  // namespace

TEST("Android: the app gives the devices, the place does not depend on the name, the descriptor is always returned") {
    Phone phone;
    const auto radio = vrx::wifi_hardware(&phone.host).radio();
    CHECK(radio->list().empty());
    phone.devices = {{"/dev/bus/usb/001/002", 0x1d6b, 0x0002, 0}, {"/dev/bus/usb/001/010", 0x2357, 0x0138, 0}, {"/dev/bus/usb/001/009", 0x0bda, 0xb812, 0}, {"/dev/bus/usb/002/003", 0x2357, 0x012d, 1}};
    auto found = radio->list();
    CHECK(found.size() == 3);
    if (found.size() != 3) return;
    CHECK(found[0].place() == "1-1" && found[1].place() == "1-2" && found[2].place() == "2-1");
    CHECK(!found[0].usb3 && !found[1].usb3 && found[2].usb3);

    phone.allowed = false;
    CHECK(radio->check(found[1]) == VRX_ERROR_NO_ACCESS);
    CHECK(phone.asked.back() == "/dev/bus/usb/001/010");
    CHECK(radio->open(found[2], {}) == VRX_ERROR_NO_ACCESS);
    CHECK(radio->to_usb3(found[0], 0) == vrx::Radio::Usb3::Stayed);
    phone.allowed = true;
    CHECK(radio->check(found[2]) == VRX_ERROR_NONE);
    CHECK(phone.asked.back() == "/dev/bus/usb/002/003" && phone.open == 0);
    CHECK(radio->open(found[2], {}) == VRX_ERROR_ADAPTER);
    radio->close();
    CHECK(radio->to_usb3(found[0], 0) == vrx::Radio::Usb3::Stayed);
    CHECK(radio->to_usb3(found[0], 100) == vrx::Radio::Usb3::Over);
    CHECK(phone.open == 0);

    phone.devices = {{"/dev/bus/usb/002/077", 0x2357, 0x012d, 1}};  // after a port reset
    CHECK(radio->check(found[2]) == VRX_ERROR_ADAPTER);              // the old name belongs to nobody now
    found = radio->list();
    CHECK(found.size() == 1 && found[0].place() == "2-1");
    CHECK(radio->check(found[0]) == VRX_ERROR_NONE && phone.asked.back() == "/dev/bus/usb/002/077");
}

TEST("Android: the log names the other devices, and the adapter's own way to USB 3 only if it fails") {
    TestLog log("android");
    Phone phone;
    const auto radio = vrx::wifi_hardware(&phone.host).radio();
    const vrx_usb_device slow{"/dev/bus/usb/001/002", 0x2357, 0x0138, 0}, fast{"/dev/bus/usb/002/003", 0x2357, 0x0138, 1}, drive{"/dev/bus/usb/002/007", 0x0781, 0x5581, 1};
    for (const auto &now : {std::vector{slow}, {}, {fast}, {}, {slow}}) phone.devices = now, radio->list();
    CHECK(!log.has("usb: "));
    phone.devices = {slow, drive}, radio->list(), radio->list();
    phone.devices = {drive}, radio->list();
    CHECK(log.count("usb: ") == 1 && log.has("  usb: other devices: 0781:5581 at /dev/bus/usb/002/007, USB 3\n"));
    phone.devices = {slow};
    const auto found = radio->list();
    CHECK(log.count("usb: ") == 2 && log.has("  usb: no other devices\n") && found.size() == 1);
    if (found.empty()) return;
    // Nothing answers by this descriptor, so every try fails. Until the last one the log has nothing about it
    for (int k = 0; radio->to_usb3(found[0], k) != vrx::Radio::Usb3::Over; k++) CHECK(k < 10 && !log.has("adapter: "));
    CHECK(log.gets("  details: the last ") && log.has("  usb: nothing connected\n") && log.has("  usb: 2357:0138 at /dev/bus/usb/001/002, USB 2; 0781:5581 at "));
    CHECK(log.count("  adapter: USB 3 switch: ") >= 2 && log.count("  adapter: link: ") >= 3);
}

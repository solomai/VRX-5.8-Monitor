// SPDX-License-Identifier: GPL-2.0-only
// RTL8812BU through wifi-sdr
#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

#include <libusb.h>

#include "log/log.h"
#include "platform/threads.h"
#include "receiver.h"
#include "recording.h"
#include "source/bank_clock.h"
#include "source/radio.h"
#include "source/tour.h"
#include "source/usb_link.h"
#include "usbmode.h"

namespace {
// VRX_DRIVER_LOG=1: everything the driver says goes to stderr. It has the MAC address, so only for the developer
bool verbose() {
    static const bool on = std::getenv("VRX_DRIVER_LOG") != nullptr;
    return on;
}
}  // namespace

// devourer and wifi-sdr write here: third_party/config/driver_log.h
std::FILE *vrx_driver_log() { return verbose() ? stderr : vrx::log::stream(); }

namespace vrx {
namespace {

std::string port_path(libusb_device *device) {
    uint8_t ports[8];
    const int n = libusb_get_port_numbers(device, ports, sizeof ports);
    std::string path;
    for (int k = 0; k < n; k++) path += (k ? "." : "") + std::to_string(ports[k]);
    return path;
}

wsdr::RxSettings settings_of(const RadioSettings &s) {
    wsdr::RxSettings rx;
    rx.freq = s.freq_hz;
    rx.rate_sel = s.fast ? 1 : 2;  // 80 MS/s >> rate_sel
    rx.agc = false;                // GainControl drives the gain: the chip's own AGC stops the sample stream
    rx.gain_db = s.gain_db;
#if defined(__ANDROID__) || defined(__APPLE__)
    // The phone takes the CPU away from the USB thread for 3–17 ms, while the usual 256 requests hold only 10 ms of a
    // 40 MS/s stream. For a channel round the queue is the usual one: it restarts the stream again and again, and a long
    // queue takes three times longer to start.
    if (s.fast && s.steps.empty()) rx.depth = 768;
#endif
    return rx;
}

// Devices the app gives (Android). The system does not name the socket, so the place is the bus and the order on it. USB 2
// and USB 3 of the same socket have different buses, and after a port reset the place does not change, although the system
// gives the device a new name.
class Granted {
public:
    explicit Granted(const vrx_usb_host &host) : host_(host) {}

    std::vector<UsbAdapter> list() {
        vrx_usb_device all[32]{};
        const uint32_t count = std::min<uint32_t>(host_.list(host_.user, all, std::size(all)), std::size(all));
        std::map<std::pair<int, int>, const vrx_usb_device *> ours;  // bus and the device number on it
        std::string seen, others;
        for (uint32_t k = 0; k < count; k++) {
            all[k].name[sizeof all[k].name - 1] = 0;
            char one[120];
            std::snprintf(one, sizeof one, "%04x:%04x at %.*s, USB %d", all[k].vendor, all[k].product,
                          static_cast<int>(sizeof all[k].name - 1), all[k].name, all[k].usb3 ? 3 : 2);
            const bool known = wsdr::realtek_pid(static_cast<uint16_t>(all[k].vendor), static_cast<uint16_t>(all[k].product)) == wsdr::kPid8812bu;
            seen += (seen.empty() ? "" : "; ") + std::string(one);
            if (!known) others += (others.empty() ? "" : "; ") + std::string(one);
            int bus = 0, number = static_cast<int>(k);
            if (const char *const at = std::strstr(all[k].name, "/usb/")) std::sscanf(at, "/usb/%d/%d", &bus, &number);
            if (known) ours[{bus, number}] = &all[k];
        }
        // What is there besides the adapter: a regular USB 3 flash drive shows whether the converter passes USB 3. About the
        // adapter itself `adapter:` says enough, and the whole list is only a detail: it changes twice in every switch to USB 3
        if (others != others_) log::add("usb: %s%s", others.empty() ? "no other devices" : "other devices: ", others.c_str());
        if (seen != seen_) log::detail("usb: " + (seen.empty() ? "nothing connected" : seen));
        others_ = std::move(others), seen_ = std::move(seen);
        std::vector<UsbAdapter> found;
        names_.clear();
        for (int last = -1, order = 0; const auto &[where, device] : ours) {
            order = where.first == last ? order + 1 : 1, last = where.first;
            found.push_back({where.first, std::to_string(order), device->usb3 != 0});
            names_[found.back().place()] = device->name;
        }
        return found;
    }

    // A descriptor while it lives. fd < 0: VRX_USB_DENIED or VRX_USB_GONE
    class Handle {
    public:
        Handle(const vrx_usb_host &host, const std::string &name) : host_(host), fd(name.empty() ? VRX_USB_GONE : host.open(host.user, name.c_str())) {}
        ~Handle() {
            if (fd >= 0) host_.close(host_.user, fd);
        }
        Handle(const Handle &) = delete;
        Handle &operator=(const Handle &) = delete;
        vrx_error error() const { return fd >= 0 ? VRX_ERROR_NONE : fd == VRX_USB_DENIED ? VRX_ERROR_NO_ACCESS : VRX_ERROR_ADAPTER; }

    private:
        const vrx_usb_host &host_;

    public:
        const int32_t fd;
    };
    std::string name(const UsbAdapter &adapter) const {
        const auto known = names_.find(adapter.place());
        return known == names_.end() ? "" : known->second;
    }
    std::unique_ptr<Handle> open(const UsbAdapter &adapter) const { return std::make_unique<Handle>(host_, name(adapter)); }

private:
    const vrx_usb_host host_;
    std::map<std::string, std::string> names_;  // the place from the last list and what the system calls it
    std::string seen_ = "?", others_;           // what is already written to the log
};

wsdr::Usb3Switch request_usb3(const UsbAdapter &adapter, std::string *detail, bool force) {
#ifdef __APPLE__
    // The chip disconnects in the middle of the last command, and sometimes macOS never answers it: neither the command nor
    // the closing after it. The library has its own connection to the system there, so we can leave it waiting and go on.
    struct Answer {
        std::mutex mutex;
        std::condition_variable ready;
        std::optional<wsdr::Usb3Switch> result;
        std::string detail;
    };
    const auto answer = std::make_shared<Answer>();
    std::thread([answer, adapter, force] {
        platform::name_thread("vrx-usb3");
        std::string about;
        const auto result = wsdr::request_usb3(wsdr::kPid8812bu, adapter.bus, adapter.port, &about, force);
        std::lock_guard lock(answer->mutex);
        answer->result = result, answer->detail = std::move(about);
        answer->ready.notify_one();
    }).detach();
    std::unique_lock lock(answer->mutex);
    if (!answer->ready.wait_for(lock, std::chrono::milliseconds(2500), [&] { return answer->result.has_value(); })) {
        *detail = "macOS does not answer";
        return wsdr::Usb3Switch::Requested;
    }
    *detail = answer->detail;
    return *answer->result;
#else
    return wsdr::request_usb3(wsdr::kPid8812bu, adapter.bus, adapter.port, detail, force);
#endif
}

// An adapter opened for a moment only to talk about the connection itself
class Peek {
public:
    explicit Peek(int fd) {
#ifdef __ANDROID__
        libusb_set_option(nullptr, LIBUSB_OPTION_NO_DEVICE_DISCOVERY);
#endif
        if (libusb_init(&own_) == 0 && libusb_wrap_sys_device(own_, static_cast<intptr_t>(fd), &handle) != 0) handle = nullptr;
    }
    explicit Peek(libusb_device *device) {
        if (libusb_open(device, &handle) != 0) handle = nullptr;
    }
    ~Peek() {
        if (handle) libusb_close(handle);
        if (own_) libusb_exit(own_);
    }
    Peek(const Peek &) = delete;
    Peek &operator=(const Peek &) = delete;

private:
    libusb_context *own_ = nullptr;

public:
    libusb_device_handle *handle = nullptr;
};

class WifiRadio final : public Radio {
public:
    explicit WifiRadio(const std::optional<vrx_usb_host> &usb) : log_(std::make_shared<Logger>()), receiver_(log_) {
        if (usb) granted_.emplace(*usb);
        log_->set_level(verbose() ? Logger::Level::Debug : Logger::Level::Info);
        log_->set_diag_stream(vrx_driver_log());
        log_->events().disable();  // otherwise devourer writes events to stdout
        if (!granted_ && libusb_init(&usb_) != 0) throw std::runtime_error("libusb_init");
    }
    ~WifiRadio() override {
        receiver_.close();
        if (usb_) libusb_exit(usb_);
    }

    std::vector<UsbAdapter> list() override {
        std::vector<UsbAdapter> found;
        if (granted_) found = granted_->list();
        else each([&](libusb_device *device, const UsbAdapter &adapter) { (void)device, found.push_back(adapter); });
        if (found.empty()) failed_ = VRX_ERROR_NONE;  // pulled out: whatever comes next is a new attempt
        return found;
    }

    vrx_error check(const UsbAdapter &wanted) override {
        if (granted_) return granted_->open(wanted)->error();
        vrx_error error = VRX_ERROR_NO_ADAPTER;
        each([&](libusb_device *device, const UsbAdapter &adapter) {
            if (adapter.bus != wanted.bus || adapter.port != wanted.port) return;
            libusb_device_handle *handle = nullptr;
            const int result = libusb_open(device, &handle);
            error = meaning(result);
            if (result != 0) return;
#ifdef __linux__
            // The adapter works as Wi-Fi. wifi-sdr would push this driver aside silently, but that needs consent: vrx-setup asks for it
            if (libusb_kernel_driver_active(handle, 0) == 1) error = VRX_ERROR_NO_ACCESS;
#endif
            libusb_close(handle);
        });
        return error;
    }

    // A command to the chip, and if it came back on USB 2, a port reset too. Then the same forced: sometimes right after
    // power-up the chip says it has already tried. The steps are details: the log needs them only if nothing has helped
    Usb3 to_usb3(const UsbAdapter &adapter, int attempt) override {
        enum class Way { Ask, Reset, Force };
#ifdef __linux__
        static constexpr Way kWays[] = {Way::Ask, Way::Reset, Way::Force, Way::Reset};
#else
        static constexpr Way kWays[] = {Way::Ask, Way::Force};  // WinUSB does not reset the port, and macOS may lose the device after it
#endif
        static constexpr const char *kNames[] = {"request", "port reset", "forced request"};
        const auto granted = granted_ ? granted_->open(adapter) : nullptr;
        const bool over = attempt >= static_cast<int>(std::size(kWays));
        if (over) log::details(true);
        if (granted && granted->fd < 0) return over ? Usb3::Over : Usb3::Stayed;
        const auto tell = [over](const std::string &text) { over ? log::line(text) : log::detail(text); };
        Usb3 result = Usb3::Stayed;
        const auto look = [&](Peek &peek) {
            if (!peek.handle) return tell("adapter: link: does not open");
            const UsbLink link = usb_link(peek.handle, granted ? granted->fd : -1);
            tell("adapter: link: " + link.text);
            if (over && link.mode)
                log::add("adapter: %s", *link.mode == 2 ? "the chip keeps the request but finds no USB 3 on the line: plug, converter or port"
                                                        : "the chip has lost the request: power or reset");
            if (over) return;
            log::detail("adapter: USB 2 to 3, try " + std::to_string(attempt + 1) + ": " + kNames[static_cast<int>(kWays[attempt])]);
            if (kWays[attempt] == Way::Reset && reset_port(peek.handle)) result = Usb3::Left;
        };
        if (granted) {
            Peek peek(granted->fd);
            look(peek);
        } else {
            each([&](libusb_device *device, const UsbAdapter &one) {
                if (one.bus != adapter.bus || one.port != adapter.port) return;
                Peek peek(device);
                look(peek);
            });
        }
        if (over) return Usb3::Over;
        if (kWays[attempt] == Way::Reset) return result;
        std::string detail;
        const bool force = kWays[attempt] == Way::Force;
        const auto answer = granted ? wsdr::request_usb3_fd(granted->fd, &detail, force)
                                    : request_usb3(adapter, &detail, force);
        log::detail(std::string("adapter: USB 3 switch: ") + wsdr::usb3_switch_name(answer) + (detail.empty() ? "" : ": " + detail));
        return answer == wsdr::Usb3Switch::Requested ? Usb3::Left : Usb3::Stayed;
    }

    vrx_error open(const UsbAdapter &adapter, const RadioSettings &settings) override {
        const Time began = Clock::now();
        const vrx_error error = try_open(adapter, settings);
        const bool other = error != std::exchange(failed_, error);  // the same thing fails again: the details are already there, and attempts come twice a second
        log::details(error != VRX_ERROR_NONE && other);
        told_gone_ = false;
        if (error == VRX_ERROR_NONE) {
            const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began);
            log::add("adapter: open: %s, USB 3, %d receivers, %lld ms", receiver_.caps().chip.c_str(), receiver_.caps().paths, static_cast<long long>(took.count()));
        }
        return error;
    }
    void close() override {
        receiver_.close();
        handle_.reset();
    }

    void start(BankSink sink) override {
        receiver_.start([this, sink = std::move(sink), clock = BankClock{}, spoiled = uint32_t{0}, first = true](
                            const uint8_t *bank, size_t bytes, const wsdr::BankMeta &meta) mutable {
            const Time arrival = Clock::now();
            if (first) platform::name_thread("vrx-usb", platform::Priority::Highest), first = false;
            const size_t count = bytes / sizeof(uint64_t);
            const Time captured = clock.captured(arrival, meta, static_cast<double>(count) / meta.fs);
            Tour::Place place;
            uint32_t plan = 0;
            if (meta.step >= 0) {
                std::lock_guard lock(mutex_);
                place = tour_.bank(meta.gen, meta.step, meta.pass, meta.centre_hz + meta.shift_hz, meta.gain_db, static_cast<double>(count) / meta.fs);
                plan = tour_.plan();
                if (place.next) next_group();
                if (place.step < 0) return;
            }
            if (meta.stale) {  // part of the bank is left over from the previous lap of the chip's memory
                spoiled += 1 + meta.gap;
                return;
            }
            sink(reinterpret_cast<const uint64_t *>(bank), count,
                 {.sample_rate = meta.fs, .centre_hz = meta.centre_hz, .shift_hz = meta.shift_hz, .run = meta.gen,
                  .lost = meta.gap + spoiled, .paths = meta.paths, .captured = captured, .gain_db = static_cast<float>(meta.gain_db),
                  .step = place.step, .pass = place.pass, .plan = plan});
            spoiled = 0;
        });
    }
    void set(const RadioSettings &settings) override {
        std::lock_guard lock(mutex_);
        settings_ = settings;
        if (settings.steps.empty()) {
            tour_ = {};
            receiver_.set(settings_of(settings));
            receiver_.sweep({}, 0);
        } else if (tour_.empty() || tour_.plan() != settings.plan) {
            tour_ = Tour(settings);
            next_group();
        }
    }
    Status status() override {
        const wsdr::RxStatus s = receiver_.status();
        // It stopped by itself: the last words of the driver. When the adapter was pulled out, there is nothing to explain
        if (!s.running && !std::exchange(told_gone_, true) && s.gave_up != wsdr::RxGaveUp::AdapterLost) log::details(true);
        return {.gone = !s.running, .restarts = static_cast<uint32_t>(s.restarts), .fault = !s.running && !s.error.empty() ? s.error : s.last_fault};
    }

private:
    vrx_error try_open(const UsbAdapter &adapter, const RadioSettings &settings) {
        try {
            tour_ = {};  // after opening the receiver has no round. There is no USB thread yet
            close();
            if (granted_) {
                handle_ = granted_->open(adapter);
                if (handle_->fd < 0) return handle_->error();
            }
            receiver_.open(wsdr::kPid8812bu, settings_of(settings), adapter.bus, adapter.port, handle_ ? handle_->fd : -1);
        } catch (const wsdr::OpenError &e) {
            log::add("adapter: open: %s", e.what());
            return e.kind == wsdr::OpenError::Busy ? VRX_ERROR_BUSY : e.kind == wsdr::OpenError::Permission ? meaning(LIBUSB_ERROR_ACCESS) : VRX_ERROR_ADAPTER;
        } catch (const std::exception &e) {
            log::add("adapter: open: %s", e.what());
            return VRX_ERROR_ADAPTER;
        }
        // Many adapters have this USB ID, while only this chip can stream
        if (receiver_.caps().chip != "RTL8822B") return log::add("adapter: open: %s is not supported", receiver_.caps().chip.c_str()), VRX_ERROR_ADAPTER;
        return receiver_.caps().superspeed ? VRX_ERROR_NONE : VRX_ERROR_USB2;
    }
    static vrx_error meaning(int result) {
        switch (result) {
        case 0: return VRX_ERROR_NONE;
        case LIBUSB_ERROR_NOT_SUPPORTED: return VRX_ERROR_NO_DRIVER;
        case LIBUSB_ERROR_BUSY: return VRX_ERROR_BUSY;
#if defined(_WIN32) || defined(__APPLE__)
        case LIBUSB_ERROR_ACCESS: return VRX_ERROR_BUSY;  // WinUSB and macOS open a device for one program only
#else
        case LIBUSB_ERROR_ACCESS: return VRX_ERROR_NO_ACCESS;
#endif
        default: return VRX_ERROR_ADAPTER;
        }
    }

    template <class Each>
    void each(Each &&visit) {
        libusb_device **all = nullptr;
        const auto count = libusb_get_device_list(usb_, &all);
        for (ssize_t k = 0; k < count; k++) {
            libusb_device_descriptor d{};
            if (libusb_get_device_descriptor(all[k], &d) != 0 || wsdr::realtek_pid(d.idVendor, d.idProduct) != wsdr::kPid8812bu) continue;
            visit(all[k], UsbAdapter{libusb_get_bus_number(all[k]), port_path(all[k]), libusb_get_device_speed(all[k]) >= LIBUSB_SPEED_SUPER});
        }
        if (count >= 0) libusb_free_device_list(all, 1);
    }

    // Under mutex_. May also be called from the USB thread: after this wifi-sdr does not hand out the banks it still has
    void next_group() {
        RadioSettings s = settings_;
        s.gain_db = tour_.group().gain_db;
        receiver_.set(settings_of(s));
        receiver_.sweep(tour_.group().hz, tour_.step_s());
    }

    libusb_context *usb_ = nullptr;
    std::optional<Granted> granted_;
    std::unique_ptr<Granted::Handle> handle_;  // receiver_ works with it
    Logger_t log_;
    std::mutex mutex_;  // the round: the adapter thread sets it, the USB thread runs it
    Tour tour_;
    RadioSettings settings_;
    vrx_error failed_ = VRX_ERROR_NONE;  // how the previous open() ended
    bool told_gone_ = false;             // why the stream stopped is already in the log
    wsdr::Receiver receiver_;  // the last one: stops the USB thread before the rest disappears
};

// Bank words as they are, with PREFIX.banks next to them: where exactly banks are missing
class WordWriter final : public IqWriter {
public:
    WordWriter(const std::string &prefix, const BankInfo &first) : first_(first) {
        wsdr::RecOpts o;
        o.format = wsdr::RecFormat::u64;
        o.prefix = prefix;
        o.paths = first.paths;
        o.bank_samples = kBankSamples;
        o.fs = first.sample_rate, o.centre_hz = first.centre_hz;
        o.gain = first.gain_db < 0 ? "auto" : std::to_string(first.gain_db) + " dB";
        o.recorder = "vrx";
        o.index = true;
        recorder_.start(o);
    }
    ~WordWriter() override {
        char vtx[40];
        std::snprintf(vtx, sizeof vtx, "\"vtx_hz\":%.0f", first_.centre_hz + first_.shift_hz);
        if (!recorder_.stop(vtx)) log::add("IQ record: %s", recorder_.info().error.c_str());
        if (const auto lost = recorder_.dropped()) log::add("IQ record: %llu banks missing", static_cast<unsigned long long>(lost));
    }
    void push(const uint64_t *words, size_t count, const BankInfo &info) override {
        // Another channel or rate is no longer from this file
        if (info.sample_rate != first_.sample_rate || info.centre_hz != first_.centre_hz) return;
        wsdr::BankMeta meta;
        meta.seq = seq_ += info.lost;
        seq_++;
        meta.gap = info.lost, meta.gen = info.run, meta.gain_db = info.gain_db;
        meta.t_utc = wsdr::utc_now();
        recorder_.push(reinterpret_cast<const uint8_t *>(words), count * sizeof *words, meta);
    }

private:
    const BankInfo first_;
    uint64_t seq_ = 0;
    wsdr::Recorder recorder_;
};

}  // namespace

Hardware wifi_hardware(const vrx_usb_host *usb) {
    const auto host = usb ? std::optional(*usb) : std::nullopt;
    return {.radio = [host] { return std::make_unique<WifiRadio>(host); },
            .writer = [](const std::string &prefix, const BankInfo &first) { return std::make_unique<WordWriter>(prefix, first); }};
}

}  // namespace vrx

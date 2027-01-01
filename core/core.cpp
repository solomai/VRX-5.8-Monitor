// SPDX-License-Identifier: GPL-2.0-only
// C ABI: checks the input, lets no exceptions out and hands the work to Session.
#include "vrx/core.h"

#include <algorithm>
#include <cstring>
#include <new>

#include "log/crash.h"
#include "log/log.h"
#include "platform/files.h"
#include "platform/threads.h"
#include "record/look.h"
#include "session/session.h"

struct vrx_core {
    explicit vrx_core(const vrx_usb_host *usb) : session(vrx::wifi_hardware(usb)) {}
    vrx::Session session;
};

namespace {

// A struct from a caller that may have been built with an older or newer header
template <class T>
bool take(const T *from, T &to) {
    if (!from || from->size < sizeof(uint32_t)) return false;
    to = {};
    std::memcpy(&to, from, std::min<size_t>(from->size, sizeof to));
    return true;
}
template <class T>
bool give(const T &from, T *to) {
    if (!to || to->size < sizeof(uint32_t)) return false;
    const uint32_t size = to->size;
    std::memcpy(to, &from, std::min<size_t>(size, sizeof from));
    to->size = size;
    return true;
}

// An array of such structs: the stride is the size of the first one
template <class T, class Fill>
uint32_t give_all(size_t count, T *to, uint32_t n, Fill &&fill) {
    if (!to || n == 0 || to->size < sizeof(uint32_t)) return 0;
    const uint32_t size = to->size, all = std::min(n, static_cast<uint32_t>(count));
    for (uint32_t k = 0; k < all; k++) {
        T one{};
        fill(k, one);
        one.size = size;
        std::memcpy(reinterpret_cast<char *>(to) + size_t{k} * size, &one, std::min<size_t>(size, sizeof one));
    }
    return all;
}

}  // namespace

extern "C" {

const char *vrx_version(void) { return VRX_VERSION; }

vrx_result vrx_create(const vrx_config *config, vrx_core **out) {
    vrx_config ours;
    if (!out || !take(config, ours) || (ours.usb && !(ours.usb->list && ours.usb->open && ours.usb->close))) return VRX_BAD_ARGUMENT;
    const vrx_folder_host *const folders = ours.folders;
    if (folders && !(folders->create && folders->close && folders->remove && folders->free_bytes)) return VRX_BAD_ARGUMENT;
    try {
        if (folders) vrx::platform::use_folders(*folders);
        if (ours.log_dir && vrx::log::open(ours.log_dir)) vrx::log::begin(ours.log_about ? ours.log_about : "VRX " VRX_FULL_VERSION), vrx::log::watch_crashes();
        *out = new vrx_core(ours.usb);
        return VRX_OK;
    } catch (const std::exception &e) {
        vrx::log::add("core: does not start: %s", e.what());
        vrx_log_flush(200);  // the caller has nothing left but to end the process
        *out = nullptr;
        return VRX_FAILED;
    }
}

void vrx_destroy(vrx_core *core) {
    delete core;
    vrx_log_flush(200);
}

vrx_result vrx_send(vrx_core *core, const vrx_command *command) {
    vrx_command c;
    if (!core || !take(command, c) || c.type < VRX_COMMAND_OPEN || c.type > VRX_COMMAND_ADAPTER ||
        c.source > VRX_SOURCE_AIR || (c.type == VRX_COMMAND_OPEN && c.source == VRX_SOURCE_FILE && !c.path))
        return VRX_BAD_ARGUMENT;
#ifndef VRX_DEV   // the release has no simulator
    if (c.type == VRX_COMMAND_SIM || (c.type == VRX_COMMAND_OPEN && (c.source == VRX_SOURCE_SIM || c.source == VRX_SOURCE_AIR))) return VRX_BAD_ARGUMENT;
#endif
    // Only what the command will use: an older app lacks some fields
    const bool radio = c.type == VRX_COMMAND_OPEN && (c.source == VRX_SOURCE_ADAPTER || c.source == VRX_SOURCE_AIR);
    if ((c.type == VRX_COMMAND_RADIO || radio) &&
        (!(c.radio.freq_hz == 0 || (c.radio.freq_hz >= 5.0e9 && c.radio.freq_hz <= 6.1e9)) || c.radio.rate > VRX_RATE_20 || !(c.radio.gain_db >= 0 && c.radio.gain_db <= 49)))
        return VRX_BAD_ARGUMENT;
    if ((c.type == VRX_COMMAND_CHANNEL || radio) && (c.channel < (radio ? -1 : 0) || c.channel >= VRX_CHANNELS)) return VRX_BAD_ARGUMENT;
    if (c.type == VRX_COMMAND_INTERVAL && (c.interval_s < 1 || c.interval_s > 3600)) return VRX_BAD_ARGUMENT;
    const vrx_recording &r = c.recording;
    if (c.type == VRX_COMMAND_RECORDING && (r.kbps < 500 || r.kbps > 50000 || r.before_s > 60 || !r.video_dir || !r.shot_dir))
        return VRX_BAD_ARGUMENT;
    try {
        vrx::RecordSettings recording;
        if (c.type == VRX_COMMAND_RECORDING)
            recording = {r.kbps, static_cast<int>(r.before_s), r.video_dir, r.shot_dir};
        core->session.send({.type = static_cast<vrx_command_type>(c.type),
                            .source = static_cast<vrx_source>(c.source),
                            .loop = c.loop != 0,
                            .path = c.path ? c.path : "",
                            .sim = c.sim,
                            .picture = c.picture,
                            .radio = c.radio,
                            .map = c.map != 0,
                            .channel = c.channel,
                            .search = c.search != 0,
                            .interval_s = c.interval_s,
                            .recording = std::move(recording),
                            .record = c.record != 0,
                            .adapter = c.adapter ? c.adapter : ""});
        return VRX_OK;
    } catch (const std::exception &e) {
        vrx::log::add("core: command %u: %s", c.type, e.what());
        return VRX_FAILED;
    }
}

vrx_result vrx_get_state(vrx_core *core, vrx_state *state) {
    if (!core || !state) return VRX_BAD_ARGUMENT;
    return give(core->session.state(), state) ? VRX_OK : VRX_BAD_ARGUMENT;
}

vrx_result vrx_get_smoothness(vrx_core *core, vrx_smoothness *out) {
    if (!core || !out) return VRX_BAD_ARGUMENT;
    return give(core->session.smoothness(), out) ? VRX_OK : VRX_BAD_ARGUMENT;
}

uint32_t vrx_next_event(vrx_core *core, vrx_event *event) {
    if (!core || !event || event->size < sizeof(uint32_t)) return 0;
    const auto next = core->session.next_event();
    return next && give(*next, event);
}

uint32_t vrx_get_channels(vrx_core *core, vrx_channel *out, uint32_t n) {
    if (!core) return 0;
    const auto views = core->session.scanner().channels();
    static_assert(vrx::scan::kChannels == VRX_CHANNELS);
    return give_all(views.size(), out, n, [&](uint32_t k, vrx_channel &c) {
        const vrx::scan::Channel &channel = vrx::scan::channels()[k];
        std::memcpy(c.name, channel.name().c_str(), 3);
        c.mhz = static_cast<uint32_t>(channel.mhz), c.state = views[k].state, c.level_db = views[k].level_db, c.idle = views[k].idle;
    });
}

uint32_t vrx_get_signals(vrx_core *core, vrx_signal *out, uint32_t n) {
    if (!core) return 0;
    const auto signals = core->session.scanner().signals();
    return give_all(signals.size(), out, n, [&](uint32_t k, vrx_signal &s) {
        const vrx::scan::SignalView &v = signals[k];
        s.kind = v.kind, s.channel = v.channel, s.mhz = static_cast<float>(v.mhz), s.half_mhz = v.half_mhz, s.level_db = v.level_db, s.idle = v.idle;
    });
}

uint32_t vrx_get_spectrum(vrx_core *core, float *db, uint32_t n) {
    static_assert(vrx::scan::kPoints == VRX_SPECTRUM_POINTS && vrx::scan::kLowMhz == VRX_SPECTRUM_LOW_MHZ && vrx::scan::kGridMhz == VRX_SPECTRUM_STEP_MHZ);
    if (!core || !db) return 0;
    const auto all = core->session.scanner().spectrum();
    n = std::min(n, static_cast<uint32_t>(all.size()));
    std::copy_n(all.begin(), n, db);
    return n;
}

uint32_t vrx_get_adapters(vrx_core *core, vrx_adapter *out, uint32_t n) {
    if (!core) return 0;
    const auto adapters = core->session.adapters();
    return give_all(adapters.size(), out, n, [&](uint32_t k, vrx_adapter &a) {
        const auto &from = adapters[k];
        from.id.copy(a.id, sizeof a.id - 1), from.usb.port.copy(a.port, sizeof a.port - 1);
        a.bus = static_cast<uint32_t>(from.usb.bus), a.usb3 = from.usb.usb3, a.used = from.used, a.wanted = from.wanted;
    });
}

void vrx_log(const char *text) {
    if (text) vrx::log::line(text);
}

uint32_t vrx_log_flush(uint32_t most_ms) { return vrx::log::flush(std::chrono::milliseconds(most_ms)); }

vrx_result vrx_save_log(vrx_core *core, const char *path, const char *about) {
    if (!core || !path) return VRX_BAD_ARGUMENT;
    try {
        return vrx::log::save(path, std::string(about ? about : "") + "\n" + core->session.facts() + "\n") ? VRX_OK : VRX_FAILED;
    } catch (const std::exception &e) {
        vrx::log::add("core: log not saved: %s", e.what());
        return VRX_FAILED;
    }
}

void vrx_on_change(vrx_core *core, vrx_notify notify, void *user) {
    if (core) core->session.on_change(notify, user);
}

vrx_rows_result vrx_read_rows(vrx_core *core, uint64_t *seen, void *dst, uint32_t stride, vrx_rows *rows) {
    vrx_rows ours;
    if (!core || !seen || !take(rows, ours) || (ours.width && (!dst || stride < ours.width * 4))) return VRX_ROWS_NONE;
    const vrx_rows_result result = core->session.read_rows(*seen, static_cast<uint8_t *>(dst), stride, ours);
    give(ours, rows);
    return result;
}

void vrx_rows_shown(vrx_core *core) {
    if (core) core->session.rows_shown();
}

void vrx_view_changed(vrx_core *core) {
    if (core) core->session.view_changed();
}

void vrx_thread_priority(uint32_t high) {
    using namespace vrx::platform;
    prepare_for_crash();
    set_priority(high ? Priority::High : Priority::Normal);
}

void vrx_colour_matrix(float brightness, float contrast, float saturation, float out[12]) {
    if (!out) return;
    const vrx::ColourMatrix m = vrx::colour_matrix(brightness, contrast, saturation);
    std::copy(m.begin(), m.end(), out);
}

}  // extern "C"

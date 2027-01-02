// SPDX-License-Identifier: GPL-2.0-only
#include "core_bridge.h"

#include <QThread>
#include <algorithm>
#include <cmath>
#include <tuple>

#include "about.h"
#include "host.h"
#include "one_line.h"
#include "platform/system.h"
#ifdef Q_OS_ANDROID
#include "platform/folders.h"
#include "platform/usb.h"
#endif

namespace {
constexpr int kPollMs = 50, kPollsPerMeasure = 5, kPollsPerSecond = 20;
}

CoreBridge::CoreBridge(QObject *parent) : QObject(parent) {
#ifdef VRX_DEV
    setSimulator({{"on", Host::options.simulator}, {"pal", true}, {"muted", false}, {"snr", 30}});
#endif
    state_.channel = -1, state_.search_in_s = -1;
    const QByteArray log = Host::options.log.toUtf8(), about = about::text().toUtf8();
    vrx_config config{sizeof config, log.isEmpty() ? nullptr : log.constData(), nullptr, nullptr, about.constData()};
#ifdef Q_OS_ANDROID
    config.usb = vrx::app::usb_host(), config.folders = vrx::app::folder_host();
#endif
    if (vrx_create(&config, &core_) != VRX_OK) qFatal("vrx_create");
    vrx_on_change(core_, [](void *user) { static_cast<CoreBridge *>(user)->rows.call(); }, this);
    for (const vrx_channel &c : channels()) channel_names_ += QString::fromLatin1(c.name), channel_mhz_ += int(c.mhz);
    kinds_.fill(QString(), channel_names_.size()), levels_.fill(0, channel_names_.size());
    connect(&timer_, &QTimer::timeout, this, &CoreBridge::poll);
    timer_.start(kPollMs);
}

void CoreBridge::shutdown() {
    timer_.stop();
    vrx_destroy(core_);
    core_ = nullptr;
}

vrx_state CoreBridge::read() const {
    vrx_state s{};
    s.size = sizeof s;
    vrx_get_state(core_, &s);
    return s;
}

void CoreBridge::poll() {
    const vrx_state was = state_;
    const int count = searchIn(), length = recordSeconds();
    state_ = read();
#ifdef VRX_DEV
    if (simulator_.value("busy").toBool()) state_.cpu_losing = 0.03f;
#endif
    const auto facts = [](const vrx_state &s) {
        return std::tuple(s.source, s.link, s.error, s.usb, s.signal, s.standard, s.width, s.height, s.channel, s.channel_keep, s.scanning, s.search,
                          s.search_alive, s.search_empty, s.weak, s.usb_losing > 0, s.cpu_losing > 0, s.recording, s.record_ready, s.encoder);
    };
    if (facts(was) != facts(state_)) emit changed();
    if (was.link != VRX_LINK_RUNNING && state_.link == VRX_LINK_RUNNING) read_adapters();
    if (count != searchIn() || length != recordSeconds()) emit counted();
    vrx_event event{};
    event.size = sizeof event;
    while (vrx_next_event(core_, &event)) {
        const QString path = QString::fromUtf8(event.path);
        switch (event.type) {
        case VRX_EVENT_STRONGER: emit stronger(event.channel); break;
        case VRX_EVENT_VIDEO_SAVED: vrx::app::add_to_gallery(path); [[fallthrough]];
        case VRX_EVENT_VIDEO_FAILED: emit videoDone(path, int(event.reason)); break;
        case VRX_EVENT_SHOT_SAVED: vrx::app::add_to_gallery(path); [[fallthrough]];
        case VRX_EVENT_SHOT_FAILED: emit shotDone(path); break;
        }
    }
    // Until the core takes up the map that was just opened, it still has the previous scan
    if (state_.scan_steps != scan_steps_ && (!map_ || state_.scanning == VRX_SCAN_MAP)) read_scan();
    if (++polls_ % kPollsPerMeasure) return;
    if (polls_ % kPollsPerSecond == 0) {
        if (watch_adapters_) read_adapters();
        if (watch_smoothness_) read_smoothness();
        const auto since = [&](uint64_t vrx_state::*field) {
            const uint64_t now = state_.*field, before = second_ago_.*field;
            return double(now >= before ? now - before : now);  // after the source opens, counting starts from zero
        };
        const double lost = since(&vrx_state::banks_lost), taken = since(&vrx_state::banks);
        source_loss_ = lost + taken > 0 ? 100 * lost / (lost + taken) : 0;
        cpu_loss_ = taken > 0 ? 100 * (since(&vrx_state::demod_lost) + since(&vrx_state::decode_lost)) / taken : 0;
        second_ago_ = state_;
    }
    emit measured();
}

std::vector<vrx_channel> CoreBridge::channels() const {
    std::vector<vrx_channel> all(VRX_CHANNELS);
    all[0].size = sizeof all[0];
    all.resize(vrx_get_channels(core_, all.data(), VRX_CHANNELS));
    return all;
}

void CoreBridge::read_adapters() {
    if (state_.source != VRX_SOURCE_ADAPTER) return;
    std::vector<vrx_adapter> now(16);
    now[0].size = sizeof now[0];
    now.resize(vrx_get_adapters(core_, now.data(), uint32_t(now.size())));
    QVariantList all;
    for (const vrx_adapter &a : now)
        all += QVariantMap{{"id", QString::fromUtf8(a.id)}, {"port", QStringLiteral("%1-%2").arg(a.bus).arg(QString::fromUtf8(a.port))},
                           {"usb3", bool(a.usb3)}, {"used", bool(a.used)}, {"wanted", bool(a.wanted)}};
    if (all == adapters_) return;
    adapters_ = all;
    emit adaptersChanged();
}

void CoreBridge::setWatchSmoothness(bool on) {
    if (on == watch_smoothness_) return;
    watch_smoothness_ = on;
    if (on) read_smoothness();  // the page opens with the numbers in place
    emit watchChanged();
}

void CoreBridge::read_smoothness() {
    vrx_smoothness now{};
    now.size = sizeof now;
    if (vrx_get_smoothness(core_, &now) != VRX_OK) return;
    const auto list = [](const auto &counts) {
        QVariantList all;
        for (const uint32_t n : counts) all += int(n);
        return all;
    };
    QVariantMap all{{"stutters", list(now.stutters)}, {"recent", list(now.recent)}, {"breaks", int(now.breaks)}, {"spare", int(now.spare)},
                    {"watched", int(now.watched_s)}, {"ago", int(now.last_s)}};
#ifdef VRX_DEV
    for (const auto &[key, value] : pretended_smoothness_.asKeyValueRange()) all[key] = value;
#endif
    if (all == smoothness_) return;
    smoothness_ = all;
    emit smoothnessChanged();
}

void CoreBridge::setAdapter(const QString &id) {
    const QByteArray text = id.toUtf8();
    vrx_command c = command(VRX_COMMAND_ADAPTER);
    c.adapter = text.constData();
    send(c);
}

bool CoreBridge::saveLog(const QString &path) const {
    return vrx_save_log(core_, path.toUtf8().constData(), about::text().toUtf8().constData()) == VRX_OK;
}

void CoreBridge::log(const QString &line) const { vrx_log(one_line(line.toStdString()).c_str()); }

void CoreBridge::read_scan() {
    static const auto name = [](uint32_t state) {
        switch (state) {
        case VRX_CHANNEL_QUIET: return QStringLiteral("quiet");
        case VRX_CHANNEL_VIDEO: return QStringLiteral("video");
        case VRX_CHANNEL_NEAR: return QStringLiteral("near");
        case VRX_CHANNEL_DIGITAL: return QStringLiteral("digital");
        case VRX_CHANNEL_DIGITAL_NEAR: return QStringLiteral("dnear");
        case VRX_CHANNEL_WIFI: return QStringLiteral("wifi");
        default: return QString();
        }
    };
    scan_steps_ = state_.scan_steps, scan_passes_ = int(state_.scan_passes), scan_checked_ = int(state_.scan_checked);
    scan_done_ = double(state_.scan_done);
    spectrum_.resize(VRX_SPECTRUM_POINTS);
    vrx_get_spectrum(core_, spectrum_.data(), VRX_SPECTRUM_POINTS);
    kinds_.clear(), levels_.clear(), heard_.clear();
    for (const vrx_channel &c : channels()) kinds_ += c.idle ? QStringLiteral("idle") : name(c.state), levels_ += int(std::lround(c.level_db));
    std::vector<vrx_signal> signals_now(64);
    signals_now[0].size = sizeof signals_now[0];
    signals_now.resize(vrx_get_signals(core_, signals_now.data(), uint32_t(signals_now.size())));
    for (const vrx_signal &s : signals_now) {
        Heard h{s.kind, s.channel, double(s.mhz), double(s.half_mhz), double(s.level_db), 0, s.idle};
        const auto at = [&](double mhz) { return std::clamp(qsizetype((mhz - VRX_SPECTRUM_LOW_MHZ) / VRX_SPECTRUM_STEP_MHZ), qsizetype(0), spectrum_.size() - 1); };
        for (qsizetype p = at(h.mhz - h.half); p <= at(h.mhz + h.half); p++) h.top = std::fmax(h.top, double(spectrum_[p]));
        heard_ += h;
    }
    emit mapped();
    emit scanned();
}

QList<Heard::Span> Heard::spans() const {
    if (kind != VRX_CHANNEL_WIFI) return {{mhz - half, mhz + half, false}};
    QList<Span> all;
    const int parts = int(std::lround(half / 10));  // of 20 MHz
    for (int k = 0; k < parts; k++) {
        const double from = mhz - half + 20 * k;
        const bool silent = idle >> k & 1;
        if (all.isEmpty() || all.last().idle != silent) all += {from, from, silent};
        all.last().to = from + 20;
    }
    return all;
}

QVariantList CoreBridge::found() const {
    QVariantList all;
    for (const Heard &h : heard_) {
        QVariantList spans;
        for (const Heard::Span &s : h.spans()) spans += QVariantMap{{"from", s.from}, {"to", s.to}, {"idle", s.idle}};
        all += QVariantMap{{"kind", h.kind == VRX_CHANNEL_VIDEO ? "video" : h.kind == VRX_CHANNEL_DIGITAL ? "digital" : "wifi"},
                           {"channel", h.channel}, {"mhz", h.mhz}, {"half", h.half}, {"db", h.db}, {"top", h.top}, {"spans", spans}};
    }
    return all;
}

void CoreBridge::setMap(bool open) {
    vrx_command c = command(VRX_COMMAND_MAP);
    c.map = open;
    send(c);
    map_ = open;
    if (!open) return;  // what was found stays: the arrows go by it
    kinds_.fill(QString()), levels_.fill(0), heard_.clear(), spectrum_.clear();
    scan_passes_ = scan_checked_ = 0, scan_steps_ = 0;
    scan_done_ = 0;
    emit mapped();
    emit scanned();
}

QString CoreBridge::encoder() const {
    switch (state_.encoder) {
    case VRX_ENCODER_SOFTWARE: return QStringLiteral("CPU");
    case VRX_ENCODER_NVENC: return QStringLiteral("NVENC");
    case VRX_ENCODER_QSV: return QStringLiteral("QSV");
    case VRX_ENCODER_AMF: return QStringLiteral("AMF");
    case VRX_ENCODER_VAAPI: return QStringLiteral("VAAPI");
    case VRX_ENCODER_MEDIACODEC: return QStringLiteral("MediaCodec");
    case VRX_ENCODER_VIDEOTOOLBOX: return QStringLiteral("VideoToolbox");
    default: return QString();
    }
}

int CoreBridge::searchIn() const { return state_.search_in_s < 0 ? -1 : int(std::ceil(state_.search_in_s)); }

QString CoreBridge::link() const {
#ifdef VRX_DEV
    if (!pretended_.isEmpty()) return pretended_;
#endif
    switch (state_.link) {
    case VRX_LINK_CLOSED: return QStringLiteral("closed");
    case VRX_LINK_OPENING: return QStringLiteral("starting");
    case VRX_LINK_RUNNING: return QStringLiteral("running");
    case VRX_LINK_RESTARTING: return QStringLiteral("restart");
    case VRX_LINK_WAITING: break;
    default: return QStringLiteral("failed");
    }
    switch (state_.error) {
    case VRX_ERROR_NO_ADAPTER: return QStringLiteral("noadapter");
    case VRX_ERROR_NO_DRIVER: return QStringLiteral("driver");
    case VRX_ERROR_NO_ACCESS: return QStringLiteral("access");
    case VRX_ERROR_BUSY: return QStringLiteral("busy");
    case VRX_ERROR_USB2: return QStringLiteral("usb2");
    default: return QStringLiteral("broken");
    }
}

#ifdef VRX_DEV
void CoreBridge::pretend(const QString &link) {
    pretended_ = link;
    emit changed();
}

void CoreBridge::pretendSmoothness(const QVariantMap &smoothness) {
    pretended_smoothness_ = smoothness;
    read_smoothness();
}

void CoreBridge::setSimulator(const QVariantMap &simulator) {
    simulator_ = simulator;
    sim_ = {.pal = simulator.value("pal").toBool(), .muted = simulator.value("muted").toBool(), .snr_db = simulator.value("snr").toDouble(), .offset_hz = 0};
    if (core_) send(command(VRX_COMMAND_SIM));
    emit simulatorChanged();
}
#endif

QString CoreBridge::standard() const {
    return state_.standard == VRX_STANDARD_PAL ? QStringLiteral("PAL") : state_.standard == VRX_STANDARD_NTSC ? QStringLiteral("NTSC") : QString();
}

vrx_command CoreBridge::command(vrx_command_type type) const {
    vrx_command c{};
    c.size = sizeof c, c.type = type;
    c.radio = radio_, c.picture = picture_;
#ifdef VRX_DEV
    c.sim = sim_;
#endif
    return c;
}

void CoreBridge::open(vrx_source source, int channel) {
    vrx_command c = command(VRX_COMMAND_OPEN);
    c.source = source, c.channel = channel;
    send(c);
}
void CoreBridge::openAdapter(int channel) {
#ifdef VRX_DEV
    if (simulator_.value("on").toBool()) return open(VRX_SOURCE_AIR, 7);  // R8: the transmitter from the settings is there
#endif
    open(VRX_SOURCE_ADAPTER, channel);
}
void CoreBridge::checkUsb() { send(command(VRX_COMMAND_USB_CHECK)); }
void CoreBridge::close() {
    send(command(VRX_COMMAND_CLOSE));
#ifdef Q_OS_ANDROID
    // The app is leaving the screen and its timers stop: without waiting, the gallery gets the recording only after coming back
    bool done = !state_.recording;
    const auto end = connect(this, &CoreBridge::videoDone, this, [&done] { done = true; });
    for (int k = 0; k < kPollsPerSecond && !done; k++) QThread::msleep(kPollMs), poll();
    disconnect(end);
#endif
}

void CoreBridge::setChannel(int channel) {
    vrx_command c = command(VRX_COMMAND_CHANNEL);
    c.channel = channel;
    send(c);
}
void CoreBridge::setSearch(bool on) {
    vrx_command c = command(VRX_COMMAND_SEARCH);
    c.search = on;
    send(c);
}
void CoreBridge::setInterval(int seconds) {
    vrx_command c = command(VRX_COMMAND_INTERVAL);
    c.interval_s = uint32_t(seconds);
    send(c);
}

void CoreBridge::setRadio(const QVariantMap &r) {
    radio_ = {.freq_hz = 0,  // the channel gives the frequency
              .rate = r.value("rate").toUInt(),
              .manual_gain = r.value("manualGain").toBool(),
              .gain_db = r.value("gain").toDouble()};
    send(command(VRX_COMMAND_RADIO));
}

void CoreBridge::setPicture(const QVariantMap &d) {
    picture_ = {.antenna = d.value("antenna").toUInt(),
                .comb = d.value("comb").toBool(),
                .smooth_lines = d.value("smoothLines").toBool(),
                .hold_torn = d.value("holdTorn").toBool(),
                .auto_levels = d.value("autoLevels").toBool(),
                .noise_filter = d.value("denoise").toBool(),
                .weak_signal = d.value("carrier").toBool(),
                .sparkles = d.value("sparkle").toBool(),
                .whole_fields = d.value("wholeFields").toBool(),
                .wide = d.value("wide").toBool(),
                .brightness = d.value("brightness").toFloat(),
                .contrast = d.value("contrast").toFloat(),
                .saturation = d.value("saturation").toFloat()};
    send(command(VRX_COMMAND_PICTURE));
}

void CoreBridge::setRecording(const QVariantMap &r) {
    const QByteArray video = r.value("video").toString().toUtf8(), shots = r.value("shots").toString().toUtf8();
    vrx_command c = command(VRX_COMMAND_RECORDING);
    c.recording = {.kbps = r.value("kbps").toUInt(), .before_s = r.value("before").toUInt(),
                   .video_dir = video.constData(), .shot_dir = shots.constData()};
    send(c);
}
void CoreBridge::record(bool on) {
    vrx_command c = command(VRX_COMMAND_RECORD);
    c.record = on;
    send(c);
}
void CoreBridge::shot() { send(command(VRX_COMMAND_SHOT)); }
